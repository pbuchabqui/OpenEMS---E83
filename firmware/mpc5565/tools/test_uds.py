#!/usr/bin/env python3
"""Testa o uds.py contra o simulador de ECU (sim_ecu.py). Seed/key de teste (XOR 0x5A), nao o da GM."""
import sys

from isotp import IsoTp
from uds import Uds, NegativeResponse
from sim_ecu import EcuSim, fake_key, loop_pair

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

    # 0x78 (pendente) no meio: a request deve esperar o positivo
    uds, ecu = novo(pending_once=True)
    import gm_prog
    gm_prog.unlock(uds, fake_key)
    gm_prog.upload_kernel(uds, b"\x01\x02\x03\x04")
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
