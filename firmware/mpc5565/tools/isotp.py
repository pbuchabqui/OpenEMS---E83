#!/usr/bin/env python3
"""ISO-TP (ISO 15765-2) sobre o transporte de quadros que o CYD ja da (can_port.py) ou um socket SocketCAN.

Enderecamento normal, quadros classicos de 8 bytes. O "link" precisa so de send(quadro), recv(n) e
settimeout(s), iguais aos de can_port.CydCan e de um socket AF_CAN. Cada quadro e o struct de 16 bytes
"=IB3x8s" (id, dlc, 8 dados), o mesmo de can_port.FRAME.

Implementacao propria, escrita a partir da norma; nao copia codigo de terceiros. Sem seed/key nem nada de GM
aqui: isto e so transporte.
"""
import socket
import struct
import time

FRAME = struct.Struct("=IB3x8s")   # igual a can_port.FRAME


class IsoTpError(Exception):
    pass


class IsoTpTimeout(IsoTpError, TimeoutError):
    pass


def _stmin_s(v: int) -> float:
    """STmin do quadro de controle de fluxo em segundos (norma: 0..0x7F ms; 0xF1..0xF9 = 100..900 us)."""
    if v <= 0x7F:
        return v / 1000.0
    if 0xF1 <= v <= 0xF9:
        return (v - 0xF0) / 10000.0
    return 0.127   # reservado: a norma manda tratar como 127 ms


class IsoTp:
    def __init__(self, link, tx_id: int = 0x7E0, rx_id: int = 0x7E8, pad: int = 0x00,
                 bs: int = 0, stmin: int = 0, timeout: float = 1.0):
        """tx_id/rx_id: IDs CAN de envio/recepcao (padrao GMLAN diagnostico). pad: byte de preenchimento ate 8.
        bs/stmin: block size e STmin que ANUNCIAMOS ao receber (0/0 = manda tudo sem pausa). timeout: por quadro."""
        self.link = link
        self.tx_id = tx_id
        self.rx_id = rx_id
        self.pad = pad & 0xFF
        self.bs_rx = bs
        self.stmin_rx = stmin
        self.timeout = timeout

    # --- envio ---

    def _tx(self, payload: bytes) -> None:
        body = payload[:8]
        body = body + bytes([self.pad]) * (8 - len(body))
        self.link.send(FRAME.pack(self.tx_id, 8, body))

    def send(self, data: bytes, timeout: float = None) -> None:
        """Envia uma mensagem inteira, quebrando em varios quadros se passar de 7 bytes."""
        n = len(data)
        if n == 0:
            raise IsoTpError("mensagem vazia")
        if n > 0xFFF:
            raise IsoTpError("mensagem longa demais para ISO-TP classico (%d bytes)" % n)
        if n <= 7:
            self._tx(bytes([n]) + data)
            return
        deadline = time.monotonic() + (self.timeout if timeout is None else timeout)
        self._tx(bytes([0x10 | (n >> 8), n & 0xFF]) + data[:6])
        sent = 6
        seq = 1
        while sent < n:
            fs, bs, stmin = self._await_fc(deadline)
            if fs == 1:      # wait: a ECU pediu para esperar
                continue
            if fs != 0:      # 2 = overflow, resto = invalido
                raise IsoTpError("controle de fluxo recusou (status %d)" % fs)
            count = 0
            pause = _stmin_s(stmin)
            while sent < n and (bs == 0 or count < bs):
                self._tx(bytes([0x20 | (seq & 0x0F)]) + data[sent:sent + 7])
                sent += 7
                seq += 1
                count += 1
                if pause:
                    time.sleep(pause)

    def _await_fc(self, deadline: float):
        while True:
            b = self._rx_frame(deadline)
            if (b[0] & 0xF0) == 0x30:
                return b[0] & 0x0F, b[1], b[2]
            # quadro fora de contexto (resto de outra mensagem): ignora e segue

    # --- recepcao ---

    def _rx_frame(self, deadline: float) -> bytes:
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise IsoTpTimeout("sem resposta ISO-TP")
            self.link.settimeout(remaining)
            try:
                raw = self.link.recv(16)
            except (TimeoutError, socket.timeout):
                raise IsoTpTimeout("sem resposta ISO-TP")
            if len(raw) < FRAME.size:
                continue
            can_id, dlc, body = FRAME.unpack(raw[:FRAME.size])
            if can_id != self.rx_id:
                continue
            return body

    def recv(self, timeout: float = None) -> bytes:
        """Recebe uma mensagem inteira, remontando os quadros e mandando o controle de fluxo quando preciso."""
        deadline = time.monotonic() + (self.timeout if timeout is None else timeout)
        b = self._rx_frame(deadline)
        kind = b[0] & 0xF0
        if kind == 0x00:                      # quadro unico
            length = b[0] & 0x0F
            if length == 0 or length > 7:
                raise IsoTpError("quadro unico com tamanho invalido (%d)" % length)
            return b[1:1 + length]
        if kind != 0x10:                      # nem SF nem FF: nao e inicio de mensagem
            raise IsoTpError("esperava inicio de mensagem, veio PCI 0x%02X" % b[0])
        length = ((b[0] & 0x0F) << 8) | b[1]
        data = bytearray(b[2:8])
        self._tx(bytes([0x30, self.bs_rx, self.stmin_rx]))   # controle de fluxo: pode mandar
        seq = 1
        count = 0
        while len(data) < length:
            cf = self._rx_frame(deadline)
            if (cf[0] & 0xF0) != 0x20:
                raise IsoTpError("esperava quadro consecutivo, veio PCI 0x%02X" % cf[0])
            if (cf[0] & 0x0F) != (seq & 0x0F):
                raise IsoTpError("quadro consecutivo fora de ordem")
            data += cf[1:8]
            seq += 1
            count += 1
            if self.bs_rx and count == self.bs_rx and len(data) < length:
                self._tx(bytes([0x30, self.bs_rx, self.stmin_rx]))
                count = 0
        return bytes(data[:length])
