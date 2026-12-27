#!/usr/bin/env python3
"""le_flash.py contra o codigo da imagem de leitura rodando no PC (sim_leitor.cpp).
Uso: test_le_flash.py <serial|can> <sim>"""
import os
import random
import socket
import struct
import subprocess
import sys
import tempfile
import zlib
from concurrent.futures import ThreadPoolExecutor

sys.dont_write_bytecode = True
import bam_load  # noqa: E402
import le_flash as r  # noqa: E402

VIA, SIM = sys.argv[1:3]
SERIAL_BOOT, DISNEX = 0x80000002, 0x00010000   # RSR com BOOTCFG = 01; CCR
rng = random.Random(5565)
SHADOW = bytearray(b"\xff" * 0x400)
SHADOW[0x1D8:0x1E0] = bam_load.PASSWORD
SHADOW[0x1E0:0x1E4] = b"\x12\x34\x55\xaa"
FLASH = bytearray(rng.randbytes(0x200000))
for a in r.BOOT_BLOCKS:
    FLASH[a:a + 2] = b"\x00\x00"
FLASH[0x10000:0x10002] = b"\x00\x5a"
FLASH, SHADOW = bytes(FLASH), bytes(SHADOW)


class SockPort:
    """Porta do pyserial sobre um socket."""
    def __init__(self, sock):
        self.sock, self.timeout = sock, 1.0

    def write(self, data):
        self.sock.sendall(data)

    def read(self, n):
        out = b""
        self.sock.settimeout(self.timeout)
        while len(out) < n:
            try:
                part = self.sock.recv(n - len(out))
            except TimeoutError:
                break
            if not part:
                break
            out += part
        return out


class Ecu:
    def __init__(self, *faults, flash=FLASH, shadow=SHADOW, rsr=SERIAL_BOOT, ccr=DISNEX):
        self.args = [str(rsr), str(ccr), *map(str, faults)]
        self.mem = flash + shadow

    def __enter__(self):
        kind = socket.SOCK_STREAM if VIA == "serial" else socket.SOCK_SEQPACKET
        self.pc, ecu = socket.socketpair(socket.AF_UNIX, kind)
        self.dir = tempfile.TemporaryDirectory()
        path = os.path.join(self.dir.name, "mem")
        with open(path, "wb") as f:
            f.write(self.mem)
        self.p = subprocess.Popen([SIM, str(ecu.fileno()), path, *self.args], pass_fds=[ecu.fileno()])
        ecu.close()
        self.link = r.SerialLink(SockPort(self.pc)) if VIA == "serial" else r.CanLink(self.pc)
        self.out = os.path.join(self.dir.name, "backup")
        return self

    def __exit__(self, *exc):
        self.pc.close()
        self.code = self.p.wait(timeout=5)
        self.dir.cleanup()
        if exc[0] is None:
            assert self.code == 0, f"simulador saiu com {self.code}"

    def backup(self):
        return r.backup(self.link, self.out, log=lambda m: None)

    def file(self, name):
        with open(os.path.join(self.out, name), "rb") as f:
            return f.read()


def raises(exc, want, fn):
    try:
        fn()
    except exc as e:
        assert want in str(e), e
        return
    raise AssertionError(f"esperava {exc.__name__}: {want}")


def full(*faults, **kw):
    with Ecu(*faults, **kw) as e:
        drains, orig = [], e.link.drain
        e.link.drain = lambda: (drains.append(1), orig())
        assert e.backup() == 0
        # Cada falha pega de fato. A resposta atrasada pode custar duas: a sobra dela e recusada no bloco seguinte.
        extra = len(drains) - 1 - len(faults) // 2
        assert extra in ((0, 1) if "tarde" in faults else (0,)), f"{len(drains)} ressincronizacoes"
        assert e.file("flash.bin") == FLASH and e.file("shadow.bin") == e.mem[-0x400:]
        assert sorted(os.listdir(e.out)) == ["flash.bin", "relatorio.txt", "shadow.bin"]
        assert all(os.stat(os.path.join(e.out, n)).st_mode & 0o77 == 0 for n in (".", "flash.bin", "relatorio.txt"))
        assert bam_load.PASSWORD.hex() not in e.file("relatorio.txt").decode().lower()


def completo():
    full()


def respostas_ruins():
    full("perde", 3, "bit", 40, "perde1", 90)


def resposta_atrasada():
    full("tarde", 200)


def boot_pela_flash_invalida():
    full(rsr=0x80000000, ccr=0, shadow=b"\xff" * 0x400)


def bloqueada():
    with Ecu(ccr=0) as e:   # o simulador sai com 7 se a Flash for tocada
        raises(r.Blocked, "censura", e.backup)
        assert not os.path.exists(e.out)
        raises(r.ReadError, "recusou", lambda: r.read_block(e.link, 0, 1024))


