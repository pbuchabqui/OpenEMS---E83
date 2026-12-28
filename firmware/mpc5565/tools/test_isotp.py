#!/usr/bin/env python3
"""Testa o isotp.py: quadro unico, varios quadros com controle de fluxo, block size, STmin e timeout.
Sem hardware: dois IsoTp ligados por um par de filas em memoria (sim_ecu.loop_pair)."""
import sys
import threading

from isotp import IsoTp, IsoTpError, IsoTpTimeout
from sim_ecu import loop_pair

PASS = FAIL = 0


def check(cond, nome):
    global PASS, FAIL
    if cond:
        PASS += 1
    else:
        FAIL += 1
        print("  FALHA:", nome)


def roundtrip(payload, **kw):
    """Manda payload de A para B e devolve o que B recebeu."""
    la, lb = loop_pair()
    a = IsoTp(la, tx_id=0x7E0, rx_id=0x7E8, **kw)
    b = IsoTp(lb, tx_id=0x7E8, rx_id=0x7E0, **kw)
    got = []
    err = []

    def rx():
        try:
            got.append(b.recv(5.0))
        except Exception as e:  # noqa: BLE001
            err.append(e)

    t = threading.Thread(target=rx)
    t.start()
    a.send(payload, timeout=5.0)
    t.join(6.0)
    if err:
        raise err[0]
    return got[0] if got else None


def main():
    check(roundtrip(b"\x01") == b"\x01", "quadro unico de 1 byte")
    check(roundtrip(bytes(range(7))) == bytes(range(7)), "quadro unico de 7 bytes")
    check(roundtrip(bytes(range(8))) == bytes(range(8)), "oito bytes: FF + um CF")
    big = bytes((i * 7 + 3) & 0xFF for i in range(100))
    check(roundtrip(big) == big, "100 bytes com controle de fluxo")
    maxmsg = bytes((i * 5) & 0xFF for i in range(0xFFF))
    check(roundtrip(maxmsg) == maxmsg, "mensagem maxima (0xFFF)")
    # receptor anuncia block size 4 e STmin 1 ms: o emissor tem de respeitar e pedir novo FC
    check(roundtrip(big, bs=4, stmin=1) == big, "block size 4 + STmin 1 ms")
    # preenchimento diferente nao atrapalha a remontagem
    check(roundtrip(big, pad=0xAA) == big, "preenchimento 0xAA")

    # mensagem vazia e recusada
    try:
        IsoTp(loop_pair()[0]).send(b"")
        check(False, "mensagem vazia deveria falhar")
    except IsoTpError:
        check(True, "mensagem vazia recusada")

    # sem ninguem respondendo: timeout
    try:
        IsoTp(loop_pair()[0]).recv(0.2)
        check(False, "recv sem dados deveria dar timeout")
    except IsoTpTimeout:
        check(True, "timeout no recv")

    print("test_isotp: %d PASS, %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
