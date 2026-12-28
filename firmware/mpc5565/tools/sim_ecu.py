#!/usr/bin/env python3
"""Simulador de ECU para testar isotp.py, uds.py e gm_prog.py sem hardware. Fala ISO-TP + alguns servicos UDS
numa thread, ligado ao testador por um par de filas em memoria (loop_pair).

O seed/key daqui e de MENTIRA (key = seed com cada byte XOR 0x5A), so para o teste. NAO e o algoritmo da GM:
o de verdade fica fora deste repositorio. Serve so para exercitar o fluxo.
"""
import queue
import struct
import threading

from isotp import FRAME, IsoTp, IsoTpTimeout


class _LoopLink:
    """Interface igual a de can_port.CydCan / socket AF_CAN, mas sobre duas filas em memoria."""
    def __init__(self, inbox: "queue.Queue", outbox: "queue.Queue"):
        self.inbox = inbox
        self.outbox = outbox
        self.timeout = None

    def settimeout(self, t):
        self.timeout = t

    def send(self, frame: bytes) -> int:
        self.outbox.put(frame)
        return len(frame)

    def recv(self, _n: int = 16) -> bytes:
        try:
            return self.inbox.get(timeout=self.timeout if self.timeout is not None else 3600)
        except queue.Empty:
            raise TimeoutError


def loop_pair():
    """Devolve (link_do_testador, link_da_ecu): o que um envia o outro recebe."""
    a, b = queue.Queue(), queue.Queue()
    return _LoopLink(a, b), _LoopLink(b, a)


def fake_key(seed: bytes) -> bytes:
    return bytes(x ^ 0x5A for x in seed)


class EcuSim(threading.Thread):
    def __init__(self, link, *, seed=b"\x12\x34", delay_once=False, pending_once=False, no_a5=True):
        super().__init__(daemon=True)
        self.tp = IsoTp(link, tx_id=0x7E8, rx_id=0x7E0)
        self.seed = seed
        self.delay_once = delay_once      # primeira tentativa de seed responde 0x37
        self.pending_once = pending_once  # o primeiro 0x34 responde 0x78 antes do positivo
        self.no_a5 = no_a5                # nao responde ao 0xA5 (como ECUs reais fazem)
        self.unlocked = False
        self.ram = {}                     # endereco -> byte, escrito pelo TransferData
        self.entry = None
        self.session = 1
        self._stop = threading.Event()

    def stop(self):
        self._stop.set()

    def run(self):
        while not self._stop.is_set():
            try:
                req = self.tp.recv(0.2)
            except IsoTpTimeout:
                continue
            resp = self._handle(req)
            if resp is not None:
                self.tp.send(resp)

    def _handle(self, req: bytes):
        sid, data = req[0], req[1:]
        if sid == 0x27:
            level = data[0]
            if level % 2 == 1:   # pedido de seed
                if self.delay_once:
                    self.delay_once = False
                    return bytes([0x7F, 0x27, 0x37])
                if self.unlocked:
                    return bytes([0x67, level]) + bytes(len(self.seed))
                return bytes([0x67, level]) + self.seed
            # envio de key
            if bytes(data[1:]) == fake_key(self.seed):
                self.unlocked = True
                return bytes([0x67, level])
            return bytes([0x7F, 0x27, 0x35])
        if sid == 0x28:
            return bytes([0x68])
        if sid == 0x10:
            self.session = data[0]
            return bytes([0x50, data[0]])
        if sid == 0xA5:
            return None if self.no_a5 else bytes([0xE5]) + data
        if sid == 0x3E:
            return bytes([0x7E, 0x00])
        if sid == 0x22:
            return bytes([0x62]) + data + b"OK"
        if sid == 0x34:
            return bytes([0x74])
        if sid == 0x36:
            if data[0] == 0x80:
                self.entry = struct.unpack(">I", data[1:5])[0]
                return bytes([0x76, 0x80])
            if self.pending_once:
                self.pending_once = False
                self.tp.send(bytes([0x7F, 0x36, 0x78]))
            addr = struct.unpack(">I", data[1:5])[0]
            for i, b in enumerate(data[5:]):
                self.ram[addr + i] = b
            return bytes([0x76, 0x00])
        if sid == 0x37:
            return bytes([0x77])
        return bytes([0x7F, sid, 0x11])

    def ram_image(self) -> bytes:
        if not self.ram:
            return b""
        lo, hi = min(self.ram), max(self.ram)
        return bytes(self.ram.get(a, 0) for a in range(lo, hi + 1))