def boot_externo():
    for cfg in (4, 6):
        with Ecu(rsr=0x80000000 | cfg) as e:
            raises(r.ReadError, "BOOTCFG", e.backup)


def ecc_ruim():
    with Ecu("ecc", 0x123458, "ecc", 0xFFFC10) as e:
        assert e.backup() == 2
        got = e.file("flash.INCOMPLETO.bin")
        assert got[0x123458:0x123460] == b"\xff" * 8
        assert got[:0x123458] == FLASH[:0x123458] and got[0x123460:] == FLASH[0x123460:]
        report = e.file("relatorio.txt").decode()
        assert "0x00123458" in report and "0x00fffc10" in report and "INCOMPLETO" in report
        assert not os.path.exists(os.path.join(e.out, "flash.bin"))


def leituras_diferentes():
    with Ecu("dif", 0x1FFFF8) as e:
        raises(r.ReadError, "0x001ffff8", e.backup)
        assert sorted(os.listdir(e.out)) == ["flash.bin.part", "shadow.bin.part"]


def chip_some():
    with Ecu("morre", 50) as e:
        raises(r.ReadError, "reiniciado", e.backup)


def vigia():
    with Ecu() as e:
        lines = []
        assert r.watch(e.link, 0.01, lines.append) == 0 and "sem reiniciar" in lines[-1], lines
        recv, left = e.link.recv, [6]

        def dying(*a):
            left[0] -= 1
            return recv(*a) if left[0] > 0 else b""
        e.link.recv = dying
        assert r.watch(e.link, 1, lines.append) == 1 and "reiniciou" in lines[-1], lines


def conteudo_suspeito():
    info = r.Info(0x55650010, SERIAL_BOOT, DISNEX, 0)
    assert r.assess(info, {"flash": FLASH, "shadow": SHADOW}, []) == []
    for flash, shadow, want in ((b"\xff" * 0x200000, SHADOW, "inteira"), (b"\0" * 0x200000, SHADOW, "inteira"),
                                (FLASH[:0x10000] + b"\0\0" + FLASH[0x10002:], SHADOW, "0x5A"),
                                (FLASH, b"\xff" * 0x400, "shadow")):
        why = r.assess(info, {"flash": flash, "shadow": shadow}, [])
        assert len(why) == 1 and want in why[0], why


def faixas():
    with Ecu() as e:
        def raw(addr, n, crc_xor=0):
            head = struct.pack("<II", addr, n)
            e.link.drain()
            e.link.send(b"R" + head + struct.pack("<I", zlib.crc32(head) ^ crc_xor))
            return e.link.recv(1)
        for addr, n in ((0x200000, 8), (0x1FFFF8, 16), (0xFFFBF8, 8), (0xFFFFF8, 16), (0x1000000, 8), (0xFFFFFFF8, 16),
                        (4, 8), (0, 12), (0, 0), (0, 1032), (0, 0x80000000)):
            assert raw(addr, n) == b"F", (hex(addr), n)
        assert raw(0, 8, 1) == b"F"
        for addr, n in ((0x1FFFF8, 8), (0xFFFFF8, 8), (0, 1024)):
            assert raw(addr, n) == b"K", hex(addr)


def destino():
    with tempfile.TemporaryDirectory() as d:
        repo = os.path.join(d, "repo", "sub")
        os.makedirs(repo)
        os.mkdir(os.path.join(d, "repo", ".git"))
        os.symlink(repo, os.path.join(d, "atalho"))
        for p in (os.path.join(repo, "x"), os.path.join(d, "atalho", "x")):
            raises(r.ReadError, "repositorio", lambda: r.check_output(p))
        raises(r.ReadError, "ja existe", lambda: r.check_output(d))
        raises(r.ReadError, "nao existe", lambda: r.check_output(os.path.join(d, "a", "b")))
        assert r.check_output(os.path.join(d, "novo")) == os.path.realpath(os.path.join(d, "novo"))


def main() -> int:
    cases = [completo, respostas_ruins, resposta_atrasada, boot_pela_flash_invalida, bloqueada, boot_externo, ecc_ruim, leituras_diferentes,
             chip_some, vigia, conteudo_suspeito, faixas, destino]
    if VIA == "can":   # so o que depende do transporte; o resto e o mesmo codigo da serial
        cases = [respostas_ruins, resposta_atrasada, bloqueada, ecc_ruim, chip_some, faixas]
    failed = 0
    with ThreadPoolExecutor(3) as pool:
        for case, fut in [(c, pool.submit(c)) for c in cases]:
            try:
                fut.result()
            except Exception as e:   # noqa: BLE001
                failed += 1
                print(f"FAIL {case.__name__}: {type(e).__name__}: {e}")
    print(f"test_le_flash ({VIA}): {len(cases) - failed} PASS, {failed} FAIL")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
