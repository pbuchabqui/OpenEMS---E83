#!/usr/bin/env python3
"""Lado do PC do protocolo da imagem bam_flasher (ver bam_flasher_main.c). NAO EXECUTADO: sem placa ainda.

Fala com a imagem ja carregada e rodando na SRAM pelo boot serial (o carregador que manda essa imagem em si
para o BAM ainda nao existe - etapa 3 do roteiro, docs/bancada.md). Depende de pyserial (`pip install pyserial`).

Uso:
    python3 bam_flash_sender.py ping /dev/ttyUSB0
    python3 bam_flash_sender.py program /dev/ttyUSB0 0x00020000 imagem.bin
    python3 bam_flash_sender.py erase /dev/ttyUSB0 2
"""
import argparse
import struct
import sys
import zlib

import serial

BAUD = 115200
PAGE = 32           # E83_NVM_PAGE (nvm_layout.h): maior pedaco que um programa aceita de uma vez
TIMEOUT_S = 3.0      # por resposta; a imagem no chip tem seu proprio timeout de 2 s por byte recebido
ERASE_TIMEOUT_S = 20.0   # o chip desiste em 12 s num bloco de 128 KB (ERASE_TIMEOUT_TB, bam_flasher.c)
RETRIES = 3


def crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def ping(port: serial.Serial) -> bool:
    port.reset_input_buffer()
    port.write(b"S")
    return port.read(1) == b"K"


def program_chunk(port: serial.Serial, addr: int, chunk: bytes) -> bool:
    body = struct.pack("<II", addr, len(chunk)) + chunk
    port.reset_input_buffer()
    port.write(b"P" + body + struct.pack("<I", crc32(body)))
    status = port.read(1)
    if status != b"K":
        return False
    crc_back = port.read(4)
    if len(crc_back) != 4:
        return False
    (crc_read,) = struct.unpack("<I", crc_back)
    if crc_read != crc32(chunk):
        print(f"  aviso: crc da leitura de volta (0x{crc_read:08x}) difere do crc do pedaco enviado "
              f"(0x{crc32(chunk):08x}) em 0x{addr:08x}", file=sys.stderr)
        return False
    return True


def cmd_program(args: argparse.Namespace) -> int:
    with open(args.file, "rb") as f:
        data = f.read()
    if len(data) % 8 != 0:
        print("arquivo com tamanho que nao e multiplo de 8 (doubleword): abortando", file=sys.stderr)
        return 1
    port = serial.Serial(args.port, BAUD, timeout=TIMEOUT_S)
    try:
        if not ping(port):
            print("sem resposta da imagem (handshake 'S' -> 'K' falhou)", file=sys.stderr)
            return 1
        addr = args.addr
        total = len(data)
        for off in range(0, total, PAGE):
            chunk = data[off:off + PAGE]
            ok = False
            for attempt in range(1, RETRIES + 1):
                if program_chunk(port, addr + off, chunk):
                    ok = True
                    break
                print(f"  tentativa {attempt}/{RETRIES} falhou em 0x{addr + off:08x}", file=sys.stderr)
            if not ok:
                print(f"abortado em 0x{addr + off:08x} depois de {RETRIES} tentativas "
                      f"({off}/{total} bytes gravados e conferidos)", file=sys.stderr)
                return 1
            print(f"  0x{addr + off:08x}: {len(chunk)} B ok ({off + len(chunk)}/{total})")
        print(f"gravacao completa: {total} B em 0x{addr:08x}, cada pedaco lido de volta e conferido por crc32")
        return 0
    finally:
        port.close()


def cmd_erase(args: argparse.Namespace) -> int:
    port = serial.Serial(args.port, BAUD, timeout=TIMEOUT_S)
    try:
        if not ping(port):
            print("sem resposta da imagem (handshake 'S' -> 'K' falhou)", file=sys.stderr)
            return 1
        body = struct.pack("<I", args.index)
        port.timeout = ERASE_TIMEOUT_S
        port.write(b"E" + body + struct.pack("<I", crc32(body)))
        status = port.read(1)
        if status == b"K":
            print(f"bloco {args.index}: apagado")
            return 0
        print(f"bloco {args.index}: recusado ou falhou (resposta: {status!r})", file=sys.stderr)
        return 1
    finally:
        port.close()


def cmd_ping(args: argparse.Namespace) -> int:
    port = serial.Serial(args.port, BAUD, timeout=TIMEOUT_S)
    try:
        ok = ping(port)
        print("ok" if ok else "sem resposta")
        return 0 if ok else 1
    finally:
        port.close()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("ping", help="handshake 'S' -> 'K'")
    p.add_argument("port")
    p.set_defaults(func=cmd_ping)

    p = sub.add_parser("program", help="grava um arquivo binario a partir de um endereco")
    p.add_argument("port")
    p.add_argument("addr", type=lambda s: int(s, 0))
    p.add_argument("file")
    p.set_defaults(func=cmd_program)

    p = sub.add_parser("erase", help="apaga um bloco pelo indice de e83_flash_blocks")
    p.add_argument("port")
    p.add_argument("index", type=lambda s: int(s, 0))
    p.set_defaults(func=cmd_erase)

    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
