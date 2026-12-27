#!/usr/bin/env python3
"""bam_flash_sender.py contra o codigo da imagem de gravacao no PC (sim_bam_flasher.cpp).
Uso: test_bam_flash_sender.py <sim> <sim com os portoes desligados>"""
import os
import random
import socket
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
import bam_flash_sender as s  # noqa: E402
import le_flash  # noqa: E402

SIM, SIM_OFF = sys.argv[1:3]
rng = random.Random(83)
OLD = rng.randbytes(0x200000)
IMAGE = rng.randbytes(5000)


class Port:
    def __init__(self, sock):
        self.sock, self.timeout = sock, 1.0

    def write(self, data):
        self.sock.sendall(data)

    def read(self, n):
        out = b""
        self.sock.settimeout(self.timeout)
        try:
            while len(out) < n and (part := self.sock.recv(n - len(out))):
                out += part
        except TimeoutError:
            pass
        return out


def run(fn, sim=SIM, fault=(), flash=OLD):
    """Devolve (erro ou None, Flash final)."""
    pc, ecu = socket.socketpair()
    with tempfile.NamedTemporaryFile() as f:
        f.write(flash)
        f.flush()
        p = subprocess.Popen([sim, str(ecu.fileno()), f.name, *map(str, fault)], pass_fds=[ecu.fileno()])
        ecu.close()
        err = None
        try:
            fn(le_flash.SerialLink(Port(pc)))
        except s.FlashError as e:
            err = str(e)
        pc.close()
        assert p.wait(timeout=20) == 0
        with open(f.name, "rb") as g:
            return err, g.read()


def quiet(link, addr, data):
    s.program(link, addr, data, log=lambda m: None)


def apaga_e_grava():
    for fault in ((), ("perde", 9)):   # a pagina cuja resposta sumiu e regravada com o mesmo dado
        def job(link):
            s.erase(link, 2)
            quiet(link, 0x10008, IMAGE)
        err, flash = run(job, fault=fault)
        assert err is None, err
        assert flash[0x10008:0x10008 + 5000] == IMAGE
        assert flash[:0x10000] == OLD[:0x10000] and flash[0x1C000:] == OLD[0x1C000:]
        assert flash[0x10000:0x10008] == b"\xff" * 8


def bloco_nao_apagado():
    err, flash = run(lambda link: quiet(link, 0x10000, IMAGE))
    assert err and "parou em 0x00010000" in err and flash == OLD, err


def portoes_desligados():
    for fn in (lambda link: s.erase(link, 2), lambda link: quiet(link, 0x10000, IMAGE)):
        err, flash = run(fn, sim=SIM_OFF)
        assert err and "VERIFIED" in err and flash == OLD, err


def indice_e_shadow_recusados():
    for fn in (lambda link: s.erase(link, 99), lambda link: quiet(link, 0x00FFFDD8, bytes(8))):
        err, flash = run(fn)
        assert err and flash == OLD, err


def arquivo_ruim_nao_envia():
    for addr, data in ((0, b""), (0, bytes(12)), (4, bytes(8))):
        try:
            s.program(None, addr, data)
            raise AssertionError("aceitou")
        except s.FlashError:
            pass


def main() -> int:
    cases = [apaga_e_grava, bloco_nao_apagado, portoes_desligados, indice_e_shadow_recusados, arquivo_ruim_nao_envia]
    failed = 0
    for case in cases:
        try:
            case()
        except Exception as e:   # noqa: BLE001
            failed += 1
            print(f"FAIL {case.__name__}: {type(e).__name__}: {e}")
    print(f"test_bam_flash_sender: {len(cases) - failed} PASS, {failed} FAIL")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
