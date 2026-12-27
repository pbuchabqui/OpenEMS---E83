#!/usr/bin/env python3
"""Backup da E83: le a Flash (2 MB) e o shadow block duas vezes, pela imagem e83_leitor ja carregada com bam_load.py.
Nunca grava no chip. NAO testado com a placa: so contra o codigo da imagem no PC (test_le_flash.py).

Uso:
    le_flash.py serial /dev/ttyUSB0 pasta_nova
    le_flash.py can /dev/ttyUSB0 pasta_nova      (adaptador CYD; ou can0 a 500 kbit/s, com SocketCAN)
    le_flash.py serial|can <porta> --vigia 5     (sem ler a Flash: ve por 5 min se a placa reinicia sozinha)
A pasta nao pode ficar num repositorio git: o backup traz a senha do chip e dados da GM. Nada e sobrescrito.
Saida: 0 = backup completo; 1 = falhou; 2 = salvo, mas INCOMPLETO; 3 = Flash bloqueada pela censura.
So o 0 libera pensar em apagar a Flash.
"""
import argparse
import collections
import hashlib
import os
import struct
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bam_load  # noqa: E402
import boot_can_update  # noqa: E402

BLOCK = 1024
REGIONS = (("shadow", 0x00FFFC00, 0x400), ("flash", 0x00000000, 0x200000))
BOOT_BLOCKS = (0x0, 0x4000, 0x10000, 0x1C000, 0x20000, 0x30000)   # onde o BAM procura o RCHW
RETRIES = 5
REPLY_S = 1.0
SILENCE_S = 0.2

Info = collections.namedtuple("Info", "midr rsr ccr state")


class ReadError(Exception):
    pass


class Blocked(Exception):
    pass


class SerialLink:
    def __init__(self, port):
        self.port = port

    def send(self, data: bytes) -> None:
        self.port.write(data)

    def recv(self, n: int, timeout: float = REPLY_S) -> bytes:
        """Ate n bytes; menos se o chip parar de falar."""
        self.port.timeout = timeout
        return self.port.read(n)

    def drain(self) -> None:
        self.port.timeout = SILENCE_S
        while self.port.read(4096):
            pass


class CanLink:
    def __init__(self, sock):
        self.link = boot_can_update.Link(sock)
        self.buf = b""

    def send(self, data: bytes) -> None:
        self.link.send(data)

    def recv(self, n: int, timeout: float = REPLY_S) -> bytes:
        while len(self.buf) < n and (part := self.link.recv(timeout)):
            self.buf += part
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def drain(self) -> None:
        self.buf = b""
        self.link.drain()


def request(link, cmd: bytes, n: int, valid):
    """Manda cmd e devolve o corpo (n bytes depois do 'K', sem o crc). Repete com ressincronizacao; None = so 'F'."""
    refused = 0
    for attempt in range(RETRIES):
        if attempt:
            link.drain()
        link.send(cmd)
        status = link.recv(1)
        if status == b"F":
            refused += 1
            continue
        if status != b"K":
            continue
        body = link.recv(n + 4)
        if len(body) == n + 4 and zlib.crc32(body[:n]) == struct.unpack("<I", body[n:])[0] and valid(body):
            return body[:n]
    if refused == RETRIES:
        return None
    raise ReadError("o chip nao responde direito. Se ele parou no meio, pode ter reiniciado (watchdog externo?): "
                    "carregue a imagem de novo com o bam_load.py")


def read_info(link) -> Info:
    link.drain()
    body = request(link, b"I", 16, lambda b: True)
    if body is None:
        raise ReadError("resposta inesperada: a imagem carregada e a e83_leitor?")
    return Info(*struct.unpack("<IIII", body))


