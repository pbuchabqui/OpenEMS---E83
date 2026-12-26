#!/usr/bin/env python3
"""Grava length e crc no cabecalho da imagem do estagio 2 (mpc5565/boot_image.h). Sem isso o bootloader recusa o app.

Uso: carimba_app.py entrada.bin saida.bin
A entrada comeca em M0 (0x00040000), sem o .rchw: objcopy -O binary --remove-section .rchw --gap-fill 0xFF.
"""
import struct
import sys
import zlib

BASE = 0x00040000
END = 0x001FFFC0
MAGIC = 0x45383341


def _head(data: bytes) -> tuple[int, int]:
    if len(data) <= 16 or len(data) > END - BASE or len(data) % 8:
        raise ValueError(f"tamanho invalido: {len(data)} B")
    magic, entry = struct.unpack(">II", data[:8])
    if magic != MAGIC:
        raise ValueError(f"magic 0x{magic:08x} no inicio: a imagem nao comeca em M0?")
    if entry % 4 or not BASE + 16 <= entry < BASE + len(data):
        raise ValueError(f"entry 0x{entry:08x} fora da imagem")
    return magic, entry


def _crc(data: bytes) -> int:
    return zlib.crc32(data[16:], zlib.crc32(data[:12]))


def stamp(data: bytes) -> bytes:
    data += b"\xff" * (-len(data) % 8)
    data = struct.pack(">III", *_head(data), len(data)) + data[12:]
    return data[:12] + struct.pack(">I", _crc(data)) + data[16:]


def check(data: bytes) -> int:
    """Confere uma imagem ja carimbada, como o estagio 1 fara; devolve o entry."""
    _, entry = _head(data)
    length, crc = struct.unpack(">II", data[8:16])
    if length != len(data) or crc != _crc(data):
        raise ValueError("tamanho ou crc do cabecalho nao confere: imagem truncada, corrompida ou sem carimbo")
    return entry


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    with open(sys.argv[1], "rb") as f:
        data = f.read()
    try:
        out = stamp(data)
    except ValueError as e:
        print(f"carimba_app: {e}", file=sys.stderr)
        return 1
    with open(sys.argv[2], "wb") as f:
        f.write(out)
    print(f"carimba_app: {sys.argv[2]}: {len(out)} B a partir de 0x{BASE:08x}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
