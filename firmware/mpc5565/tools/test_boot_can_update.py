#!/usr/bin/env python3
"""boot_can_update.py contra o codigo do bootloader rodando no PC (sim_bootloader.cpp), com quadros perdidos e quedas.

Uso: test_boot_can_update.py <sim> <sim com os portoes desligados> [e83_openems_app.bin]
"""
import contextlib
import io
import os
import random
import re
import socket
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from unittest import mock

sys.dont_write_bytecode = True
import boot_can_update as u  # noqa: E402
import carimba_app  # noqa: E402

BASE = carimba_app.BASE
SIM, SIM_OFF = sys.argv[1:3]
rng = random.Random(83)
LOW = rng.randbytes(BASE)   # estagio 1 e NVM: tem de sair intacto de todos os casos


class NoisyLink(u.Link):
    """Quadros de outros modulos no meio dos nossos, com bytes que seriam comandos."""

    def send(self, data, give_up_s=1.0):
        for i in range(0, len(data), 8):
            self.sock.send(u.FRAME.pack(0x100 + i, 4, b"WEPJ"))
            if not super().send(data[i:i + 8], give_up_s):
                return False
        return True


def make_app(n: int, seed: int) -> bytes:
    body = random.Random(seed).randbytes(n - 200) + b"\xff" * 100 + b"\x01" * 84
    return carimba_app.stamp(struct.pack(">IIII", carimba_app.MAGIC, BASE + 0x20, 0, 0) + body)


SMALL = make_app(3000, 1)
OLD = make_app(200000, 2)
REAL = open(sys.argv[3], "rb").read() if len(sys.argv) > 3 else make_app(150000, 3)


def run(flash: bytes, image: bytes, fault=(), sim=SIM, before=(), link=u.Link):
    """Devolve (excecao ou None, linha final do simulador, Flash final)."""
    pc, ecu = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    with tempfile.NamedTemporaryFile() as f, pc:
        f.write(flash)
        f.flush()
        pc.settimeout(1.0)
        for can_id, data in before:
            pc.send(u.FRAME.pack(can_id, len(data), data))
        p = subprocess.Popen([sim, str(ecu.fileno()), f.name, *map(str, fault)], pass_fds=[ecu.fileno()],
                             stdout=subprocess.PIPE, text=True)
        ecu.close()
        err = None
        try:
            u.update(link(pc), image, lambda m: None)
        except (u.UpdateError, u.JumpUnconfirmed) as e:
            err = e
        pc.shutdown(socket.SHUT_WR)
        out = p.communicate(timeout=20)[0].strip()
        with open(f.name, "rb") as g:
            return err, out, g.read()


def flash_with(app: bytes = b"") -> bytes:
    return (LOW + app).ljust(0x200000, b"\xff")


def ok(result, image) -> None:
    err, out, flash = result
    assert err is None, repr(err)
    assert out == f"saltou 0x{carimba_app.check(image):08x}", out
    assert flash[:BASE] == LOW
    assert flash[BASE:BASE + len(image)] == image


def sobre_app_antigo():
    ok(run(flash_with(OLD), REAL), REAL)


def flash_vazia():
    ok(run(flash_with(), REAL), REAL)


def w_na_fila():
    ok(run(flash_with(OLD), SMALL, before=[(u.CMD_ID, b"W")] * 20), SMALL)


def trafego_alheio():
    ok(run(flash_with(OLD), SMALL, link=NoisyLink), SMALL)


def quadro_perdido():
    ok(run(flash_with(OLD), SMALL, ("rx", 20)), SMALL)


def quadro_corrompido():
    ok(run(flash_with(OLD), SMALL, ("bit", 21)), SMALL)


def resposta_perdida():
    ok(run(flash_with(OLD), SMALL, ("tx", 7)), SMALL)


def salto_sem_resposta():
    err, out, flash = run(flash_with(OLD), SMALL, ("jk", 0))
    assert isinstance(err, u.JumpUnconfirmed) and out.startswith("saltou"), (err, out)
    assert flash[BASE:BASE + len(SMALL)] == SMALL


def queda_e_nova_tentativa():
    err, out, flash = run(flash_with(OLD), SMALL, ("off", 200))
    assert isinstance(err, u.UpdateError) and out.startswith("desligou"), (err, out)
    assert flash[:BASE] == LOW and flash[BASE:BASE + 32] == b"\xff" * 32
    ok(run(flash, SMALL), SMALL)


def portoes_desligados():
    pc_flash = flash_with(OLD)
    err, _, flash = run(pc_flash, SMALL, sim=SIM_OFF)
    assert isinstance(err, u.UpdateError) and "ERASE_VERIFIED" in str(err), err
    assert flash == pc_flash


def tabela_de_blocos():
    src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bam_flasher.c"), encoding="utf-8").read()
    rows = re.findall(r"^    \{ (\w+), (\w+), \d+u, (?:true|false) \}", src, re.M)
    first = len(rows) - len(u.BLOCKS)
    assert first == 6 and u.BLOCKS == [(i, int(a.rstrip("u"), 0)) for i, (a, _) in enumerate(rows) if i >= first]
    assert {int(s.rstrip("u"), 0) for _, s in rows[first:]} == {0x20000}


def arquivo_ruim_nao_abre_o_can():
    bad = bytearray(SMALL)
    bad[1000] ^= 1
    with tempfile.TemporaryDirectory() as d, mock.patch.object(u, "open_can") as opened:
        for i, data in enumerate((b"", bytes(bad), SMALL[:-8], b"\0" * 64, SMALL + b"\xff" * 8)):
            path = os.path.join(d, str(i))
            with open(path, "wb") as f:
                f.write(data)
            with mock.patch.object(sys, "argv", ["x", "can0", path]), contextlib.redirect_stderr(io.StringIO()):
                assert u.main() == 1, i
        assert not opened.called


def main() -> int:
    arquivo_ruim_nao_abre_o_can()
    tabela_de_blocos()
    cases = [sobre_app_antigo, flash_vazia, w_na_fila, trafego_alheio, quadro_perdido, quadro_corrompido,
             resposta_perdida, salto_sem_resposta, queda_e_nova_tentativa, portoes_desligados]
    failed = 0
    with ThreadPoolExecutor(4) as pool:
        for case, fut in [(c, pool.submit(c)) for c in cases]:
            try:
                fut.result()
            except Exception as e:   # noqa: BLE001
                failed += 1
                print(f"FAIL {case.__name__}: {type(e).__name__}: {e}")
    print(f"test_boot_can_update: {len(cases) + 2 - failed} PASS, {failed} FAIL")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
