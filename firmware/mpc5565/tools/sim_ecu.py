#!/usr/bin/env python3
"""Simulador de ECU para testar isotp.py, uds.py e gm_prog.py sem hardware. Fala ISO-TP + alguns servicos UDS
numa thread, ligado ao testador por um par de filas em memoria (loop_pair).

O seed/key daqui e de MENTIRA (key = seed com cada byte XOR 0x5A), so para o teste. NAO e o algoritmo da GM:
o de verdade fica fora deste repositorio. Serve so para exercitar o fluxo.
"""
import queue
import struct
import threading
import time
import zlib

from isotp import FRAME, IsoTp, IsoTpTimeout

CMD_ID = 0x6F0   # protocolo do leitor (boot_can_update), fase 2
RSP_ID = 0x6F1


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
    def __init__(self, link, *, seed=b"\x12\x34", delay_once=False, pending_once=False, no_a5=True,
                 regions=None, midr=0x55650000, rsr=0, ccr=0, leitor_state=0, max_key_tries=0,
                 key_seed_reversed=False):
        super().__init__(daemon=True)
        self.link = link
        self.tp = IsoTp(link, tx_id=0x7E8, rx_id=0x7E0)
        self.seed = seed
        self.delay_once = delay_once      # primeira tentativa de seed responde 0x37
        self.pending_once = pending_once  # o primeiro 0x34 responde 0x78 antes do positivo
        self.no_a5 = no_a5                # nao responde ao 0xA5 (como ECUs reais fazem)
        self.max_key_tries = max_key_tries  # 0 = sem limite; >0 responde 0x36 depois de tantas keys erradas
        # ECU que calcula a key a partir do seed com os bytes trocados (forca a ferramenta a inverter a ordem)
        self.key_seed_reversed = key_seed_reversed
        self.key_tries = 0
        self.seed_issued = False          # a key so vale depois de um seed novo (senao 0x24, fora de sequencia)
        self.unlocked = False
        self.ram = {}                     # endereco -> byte, escrito pelo TransferData
        self.block_addrs = []             # base de cada bloco de TransferData (para conferir alinhamento)
        self.entry = None
        self.started = False              # recebeu o execute (0x36 80)
        self.session = 1
        # fase 2 (protocolo do leitor): so se regions for dado. Lista de (base, bytes) = a Flash de mentira.
        self.regions = regions
        self.midr, self.rsr, self.ccr, self.leitor_state = midr, rsr, ccr, leitor_state
        self._rxbuf = b""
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
            if self.started and self.regions is not None:
                self._serve_leitor()      # o leitor assumiu o CAN: fase 2
                return

    def _handle(self, req: bytes):
        sid, data = req[0], req[1:]
        if sid == 0x27:
            level = data[0]
            if level % 2 == 1:   # pedido de seed
                if self.delay_once:
                    self.delay_once = False
                    return bytes([0x7F, 0x27, 0x37])
                if self.max_key_tries and self.key_tries >= self.max_key_tries:
                    return bytes([0x7F, 0x27, 0x36])   # tentativas excedidas: bloqueado ate o tempo passar
                self.seed_issued = True
                if self.unlocked:
                    return bytes([0x67, level]) + bytes(len(self.seed))
                return bytes([0x67, level]) + self.seed
            # envio de key: so vale logo depois de um seed (a sessao de seguranca e consumida a cada tentativa)
            if not self.seed_issued:
                return bytes([0x7F, 0x27, 0x24])        # fora de sequencia
            self.seed_issued = False
            esperado = fake_key(bytes(reversed(self.seed)) if self.key_seed_reversed else self.seed)
            if bytes(data[1:]) == esperado:
                self.unlocked = True
                return bytes([0x67, level])
            self.key_tries += 1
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
                self.started = True
                return bytes([0x76, 0x80])
            if self.pending_once:
                self.pending_once = False
                self.tp.send(bytes([0x7F, 0x36, 0x78]))
            addr = struct.unpack(">I", data[1:5])[0]
            self.block_addrs.append(addr)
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

    # --- fase 2: protocolo do leitor (leitor.h), enquadramento do boot_can_update invertido ---

    def _dev_send(self, data: bytes) -> None:
        for i in range(0, len(data), 8):
            part = data[i:i + 8]
            self.link.send(FRAME.pack(RSP_ID, len(part), part))

    def _dev_recv(self, n: int, deadline: float) -> bytes:
        while len(self._rxbuf) < n:
            if time.monotonic() > deadline:
                raise TimeoutError
            self.link.settimeout(max(0.0, deadline - time.monotonic()))
            try:
                raw = self.link.recv(16)
            except (TimeoutError, OSError):
                raise TimeoutError
            can_id, dlc, body = FRAME.unpack(raw[:FRAME.size])
            if can_id == CMD_ID and dlc:
                self._rxbuf += body[:dlc]
        out, self._rxbuf = self._rxbuf[:n], self._rxbuf[n:]
        return out

    def _region_bytes(self, addr: int, ln: int):
        for base, data in self.regions:
            if base <= addr and addr + ln <= base + len(data):
                return data[addr - base:addr - base + ln]
        return None

    def _serve_leitor(self) -> None:
        while not self._stop.is_set():
            try:
                c = self._dev_recv(1, time.monotonic() + 0.2)
            except TimeoutError:
                continue
            if c == b"S":
                self._dev_send(b"K")
            elif c == b"I":
                body = struct.pack("<IIII", self.midr, self.rsr, self.ccr, self.leitor_state)
                self._dev_send(b"K" + body + struct.pack("<I", zlib.crc32(body)))
            elif c == b"R":
                head = self._dev_recv(12, time.monotonic() + 1.0)
                addr, ln = struct.unpack("<II", head[:8])
                crc = struct.unpack("<I", head[8:12])[0]
                data = self._region_bytes(addr, ln)
                if crc != zlib.crc32(head[:8]) or data is None or ln % 8 or ln > 1024:
                    self._dev_send(b"F")
                    continue
                payload = head[:8] + data + bytes((ln // 8 + 7) // 8)   # mapa de ECC: tudo bom
                self._dev_send(b"K" + payload + struct.pack("<I", zlib.crc32(payload)))
            else:
                self._dev_send(b"F")