def read_block(link, addr: int, n: int):
    """(dados, lista de enderecos de doublewords com erro de ECC)"""
    head = struct.pack("<II", addr, n)
    body = request(link, b"R" + head + struct.pack("<I", zlib.crc32(head)), 8 + n + (n // 8 + 7) // 8,
                   lambda b: b[:8] == head)
    if body is None:
        raise ReadError(f"o chip recusou a leitura de 0x{addr:08x}")
    data, ecc_map = body[8:8 + n], body[8 + n:]
    return data, [addr + 8 * i for i in range(n // 8) if ecc_map[i // 8] >> (i % 8) & 1]


def read_all(link, progress):
    """{regiao: dados}, enderecos ruins"""
    out, bad, done = {}, [], 0
    total = sum(size for _, _, size in REGIONS)
    for name, base, size in REGIONS:
        buf = bytearray()
        for off in range(0, size, BLOCK):
            data, wrong = read_block(link, base + off, BLOCK)
            buf += data
            bad += wrong
            done += BLOCK
            progress(done, total)
        out[name] = bytes(buf)
    return out, bad


def check_blocked(info: Info) -> None:
    if info.midr >> 16 != 0x5565:
        raise ReadError(f"o chip nao se identifica como MPC5565 (MIDR 0x{info.midr:08x})")
    if info.state == 1:
        raise Blocked("a censura gravada pela GM desabilita a Flash neste modo de boot. A carga funciona, mas a leitura nao "
                      "e possivel por este caminho. NAO apagar nada; ver docs/bancada.md, 2.2 e 2.3")
    if info.state != 0:
        raise ReadError(f"modo de boot inesperado (RSR 0x{info.rsr:08x}): conferir BOOTCFG")


def assess(info: Info, data: dict, bad: list) -> list:
    """Motivos para nao confiar no backup. Duas leituras iguais nao bastam."""
    flash, shadow = data["flash"], data["shadow"]
    why = []
    if bad:
        why.append(f"{len(bad)} trecho(s) de 8 bytes com erro de ECC, sem dado valido: "
                   + ", ".join(f"0x{a:08x}" for a in bad[:20]) + (" ..." if len(bad) > 20 else ""))
    if len(set(flash)) == 1:
        why.append(f"a Flash veio inteira em 0x{flash[0]:02x}")
    elif not any(flash[a + 1] == 0x5A for a in BOOT_BLOCKS):
        why.append("nenhum bloco de partida tem o identificador de boot 0x5A: nao parece um firmware que parte")
    if (info.rsr >> 1) & 3 == 1 and (shadow[0x1E2:0x1E4] != b"\x55\xaa" or shadow[0x1D8:0x1E0] != bam_load.PASSWORD):
        why.append("o shadow block nao combina com a senha que o chip acabou de aceitar")
    return why


def check_output(path: str) -> str:
    path = os.path.realpath(path)
    if os.path.lexists(path):
        raise ReadError(f"{path} ja existe; indique uma pasta nova")
    parent = os.path.dirname(path)
    if not os.path.isdir(parent):
        raise ReadError(f"{parent} nao existe")
    while True:
        if os.path.lexists(os.path.join(parent, ".git")):
            raise ReadError(f"{path} fica dentro do repositorio {parent}; o backup nao pode ir para o git. Escolha outra pasta")
        if parent == os.path.dirname(parent):
            return path
        parent = os.path.dirname(parent)


def write_file(path: str, data: bytes) -> None:
    with open(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())


def backup(link, out_dir: str, log=print, progress=lambda done, total: None) -> int:
    info = read_info(link)
    log(f"chip: MIDR 0x{info.midr:08x}, RSR 0x{info.rsr:08x}, CCR 0x{info.ccr:08x}")
    check_blocked(info)
    os.mkdir(out_dir, 0o700)
    log("primeira leitura")
    first, bad = read_all(link, progress)
    parts = {name: os.path.join(out_dir, f"{name}.bin.part") for name in first}
    for name, path in parts.items():
        write_file(path, first[name])
    log("segunda leitura")
    second, bad2 = read_all(link, progress)
    diff = [base + i for name, base, size in REGIONS for i in range(0, size, 8)
            if first[name][i:i + 8] != second[name][i:i + 8]]
    if diff or bad != bad2:
        where = sorted(set(diff) | set(bad) ^ set(bad2))
        raise ReadError(f"as duas leituras diferem em {len(where)} trecho(s) de 8 bytes, o primeiro em 0x{where[0]:08x}. "
                        f"Os .part em {out_dir} sao so da primeira: nao servem de backup. Repita em outra pasta")
    why = assess(info, first, bad)
    tag = ".INCOMPLETO" if why else ""
    lines = ["Backup da E83: " + ("INCOMPLETO, nao apagar a Flash" if why else "completo, duas leituras identicas"),
             time.strftime("%Y-%m-%d %H:%M:%S"),
             f"MIDR 0x{info.midr:08x}  RSR 0x{info.rsr:08x}  CCR 0x{info.ccr:08x}", ""]
    for name, base, size in REGIONS:
        final = f"{name}{tag}.bin"
        os.rename(parts[name], os.path.join(out_dir, final))
        lines.append(f"{hashlib.sha256(first[name]).hexdigest()}  {final}  (0x{base:08x}, {size} bytes)")
    jtag = first["shadow"][0x1E0:0x1E2] == b"\x55\xaa"
    lines += ["", "JTAG no boot normal: " + ("liberado" if jtag else "bloqueado") + " pela palavra de censura"]
    lines += [f"PROBLEMA: {w}" for w in why]
    text = "\n".join(lines) + "\n"
    write_file(os.path.join(out_dir, "relatorio.txt"), text.encode())
    log(text)
    return 2 if why else 0


def watch(link, minutes: float, log=print) -> int:
    """So pergunta quem e o chip, sem parar. Um reinicio apaga a imagem da SRAM e as respostas acabam."""
    info = read_info(link)
    log(f"chip: MIDR 0x{info.midr:08x}, RSR 0x{info.rsr:08x}, CCR 0x{info.ccr:08x}")
    start = time.monotonic()
    count = 0
    while (elapsed := time.monotonic() - start) < 60 * minutes:
        try:
            if read_info(link) != info:
                raise ReadError("a identificacao mudou no meio")
        except ReadError as e:
            log(f"parou de responder depois de {elapsed:.1f} s e {count} respostas: a placa provavelmente reiniciou ({e})")
            return 1
        count += 1
    log(f"{count} respostas em {elapsed:.0f} s, sem reiniciar")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("via", choices=("serial", "can"))
    ap.add_argument("port", help="ex.: /dev/ttyUSB0; no CAN, o adaptador CYD ou can0")
    ap.add_argument("out", nargs="?", help="pasta nova, fora de qualquer repositorio git")
    ap.add_argument("--vigia", type=float, metavar="MIN", help="nao le a Flash: so ve se a placa reinicia")
    args = ap.parse_args()
    if (args.out is None) == (args.vigia is None):
        ap.error("indique a pasta do backup ou --vigia, um dos dois")

    def run(link, out):
        return watch(link, args.vigia) if out is None else backup(link, out, progress=progress)

    def progress(done, total):
        if done % (64 * 1024) == 0 or done == total:
            print(f"\r  {100 * done // total}%", end="\n" if done == total else "", flush=True)

    try:
        out = None if args.out is None else check_output(args.out)
        if args.via == "serial":
            import serial
            with serial.Serial(args.port, 115200, timeout=REPLY_S) as port:
                return run(SerialLink(port), out)
        with boot_can_update.open_can(args.port) as sock:
            return run(CanLink(sock), out)
    except Blocked as e:
        print(f"\nbloqueado: {e}", file=sys.stderr)
        return 3
    except (ReadError, boot_can_update.UpdateError, OSError) as e:
        print(f"\nfalhou: {e}", file=sys.stderr)
    except ImportError:
        print("falta o pyserial", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
