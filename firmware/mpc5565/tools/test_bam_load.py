#!/usr/bin/env python3
"""Testa bam_load.py contra um simulador do BAM escrito a partir do RM (15.3.2.3), com relogio virtual.
Uso: test_bam_load.py <imagem.bin> [...]   (as imagens reais da SRAM)"""
import os
import struct
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bam_load as b  # noqa: E402


class Bam:
    def __init__(self, xtal, password=b.PASSWORD, dead=False, greedy=False, greet=b""):
        self.xtal, self.password, self.dead = xtal, password, dead
        self.greedy, self.greet = greedy, greet
        self.now = 0.0
        self.deadline = b.watchdog_s(xtal)
        self.buf = b""
        self.step = 1
        self.sram = {}
        self.running = self.vle = self.addr = None

    def feed(self, step, data):
        """Devolve o eco, ou vazio se o chip ignorar."""
        if self.now > self.deadline:
            self.dead = True
        if self.dead or self.running or step != self.step:
            return b""
        self.buf += data
        if self.step == 1 and len(self.buf) == 8:
            if self.buf != self.password:
                self.dead = True
            else:
                self.deadline = self.now + b.watchdog_s(self.xtal)
            self.step, self.buf = 2, b""
        elif self.step == 2 and len(self.buf) == 8:
            self.addr, size = struct.unpack(">II", self.buf)
            self.vle, self.size = size >> 31, size & 0x7FFFFFFF
            self.step, self.buf = 3, b""
        elif self.step == 3 and (self.greedy or len(self.buf) >= self.size):
            if not self.greedy:
                self.sram, self.running = self.buf, True
            self.buf = b""
        return data


class Port:
    """Serial: byte enviado antes do eco do anterior e ignorado."""
    def __init__(self, bam, latency=0.0, corrupt_at=None):
        self.bam, self.latency, self.corrupt_at, self.count = bam, latency, corrupt_at, 0
        self.rx = b""

    def reset_input_buffer(self):
        self.rx = b""

    def write(self, data):
        echo = self.bam.feed(self.bam.step, data[:1])
        self.count += 1
        if echo and self.count == self.corrupt_at:
            echo = bytes([echo[0] ^ 0x10])
        self.rx += echo
        if self.bam.running and self.bam.greet:
            self.rx += self.bam.greet
            self.bam.greet = b""

    def read(self, n):
        self.bam.now += 20 / b.serial_baud(self.bam.xtal) + self.latency
        out, self.rx = self.rx[:n], self.rx[n:]
        return out


class Sock:
    def __init__(self, bam, corrupt_at=None):
        self.bam, self.corrupt_at, self.count, self.rx = bam, corrupt_at, 0, []

    def settimeout(self, t):
        self.t = t

    def send(self, frame):
        can_id, n, data = b.FRAME.unpack(frame)
        self.count += 1
        self.rx.append(b.FRAME.pack(0x123, 8, bytes(8)))   # trafego alheio
        if can_id & ~3 == 0x010 and (n == 8 or can_id == 0x013):
            echo = self.bam.feed(can_id & 3, data[:n])
            if echo:
                if self.count == self.corrupt_at:
                    echo = bytes([echo[0] ^ 0x10]) + echo[1:]
                self.rx.append(b.FRAME.pack(can_id & 3, len(echo), echo))

    def recv(self, n):
        self.bam.now += 130 / b.can_bitrate(self.bam.xtal)
        if not self.rx:
            self.bam.now += self.t
            raise TimeoutError
        return self.rx.pop(0)


def links(bam, **kw):
    return b.SerialLink(Port(bam, **kw)), b.CanLink(Sock(bam, **kw), clock=lambda: bam.now)


passed = failed = 0


def check(name, ok, detail=""):
    global passed, failed
    if ok:
        passed += 1
    else:
        failed += 1
        print(f"FAIL {name}: {detail}")


def refused(name, want, bam, link, image=bytes(64)):
    try:
        b.load(link, image, bam.xtal, clock=lambda: bam.now)
        check(name, False, "aceitou")
    except b.LoadError as e:
        check(name, want in str(e) and not bam.running, str(e))


