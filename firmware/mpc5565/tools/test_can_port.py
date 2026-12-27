#!/usr/bin/env python3
"""can_port.CydCan contra o protocolo real do firmware do CYD (sim_cyd.cpp), e o carregador do BAM por cima dele.
Uso: test_can_port.py <sim_cyd> [sim_leitor com SIM_CAN]      com o segundo, le uma Flash inteira pelo CYD"""
import errno
import os
import random
import socket
import subprocess
import sys
import tempfile
import threading

sys.dont_write_bytecode = True
import bam_load  # noqa: E402
import boot_can_update  # noqa: E402
import can_port as c  # noqa: E402
import le_flash  # noqa: E402

SIM = sys.argv[1]


class Port:
    def __init__(self, sock):
        self.sock, self.timeout = sock, 1.0
        self.in_waiting = 4096

    def write(self, data):
        self.sock.sendall(data)

    def read(self, n):
        self.sock.settimeout(self.timeout or 0.0001)
        try:
            return self.sock.recv(n)
        except (TimeoutError, BlockingIOError):
            return b""

    def close(self):
        self.sock.close()


class Cyd:
    def __init__(self, bitrate=500000, *args):
        self.pc, a = socket.socketpair()
        self.bus, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.p = subprocess.Popen([SIM, str(a.fileno()), str(b.fileno()), *args], pass_fds=[a.fileno(), b.fileno()])
        a.close()
        b.close()
        self.can = c.CydCan(Port(self.pc), bitrate)
        self.can.settimeout(1.0)
        self.bus.settimeout(1.0)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.pc.close()
        self.bus.close()
        self.p.kill()
        self.p.wait()


def f(can_id, data):
    return c.FRAME.pack(can_id, len(data), data)


def ida_e_volta():
    with Cyd() as e:
        for data in (b"", b"\x00", bytes(range(0xF8, 0x100))):
            for can_id in (0, 0x6F0, 0x7FF):
                e.can.send(f(can_id, data))
                raw = e.bus.recv(16)
                assert (raw[:5], raw[8:]) == (f(can_id, data)[:5], f(can_id, data)[8:])
                e.bus.send(f(can_id, data))
                assert e.can.recv(16) == f(can_id, data)
        e.can.settimeout(0.05)
        try:
            e.can.recv(16)
            raise AssertionError("recebeu do nada")
        except TimeoutError:
            pass


def esp32_reiniciado():
    with Cyd(500000, "lixo") as e:
        e.can.send(f(0x123, b"abc"))
        assert e.bus.recv(16)[8:11] == b"abc"


def quadro_antes_da_confirmacao():
    with Cyd() as e:
        for i in range(200):
            e.bus.send(f(0x6F1, bytes([i])))
            e.can.send(f(0x6F0, bytes([i])))
        assert [e.can.recv(16)[8] for _ in range(200)] == list(range(200))


def fila_cheia_e_recuperacao():
    with Cyd() as e:
        sent = 0
        try:
            while sent < 100000:
                e.can.send(f(1, b"x"))
                sent += 1
            raise AssertionError("nunca encheu")
        except OSError as err:
            assert err.errno == errno.ENOBUFS, err
        link = boot_can_update.Link(e.can)
        assert link.send(b"W", 0.0) is False
        for _ in range(sent):
            e.bus.recv(16)
        assert link.send(b"W") is True


def linha_corrompida():
    with Cyd() as e:
        for bad in (b"t6F18001122", b"t6F19001122334455667788", b"tXYZ0", b"t", b"t6F1200G1", b"t6F11\xff\xfe"):
            e.can.buf += bad + b"\r"
        e.bus.send(f(0x6F1, b"ok"))
        assert e.can.recv(16) == f(0x6F1, b"ok")
        for bad in (b"t8001AA", b"t6F19", b"t6F1", b"t6F0211", b"t6F01A", b"t6f0100", b"x", b"B500000", b"O", b"A", b"P", b"t" * 300):
            e.can.port.write(bad + b"\r")
            assert e.can._line(1.0) == b"?", bad
        e.can.send(f(0x6F0, b"ok"))
        assert e.bus.recv(16)[8:10] == b"ok"


def taxas():
    for rate in c.RATES:
        with Cyd(rate) as e:
            e.can.send(f(1, b""))
            assert e.bus.recv(16)[5] == rate // 10000
    try:
        Cyd(300000)
        raise AssertionError("aceitou 300 kbit/s")
    except c.CanPortError:
        pass


def autoteste():
    with Cyd(0) as e:
        assert e.can.self_test() == {200000: True, 250000: True, 400000: False, 500000: True}
        assert e.can.pins() == "1101000000"
        e.can.light(0)
        e.can.light(255)
        for bad in (b"L", b"L256", b"L1x", b"L0001"):
            e.can.port.write(bad + b"\r")
            assert e.can._line(1.0) == b"?", bad


def porta_errada():
    a, b = socket.socketpair()
    c.CONNECT_S, old = 0.1, c.CONNECT_S
    try:
        c.CydCan(Port(a), 500000)
        raise AssertionError("aceitou uma porta muda")
    except c.CanPortError:
        pass
    finally:
        c.CONNECT_S = old
        b.close()


def carga_pelo_bam():
    image = random.Random(1).randbytes(9216)
    with Cyd(400000) as e:
        got = {}

        def bam():
            step, buf = 1, b""
            e.bus.settimeout(5)
            while "image" not in got:
                can_id, n, data = c.FRAME.unpack(e.bus.recv(16))
                assert can_id == 0x010 + step
                buf += data[:n]
                if step < 3 and len(buf) == 8:
                    got[step], step, buf = buf, step + 1, b""
                elif step == 3 and len(buf) == len(image):
                    got["image"] = buf
                e.bus.send(f(can_id & 3, data[:n]))
        t = threading.Thread(target=bam, daemon=True)
        t.start()
        bam_load.load(bam_load.CanLink(e.can), image, 16000000)
        t.join(5)
        assert got["image"] == image and got[1] == bam_load.PASSWORD


def backup_inteiro():
    flash = bytearray(random.Random(2).randbytes(0x200000))
    flash[0:2] = b"\x00\x5a"
    shadow = bytearray(b"\xff" * 0x400)
    shadow[0x1D8:0x1E4] = bam_load.PASSWORD + b"\x55\xaa\x55\xaa"
    with Cyd() as e, tempfile.TemporaryDirectory() as d:
        mem = os.path.join(d, "mem")
        with open(mem, "wb") as out:
            out.write(flash + shadow)
        p = subprocess.Popen([sys.argv[2], str(e.bus.fileno()), mem, str(0x80000002), str(0x10000)], pass_fds=[e.bus.fileno()])
        try:
            assert le_flash.backup(le_flash.CanLink(e.can), os.path.join(d, "bk"), log=lambda m: None) == 0
            with open(os.path.join(d, "bk", "flash.bin"), "rb") as got:
                assert got.read() == flash
        finally:
            p.kill()
            p.wait()


def main() -> int:
    cases = [ida_e_volta, esp32_reiniciado, quadro_antes_da_confirmacao, fila_cheia_e_recuperacao, linha_corrompida, taxas,
             autoteste, porta_errada, carga_pelo_bam]
    if len(sys.argv) > 2:
        cases = [backup_inteiro]
    failed = 0
    for case in cases:
        try:
            case()
        except Exception as e:   # noqa: BLE001
            failed += 1
            print(f"FAIL {case.__name__}: {type(e).__name__}: {e}")
    print(f"test_can_port: {len(cases) - failed} PASS, {failed} FAIL")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
