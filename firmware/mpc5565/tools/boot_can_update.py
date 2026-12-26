#!/usr/bin/env python3
"""Atualiza o OpenEMS (estagio 2) da E83 pelo CAN, falando com o bootloader (mpc5565/boot_proto.h). So Linux
(SocketCAN), sem dependencias. NAO testado com a placa: so contra o codigo do bootloader no PC (test_boot_can_update.py).

Uso:
    sudo ip link set can0 up type can bitrate 500000 restart-ms 100
    boot_can_update.py can0 e83_app_<cristal>hz.bin      (e religar a ECU quando ele pedir)

Os IDs CAN sao inventados por este projeto: so na bancada, com a E83 fora do carro.
Saida: 0 = o bootloader conferiu a imagem e saltou; 1 = falhou; 2 = gravou, mas o salto nao foi confirmado.
"""
import argparse
import errno
import os
import socket
import struct
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import carimba_app  # noqa: E402

CMD_ID = 0x6F0
RSP_ID = 0x6F1
FRAME = struct.Struct("=IB3x8s")   # struct can_frame do Linux
PAGE = 32
# Blocos de M0 em diante: (indice em e83_flash_blocks, bam_flasher.c; endereco). Todos de 128 KB.
BLOCKS = [(6 + i, 0x00040000 + i * 0x20000) for i in range(14)]

ENTER_S = 60.0
SILENCE_S = 0.2
PING_S = 1.0
PROGRAM_S = 4.5   # o chip espera ate 2 s por um byte e descarta por ate 1 s: reenviar antes misturaria os quadros
ERASE_S = 20.0    # o chip desiste em 12 s (ERASE_TIMEOUT_TB, bam_flasher.c)
JUMP_S = 10.0     # confere o crc da imagem inteira antes de responder
RETRIES = 3


class UpdateError(Exception):
    pass


class JumpUnconfirmed(Exception):
    pass


class Link:
    """Fluxo de bytes sobre quadros de ate 8 B. DLC exato: byte de enchimento entraria no fluxo do chip."""

    def __init__(self, sock):
        self.sock = sock

    def send(self, data: bytes, give_up_s: float = 1.0) -> bool:
        for i in range(0, len(data), 8):
            part = data[i:i + 8]
            end = time.monotonic() + give_up_s
            while True:
                try:
                    self.sock.send(FRAME.pack(CMD_ID, len(part), part))
                    break
                except OSError as e:
                    # Sem ninguem para dar ACK (ECU desligada) a fila do kernel enche.
                    if e.errno not in (errno.ENOBUFS, errno.EAGAIN):
                        raise
                    if time.monotonic() >= end:
                        return False
                    time.sleep(0.001)
        return True

    def recv(self, timeout: float) -> bytes:
        """Dados do proximo quadro de resposta; vazio se o tempo acabar."""
        end = time.monotonic() + timeout
        while (left := end - time.monotonic()) > 0:
            self.sock.settimeout(left)
            try:
                raw = self.sock.recv(FRAME.size)
            except (TimeoutError, BlockingIOError):
                break
            finally:
                self.sock.settimeout(1.0)
            if len(raw) != FRAME.size:
                raise UpdateError("o socket CAN fechou")
            can_id, dlc, data = FRAME.unpack(raw)
            if can_id == RSP_ID and dlc:
                return data[:dlc]
        return b""

    def drain(self) -> None:
        while self.recv(SILENCE_S):
            pass

    def ping(self) -> bool:
        self.drain()
        return self.send(b"S") and self.recv(PING_S) == b"K"


def open_can(ifname: str) -> socket.socket:
    s = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
    mask = socket.CAN_SFF_MASK | socket.CAN_EFF_FLAG | socket.CAN_RTR_FLAG
    s.setsockopt(socket.SOL_CAN_RAW, socket.CAN_RAW_FILTER, struct.pack("=II", RSP_ID, mask))
    s.bind((ifname,))
    s.settimeout(1.0)
    return s


def with_crc(cmd: bytes, body: bytes) -> bytes:
    return cmd + body + struct.pack("<I", zlib.crc32(body))


def request(link: Link, frame: bytes, want: bytes, timeout: float, what: str) -> None:
    """Manda um comando e exige a resposta exata; se vier outra coisa, ressincroniza antes de repetir."""
    got = b""
    for attempt in range(RETRIES):
        if attempt and not link.ping():
            continue
        if not link.send(frame):
            continue
        got = link.recv(timeout)
        if got == want:
            return
    raise UpdateError(f"{what}: {'recusado' if got == b'F' else 'sem resposta valida'} depois de {RETRIES} tentativas")


