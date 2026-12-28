#!/usr/bin/env python3
"""Carrega uma imagem na SRAM da E83 pelo boot serial do chip (BAM) e a executa. Nao grava nada na Flash.
NAO testado com a placa: so contra um simulador (test_bam_load.py). Protocolo: MPC5565 RM, 15.3.2.3.

Uso (a ECU ja ligada em modo de boot serial, docs/bancada.md, etapa 3):
    bam_load.py serial /dev/ttyUSB0 <cristal em Hz> imagem.bin [--monitor]
    bam_load.py can /dev/ttyUSB0 <cristal em Hz> imagem.bin      (adaptador CYD; ou can0, com SocketCAN)
A taxa sai do cristal: na serial, cristal x 3 / 2500; no CAN, cristal / 40 (com SocketCAN, configurar antes).
Serial e CYD exigem pyserial. So na bancada, com a E83 fora do carro.
Saida: 0 = todos os bytes voltaram iguais no eco e o protocolo parou de ecoar apos o ultimo byte
(nao prova que a imagem executou nem que a Flash esta habilitada); 1 = falhou.
"""
import argparse
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import can_port  # noqa: E402

PASSWORD = bytes.fromhex("FEEDFACECAFEBEEF")   # senha publica do RM, tambem a de fabrica na Flash
PROBE_BYTE = b"\xA5"
LOAD_ADDR = 0x40000000
MAX_IMAGE = 16 * 1024      # _load_max, mpc5565_e83_ram.ld
FRAME = struct.Struct("=IB3x8s")
ECHO_S = 0.5
WDT_MARGIN = 0.75

REDO = "Reinicie a ECU em modo de boot e comece de novo: o chip ja consumiu parte da carga."


class LoadError(Exception):
    pass


def serial_baud(xtal: int) -> int:
    return xtal * 3 // 2500


def can_bitrate(xtal: int) -> int:
    return xtal // 40


def watchdog_s(xtal: int) -> float:
    """Prazo do watchdog que o BAM liga e so renova ao aceitar a senha."""
    return 3 * 2 ** 28 / (1.5 * xtal)


class SerialLink:
    chunk = 1
    can_probe = True        # a serial deixa ler o eco (ou a falta dele) do byte extra sem efeito colateral

    def __init__(self, port):
        self.port = port
        port.timeout = ECHO_S
        port.reset_input_buffer()

    def exchange(self, step: int, data: bytes) -> bytes:
        self.port.write(data)
        return self.port.read(len(data))


class CanLink:
    chunk = 8
    can_probe = False       # no CAN, um quadro sem quem confirme (ACK) e erro de barramento; nao sondar por aqui

    def __init__(self, sock, clock=time.monotonic):
        self.sock = sock
        self.clock = clock

    def exchange(self, step: int, data: bytes) -> bytes:
        self.sock.send(FRAME.pack(0x010 + step, len(data), data))
        end = self.clock() + ECHO_S
        while (left := end - self.clock()) > 0:
            self.sock.settimeout(left)
            try:
                can_id, n, payload = FRAME.unpack(self.sock.recv(FRAME.size))
            except TimeoutError:
                break
            if can_id == step:
                return payload[:n]
        return b""


def check_image(image: bytes) -> None:
    if not image or len(image) % 8:
        raise LoadError("imagem vazia ou com tamanho que nao e multiplo de 8")
    if len(image) > MAX_IMAGE:
        raise LoadError(f"imagem com {len(image)} bytes; o teto da carga e {MAX_IMAGE}. "
                        "Este programa so carrega imagens da SRAM (bancada, bam_flasher), nao o app")


def probe_overrun(link) -> bytes:
    """Um byte extra depois dos N dados: o BAM deve parar de ecoar. Se ecoar o byte, o contador de tamanho do
    protocolo pode estar corrompido (O'Flynn, ePrint 2020/937, 4.1), e isso e erro. Qualquer outro retorno NAO e
    eco: e a propria imagem ja falando na serial. Devolve esses bytes, para quem chamou nao os perder (o monitor
    comeca a primeira linha com eles). So faz sentido na serial: no CAN um quadro sem ACK e erro de barramento."""
    got = link.exchange(3, PROBE_BYTE)
    if got == PROBE_BYTE:
        raise LoadError("o chip ainda esperava dados depois dos N bytes do cabecalho (ecoou o byte extra): "
                        "o contador de tamanho do BAM pode estar corrompido. " + REDO)
    return got


