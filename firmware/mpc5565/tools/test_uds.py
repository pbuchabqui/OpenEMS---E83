#!/usr/bin/env python3
"""Testa o uds.py contra o simulador de ECU (sim_ecu.py). Seed/key de teste (XOR 0x5A), nao o da GM."""
import sys

import gm_prog
from isotp import IsoTp, IsoTpTimeout
from uds import Uds, NegativeResponse, UdsError
from sim_ecu import EcuSim, fake_key, loop_pair


class _FakeTp:
    """tp de mentira: devolve as respostas da fila e depois da timeout. Para testar a logica da Uds sozinha."""
    def __init__(self, replies):
        self.replies = list(replies)
        self.sent = []

    def send(self, data):
        self.sent.append(data)

    def recv(self, timeout):
        if self.replies:
            return self.replies.pop(0)
        raise IsoTpTimeout

PASS = FAIL = 0


def check(cond, nome):
    global PASS, FAIL
    if cond:
        PASS += 1
    else:
        FAIL += 1
        print("  FALHA:", nome)


def novo(**kw):
    la, lb = loop_pair()
    ecu = EcuSim(lb, **kw)
    ecu.start()
    return Uds(IsoTp(la, tx_id=0x7E0, rx_id=0x7E8)), ecu


def main():
    uds, ecu = novo()
    check(uds.security_access(fake_key) is True, "security access destrava")
    check(ecu.unlocked, "ecu ficou destravada")
    check(uds.security_access(fake_key) is False, "ja destravada devolve False")
    ecu.stop()

    uds, ecu = novo()
    try:
        uds.security_access(lambda s: b"\x00" * len(s))
        check(False, "key errada deveria falhar")
    except NegativeResponse as e:
        check(e.nrc == 0x35, "key errada da 0x35")
    ecu.stop()

    uds, ecu = novo(delay_once=True)
    check(uds.security_access(fake_key) is True, "retry apos 0x37 (tempo de espera)")
    ecu.stop()

    uds, ecu = novo()
    check(uds.read_data_by_id(0xF190)[2:] == b"OK", "read data by id")
    check(uds.tester_present()[0] == 0x00, "tester present")
    check(uds.diagnostic_session(0x02)[0] == 0x02, "sessao de diagnostico")
    ecu.stop()

    # teto de respostas fora de contexto: nao pode girar sem fim se o barramento so traz quadro de outro modulo
    junk = Uds(_FakeTp([bytes([0x62, 0, 0])] * 100))   # 0x62 nao e resposta de 0x27
    try:
        junk.request(0x27, b"\x01")
        check(False, "respostas fora de contexto deveriam estourar o teto")
    except UdsError:
        check(True, "teto de respostas fora de contexto")

    # execute tolera o carregador saltar sem responder, mas ainda falha num 7F explicito
    gm_prog.execute(Uds(_FakeTp([])), 0x40008000)
    check(True, "execute tolera ausencia de resposta")
    try:
        gm_prog.execute(Uds(_FakeTp([bytes([0x7F, 0x36, 0x31])])), 0x40008000)
        check(False, "execute deveria falhar num 7F")
    except NegativeResponse:
        check(True, "execute falha num 7F explicito")

    # 0x78 (pendente) no meio: a request deve esperar o positivo
    uds, ecu = novo(pending_once=True)
    gm_prog.unlock(uds, fake_key)
    gm_prog.upload_kernel(uds, b"\x01\x02\x03\x04", 0x40008000)
    check(ecu.ram_image() == b"\x01\x02\x03\x04", "resposta pendente (0x78) tratada")
    ecu.stop()

    # servico nao suportado
    uds, ecu = novo()
    try:
        uds.request(0x99)
        check(False, "servico desconhecido deveria falhar")
    except NegativeResponse as e:
        check(e.nrc == 0x11, "servico desconhecido da 0x11")
    ecu.stop()

    print("test_uds: %d PASS, %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
