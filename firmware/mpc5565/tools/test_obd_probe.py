#!/usr/bin/env python3
"""Testa o obd_probe.py (sondagem so leitura) contra o simulador e com um link de mentira. Seed/key de teste."""
import sys

import obd_probe
from isotp import FRAME, IsoTp
from uds import Uds
from sim_ecu import EcuSim, fake_key, loop_pair

PASS = FAIL = 0


def check(cond, nome):
    global PASS, FAIL
    if cond:
        PASS += 1
    else:
        FAIL += 1
        print("  FALHA:", nome)


class _FrameFeed:
    """Link de mentira para o sniff: entrega uma fila de quadros e depois da timeout."""
    def __init__(self, ids):
        self.frames = [FRAME.pack(i, 1, b"\x00") for i in ids]

    def settimeout(self, t):
        pass

    def recv(self, n):
        if self.frames:
            return self.frames.pop(0)
        raise TimeoutError


def main():
    # request_seed devolve o seed da ECU
    la, lb = loop_pair()
    ecu = EcuSim(lb, seed=b"\x12\x34")
    ecu.start()
    uds = Uds(IsoTp(la, tx_id=0x7E0, rx_id=0x7E8))
    seed, motivo = obd_probe.request_seed(uds)
    check(motivo is None and seed == b"\x12\x34", "request_seed pega o seed")
    ecu.stop()

    # sem ninguem respondendo: motivo de timeout, sem explodir
    la2, _lb2 = loop_pair()
    uds2 = Uds(IsoTp(la2, tx_id=0x7E0, rx_id=0x7E8, timeout=0.2))
    seed2, motivo2 = obd_probe.request_seed(uds2)
    check(seed2 is None and motivo2 is not None, "sem resposta vira motivo, nao excecao")

    # candidate_keys: as duas ordens de bytes para seed de 2 bytes
    cands = obd_probe.candidate_keys(b"\x12\x34", fake_key)
    check(len(cands) == 2, "duas candidatas para seed de 2 bytes")
    check(dict(cands)["seed como veio"] == fake_key(b"\x12\x34"), "candidata direta bate com key_fn")
    check(dict(cands)["seed com bytes trocados"] == fake_key(b"\x34\x12"), "candidata trocada bate")
    check(len(obd_probe.candidate_keys(b"\x01\x02\x03\x04\x05", fake_key)) == 1, "seed de 5 bytes: so uma candidata")

    # sniff conta por ID e nao transmite
    seen = obd_probe.sniff(_FrameFeed([0x7E8, 0x7E8, 0x120, 0x6F1]), 1.0)
    check(seen[0x7E8] == 2 and seen[0x120] == 1 and seen[0x6F1] == 1, "sniff conta os quadros por ID")

    # try_unlock: a key certa destrava; cada tentativa consome um seed novo (a ECU exige)
    la, lb = loop_pair()
    ecu = EcuSim(lb, seed=b"\x12\x34")
    ecu.start()
    uds = Uds(IsoTp(la, tx_id=0x7E0, rx_id=0x7E8))
    rotulo = obd_probe.try_unlock(uds, fake_key, 1, b"\x12\x34")
    check(rotulo == "seed como veio" and ecu.unlocked, "try_unlock destrava com a ordem direta")
    ecu.stop()

    # try_unlock: ECU que calcula a key com os bytes trocados -> so a 2a candidata bate (com seed novo a cada vez)
    la, lb = loop_pair()
    ecu = EcuSim(lb, seed=b"\x12\x34", key_seed_reversed=True)
    ecu.start()
    uds = Uds(IsoTp(la, tx_id=0x7E0, rx_id=0x7E8))
    rotulo = obd_probe.try_unlock(uds, fake_key, 1, b"\x12\x34")
    check(rotulo == "seed com bytes trocados" and ecu.unlocked, "try_unlock cai para a 2a ordem de bytes")
    ecu.stop()

    # try_unlock: ECU que bloqueia por tentativas (0x36) encerra sem destravar
    la, lb = loop_pair()
    ecu = EcuSim(lb, seed=b"\x12\x34", max_key_tries=1)
    ecu.start()
    uds = Uds(IsoTp(la, tx_id=0x7E0, rx_id=0x7E8))
    rotulo = obd_probe.try_unlock(uds, lambda s: b"\x00" * len(s), 1, b"\x12\x34")
    check(rotulo is None and not ecu.unlocked, "try_unlock para no 0x36 (tentativas excedidas)")
    ecu.stop()

    print("test_obd_probe: %d PASS, %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
