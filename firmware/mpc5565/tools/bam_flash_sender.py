#!/usr/bin/env python3
"""Grava e apaga a Flash da E83 pela imagem bam_flasher (bam_flasher_cmd.c), ja carregada com bam_load.py.
NAO testado com a placa: so contra o codigo da imagem no PC (test_bam_flash_sender.py). So depois do backup COMPLETO
(le_flash.py, saida 0); docs/bancada.md, 2.4.

Uso (via = serial ou can; no CAN, porta = adaptador CYD ou can0 a 500 kbit/s):
    bam_flash_sender.py serial /dev/ttyUSB0 ping
    bam_flash_sender.py can /dev/ttyUSB0 program 0x00020000 imagem.bin
    bam_flash_sender.py can /dev/ttyUSB0 erase 2
"""
import argparse
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import boot_can_update  # noqa: E402
import le_flash  # noqa: E402

PAGE = 32                # E83_NVM_PAGE (nvm_layout.h): maior pedaco que um programa aceita de uma vez
TIMEOUT_S = 4.5          # o chip espera ate 2 s por byte e descarta por ate 1 s: reenviar antes misturaria os quadros
ERASE_TIMEOUT_S = 20.0   # o chip desiste em 12 s num bloco de 128 KB (ERASE_TIMEOUT_TB, bam_flasher.c)
RETRIES = 3


class FlashError(Exception):
    pass


def ping(link) -> bool:
    link.drain()
    link.send(b"S")
    return link.recv(1) == b"K"


def program(link, addr: int, data: bytes, log=print) -> None:
    if not data or len(data) % 8 or addr % 8:
        raise FlashError("arquivo vazio, ou tamanho/endereco que nao e multiplo de 8; nada foi enviado")
    if not ping(link):
        raise FlashError("sem resposta da imagem bam_flasher; nada foi gravado")
    # Nenhum pedaco cruza uma pagina de 32 B.
    off = 0
    while off < len(data):
        at = addr + off
        chunk = data[off:off + PAGE - at % PAGE]
        body = struct.pack("<II", at, len(chunk)) + chunk
        want = struct.pack("<I", zlib.crc32(chunk))
        for attempt in range(RETRIES):
            if attempt and not ping(link):
                continue
            link.send(b"P" + body + struct.pack("<I", zlib.crc32(body)))
            status = link.recv(1, TIMEOUT_S)
            if status == b"K" and link.recv(4) == want:
                break
        else:
            raise FlashError(f"parou em 0x{at:08x} depois de {RETRIES} tentativas; {off} de {len(data)} bytes gravados e "
                             "conferidos. Conferir WRITE_VERIFIED=1 na imagem e se o bloco estava apagado")
        off += len(chunk)
        if off % 1024 < PAGE or off == len(data):
            log(f"  0x{at:08x}: {off}/{len(data)}")


def erase(link, index: int) -> None:
    if not ping(link):
        raise FlashError("sem resposta da imagem bam_flasher; nada foi apagado")
    body = struct.pack("<I", index)
    link.send(b"E" + body + struct.pack("<I", zlib.crc32(body)))
    status = link.recv(1, ERASE_TIMEOUT_S)
    if status != b"K":
        why = "recusado ou falhou" if status == b"F" else "sem resposta: o bloco pode ter sido apagado ou nao"
        raise FlashError(f"bloco {index}: {why}. Conferir ERASE_VERIFIED=1 na imagem")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("via", choices=("serial", "can"))
    ap.add_argument("port")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ping", help="so confere se a imagem responde")
    p = sub.add_parser("program", help="grava um arquivo a partir de um endereco")
    p.add_argument("addr", type=lambda s: int(s, 0))
    p.add_argument("file")
    p = sub.add_parser("erase", help="apaga um bloco pelo indice de e83_flash_blocks (bam_flasher.c)")
    p.add_argument("index", type=lambda s: int(s, 0))
    args = ap.parse_args()

    def run(link) -> None:
        if args.cmd == "ping":
            if not ping(link):
                raise FlashError("sem resposta")
            print("ok")
        elif args.cmd == "program":
            with open(args.file, "rb") as f:
                data = f.read()
            program(link, args.addr, data)
            print(f"gravacao completa: {len(data)} B em 0x{args.addr:08x}, relidos e conferidos por crc32")
        else:
            erase(link, args.index)
            print(f"bloco {args.index}: apagado")

    try:
        if args.via == "serial":
            import serial
            with serial.Serial(args.port, 115200, timeout=1.0) as port:
                run(le_flash.SerialLink(port))
        else:
            with boot_can_update.open_can(args.port) as sock:
                run(le_flash.CanLink(sock))
        return 0
    except (FlashError, boot_can_update.UpdateError, OSError) as e:
        print(f"falhou: {e}", file=sys.stderr)
    except ImportError:
        print("falta o pyserial", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