def enter(link: Link, log) -> None:
    log(f"Desligue e ligue a ECU agora (espero {ENTER_S:.0f} s).")
    end = time.monotonic() + ENTER_S
    while time.monotonic() < end:
        link.send(b"W", 0.0)
        if link.recv(0.02) == b"K":
            break
    else:
        raise UpdateError("o bootloader nao respondeu. Conferir: bitrate 500000, terminacao, CANH/CANL e se o "
                          "estagio 1 foi gravado com CAN_PADS=1")
    # Cada 'W' que ficou na fila gera um 'K'; ping() espera todos passarem.
    if not any(link.ping() for _ in range(RETRIES)):
        raise UpdateError("o bootloader respondeu uma vez e parou")
    log("Bootloader em modo de atualizacao.")


def jump(link: Link) -> None:
    for _ in range(RETRIES):
        link.send(b"J")
        got = link.recv(JUMP_S)
        if got == b"K":
            return
        if got == b"F":
            raise UpdateError("o bootloader conferiu a imagem gravada e o crc nao bate")
        if not link.ping():
            raise JumpUnconfirmed
    raise UpdateError("sem resposta ao salto")


def update(link: Link, image: bytes, log) -> None:
    carimba_app.check(image)
    enter(link, log)

    end = carimba_app.BASE + len(image)
    for n, (idx, addr) in enumerate(b for b in BLOCKS if b[1] < end):
        log(f"Apagando bloco {idx} (0x{addr:08x})...")
        try:
            request(link, with_crc(b"E", struct.pack("<I", idx)), b"K", ERASE_S, f"apagar o bloco {idx}")
        except UpdateError as e:
            hint = ". O estagio 1 foi gravado com ERASE_VERIFIED=1?" if n == 0 else ""
            raise UpdateError(f"{e}{hint}") from None

    # O cabecalho vai por ultimo: antes dele a imagem nunca parece valida.
    offsets = [*range(PAGE, len(image), PAGE), 0]
    for n, off in enumerate(offsets):
        chunk = image[off:off + PAGE]
        if chunk.strip(b"\xff"):
            body = struct.pack("<II", carimba_app.BASE + off, len(chunk)) + chunk
            hint = " (WRITE_VERIFIED=1 no estagio 1?)" if n == 0 else ""
            request(link, with_crc(b"P", body), b"K" + struct.pack("<I", zlib.crc32(chunk)), PROGRAM_S,
                    f"gravar 0x{carimba_app.BASE + off:08x}{hint}")
        if n * 10 // len(offsets) != (n + 1) * 10 // len(offsets):
            log(f"Gravando: {(n + 1) * 100 // len(offsets)}%")

    log("Conferindo a imagem no chip e saltando...")
    jump(link)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("interface", help="interface SocketCAN, ex.: can0")
    ap.add_argument("app", help="imagem do estagio 2 gerada por firmware/build_e83.sh")
    args = ap.parse_args()
    try:
        with open(args.app, "rb") as f:
            image = f.read()
        carimba_app.check(image)
    except (OSError, ValueError) as e:
        print(f"{args.app}: {e}\nNada foi enviado.", file=sys.stderr)
        return 1
    setup = f"sudo ip link set {args.interface} up type can bitrate 500000 restart-ms 100"
    try:
        sock = open_can(args.interface)
    except OSError as e:
        print(f"{args.interface}: {e}\nLigar a interface com: {setup}", file=sys.stderr)
        return 1
    again = "Se o apagamento ja tinha comecado, a ECU fica esperando: basta rodar de novo."
    with sock:
        try:
            update(Link(sock), image, lambda m: print(m, flush=True))
        except JumpUnconfirmed:
            print("Gravacao completa, mas a resposta ao salto nao chegou. A ECU provavelmente saltou; se ela nao "
                  "funcionar, rode de novo.", file=sys.stderr)
            return 2
        except UpdateError as e:
            print(f"FALHA: {e}.\n{again}", file=sys.stderr)
            return 1
        except OSError as e:
            print(f"FALHA: {args.interface}: {e}. A interface esta ligada? {setup}\n{again}", file=sys.stderr)
            return 1
        except KeyboardInterrupt:
            print(f"\nInterrompido. {again}", file=sys.stderr)
            return 1
    print("Pronto: o bootloader conferiu a imagem e saltou para o app.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