check("taxas do RM", [(b.serial_baud(x), b.can_bitrate(x), round(b.watchdog_s(x), 1)) for x in (8000000, 12000000, 16000000, 20000000)]
      == [(9600, 200000, 67.1), (14400, 300000, 44.7), (19200, 400000, 33.6), (24000, 500000, 26.8)])
images = [open(p, "rb").read() for p in sys.argv[1:]]
assert images, "faltam as imagens"
for xtal in (8000000, 10000000, 16000000, 20000000):
    for image in images + [bytes(range(256)) * 64]:
        for which in (0, 1):
            bam = Bam(xtal)
            try:
                b.load(links(bam)[which], image, xtal, clock=lambda: bam.now)
                err = ""
            except b.LoadError as e:
                err = str(e)
            check(f"carga {len(image)} B, {xtal} Hz, via {which}",
                  bam.running and bam.sram == image and bam.addr == 0x40000000 and bam.vle == 0, err)
for which in (0, 1):
    bam = Bam(8000000, dead=True)
    refused("sem resposta", "nenhuma resposta", bam, links(bam)[which])
    bam = Bam(8000000, password=bytes(range(1, 9)))
    refused("senha recusada", "RECUSADA", bam, links(bam)[which])
    for at in ((3, 12, 30) if which == 0 else (1, 2, 5)):
        bam = Bam(8000000)
        refused(f"eco corrompido {at}", "eco diferente", bam, links(bam, corrupt_at=at)[which])
    for image, want in ((b"", "vazia"), (bytes(12), "multiplo de 8"), (bytes(16392), "teto")):
        bam = Bam(8000000)
        refused(f"imagem de {len(image)} B", want, bam, links(bam)[which], image)
        check("nada enviado", bam.step == 1 and not bam.buf)

# A sondagem do byte extra e SO serial: no CAN um quadro sem ACK e erro de barramento (ver CanLink.can_probe).
# Serial: o BAM que continua esperando dados (greedy) ecoa o byte extra -> erro.
bam = Bam(8000000, greedy=True)
refused("byte extra corrompido (serial)", "byte extra", bam, b.SerialLink(Port(bam)))
# CAN: a carga greedy NAO e sondada (nao ha quem confirme o quadro), entao a sonda nao a reprova aqui.
bam = Bam(8000000, greedy=True)
leftover = b.load(b.CanLink(Sock(bam), clock=lambda: bam.now), bytes(64), bam.xtal, clock=lambda: bam.now)
check("CAN nao sonda o byte extra", leftover == b"")

# Serial: se a imagem ja comeca a falar, o byte lido na sonda NAO se perde — load o devolve, e o monitor comeca a
# primeira linha com ele. Antes, esse 1o caractere ('c') sumia e disparava o falso aviso de "linha inesperada".
bam = Bam(8000000, greet=b"clk=vou_ligar_o_pll\n")
port = Port(bam)
try:
    leftover = b.load(b.SerialLink(port), bytes(64), bam.xtal, clock=lambda: bam.now)
    check("imagem ja falando: load devolve o byte lido", bam.running and leftover == b"c")
    # a primeira linha do monitor comeca com o prefixo (sem invocar o laco infinito de monitor)
    line = leftover
    while not line.endswith(b"\n"):
        line += port.read(1)
    check("primeira linha remonta com o prefixo", line == b"clk=vou_ligar_o_pll\n")
except b.LoadError as e:
    check("imagem ja falando apos a carga", False, str(e))
bam = Bam(20000000)
refused("adaptador lento", "Nenhum dado foi enviado", bam, b.SerialLink(Port(bam, latency=0.016)), bytes(8192))
check("adaptador lento: sem dados", bam.step == 3 and not bam.buf)


class SlowsDown(Port):
    def read(self, n):
        self.latency = 0.05 if self.count > 100 else 0
        return super().read(n)


bam = Bam(20000000)
refused("adaptador que trava no meio", "lenta demais", bam, b.SerialLink(SlowsDown(bam)), bytes(4096))

print(f"test_bam_load: {passed} PASS, {failed} FAIL")
sys.exit(1 if failed else 0)