def load(link, image: bytes, xtal: int, clock=time.monotonic, progress=lambda done, total: None,
         probe=True) -> bytes:
    """Carrega a imagem pelo BAM. Devolve os bytes lidos na sondagem do byte extra (vazio se nao sondou ou nada
    veio): sao o comeco do que a imagem ja esteja falando na serial."""
    check_image(image)
    limit = watchdog_s(xtal) * WDT_MARGIN

    def send(step, data, silence):
        for i in range(0, len(data), link.chunk):
            part = data[i:i + link.chunk]
            echo = link.exchange(step, part)
            if not echo:
                raise LoadError(silence(i))
            if echo != part:
                raise LoadError(f"eco diferente no passo {step}, byte {i}: enviado {part.hex()}, voltou {echo.hex()}. {REDO}")
            if step == 3:
                progress(i + len(part), len(data))
                if clock() - start > limit:
                    raise LoadError(f"carga lenta demais: o watchdog do chip esta para reinicia-lo. {REDO}")

    send(1, PASSWORD, lambda i:
         "nenhuma resposta do chip. Conferir: modo de boot (RSTCFG, BOOTCFG1, PLLCFG1), RX/TX ou CANH/CANL, GND comum, "
         "nivel de tensao e cristal (a taxa depende dele)" if i == 0 else f"o chip parou no meio da senha. {REDO}")
    start = clock()
    send(2, struct.pack(">II", LOAD_ADDR, len(image)), lambda i:
         "o chip recebeu a senha e se calou: a senha publica foi RECUSADA. A Flash tem outra senha, que nao temos; "
         "parar aqui (docs/bancada.md, 2.2)" if i == 0 else f"o chip parou no meio do endereco. {REDO}")
    estimate = (clock() - start) / 8 * (8 + len(image))
    if estimate > limit:
        raise LoadError(f"adaptador lento: a carga levaria {estimate:.0f} s e o watchdog do chip permite {limit:.0f} s com "
                        f"folga. Nenhum dado foi enviado. Num FTDI, baixar o latency_timer para 1 ms. {REDO}")
    send(3, image, lambda i: f"o chip parou de responder no byte {i} de {len(image)} (reinicio?). {REDO}")
    if probe and getattr(link, "can_probe", False):
        return probe_overrun(link)
    return b""


def monitor(port, out=sys.stdout, prefix: bytes = b"") -> None:
    """Primeira linha da imagem de bancada na taxa do BAM; as seguintes em 115200 (bancada.h). prefix: bytes ja
    lidos na sondagem do byte extra, que sao o comeco dessa primeira linha (senao o primeiro caractere se perde)."""
    def show(data):
        out.write(data.decode("ascii", "replace"))
        out.flush()
    line = prefix
    end = time.monotonic() + 3.0
    while not line.endswith(b"\n") and time.monotonic() < end:
        line += port.read(1)
    show(line)
    if b"clk=vou_ligar_o_pll" not in line:
        print("aviso: a primeira linha nao veio como esperado; a imagem foi gerada com UART_PADS=1?", file=sys.stderr)
    port.baudrate = 115200
    print("monitor em 115200; Ctrl-C sai", file=sys.stderr)
    try:
        while True:
            show(port.read(64))
    except KeyboardInterrupt:
        pass


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("via", choices=("serial", "can"))
    ap.add_argument("port", help="ex.: /dev/ttyUSB0; no CAN, o adaptador CYD ou can0")
    ap.add_argument("xtal", type=int, help="cristal medido, valor nominal em Hz")
    ap.add_argument("image")
    ap.add_argument("--monitor", action="store_true", help="so serial: mostra o que a imagem de bancada responde")
    args = ap.parse_args()
    if not 8_000_000 <= args.xtal <= 20_000_000:
        ap.error("cristal fora de 8 a 20 MHz (valor em Hz, ex.: 8000000)")
    if args.monitor and args.via == "can":
        ap.error("--monitor so vale na serial")

    def progress(done, total):
        if done % 1024 == 0 or done == total:
            print(f"\r  {done}/{total} bytes", end="\n" if done == total else "", flush=True)

    try:
        with open(args.image, "rb") as f:
            image = f.read()
        check_image(image)
        if args.via == "serial":
            import serial
            with serial.Serial(args.port, serial_baud(args.xtal), timeout=ECHO_S) as port:
                try:
                    port.set_low_latency_mode(True)
                except (OSError, ValueError, AttributeError, NotImplementedError):
                    pass
                print(f"serial a {port.baudrate} baud")
                leftover = load(SerialLink(port), image, args.xtal, progress=progress)
                print("carga completa; o eco confere")
                if args.monitor:
                    monitor(port, prefix=leftover)
        else:
            with can_port.open_can(args.port, can_bitrate(args.xtal)) as sock:
                print(f"CAN a {can_bitrate(args.xtal)} bit/s")
                load(CanLink(sock), image, args.xtal, progress=progress)
            print("carga completa; o eco confere")
            if not args.port.startswith("/"):
                print(f"As imagens falam a 500 kbit/s: sudo ip link set {args.port} down; "
                      f"sudo ip link set {args.port} up type can bitrate 500000 restart-ms 100")
        return 0
    except (LoadError, OSError) as e:
        print(f"\nfalhou: {e}", file=sys.stderr)
    except ImportError:
        print("falta o pyserial", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
