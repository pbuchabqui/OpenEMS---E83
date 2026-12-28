#!/usr/bin/env python3
"""Testa o gm_prog.py contra o simulador: fluxo completo de subir e executar um kernel pela OBD.
Seed/key de teste (nao o da GM). Nao prova nada em ECU real; so a logica do protocolo."""
import sys

import gm_prog
from isotp import IsoTp
from gm_prog import GmProgError, KERNEL_LOAD_ADDR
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


def novo(**kw):
    la, lb = loop_pair()
    ecu = EcuSim(lb, **kw)
    ecu.start()
    return Uds(IsoTp(la, tx_id=0x7E0, rx_id=0x7E8)), ecu


def main():
    # imagem que cruza varios blocos de TransferData (chunk = 2042)
    img = bytes((i * 131 + 7) & 0xFF for i in range(5000))

    uds, ecu = novo()
    gm_prog.load_and_run(uds, img, fake_key)
    check(ecu.unlocked, "fluxo completo destravou")
    check(ecu.ram_image() == img, "kernel chegou inteiro na RAM, varios blocos")
    check(ecu.entry == KERNEL_LOAD_ADDR, "executou no endereco de carga")
    ecu.stop()

    # A5 sem resposta (ECU real) nao pode travar o fluxo
    uds, ecu = novo(no_a5=True)
    gm_prog.load_and_run(uds, b"\x11\x22\x33", fake_key)
    check(ecu.ram_image() == b"\x11\x22\x33", "A5 sem resposta foi tolerado")
    ecu.stop()

    # endereco de carga alternativo
    uds, ecu = novo()
    gm_prog.load_and_run(uds, img[:100], fake_key, load_addr=0x40010000)
    check(min(ecu.ram) == 0x40010000, "respeitou o endereco de carga pedido")
    ecu.stop()

    # imagem grande demais e recusada antes de enviar nada
    uds, ecu = novo()
    try:
        gm_prog.upload_kernel(uds, b"\x00" * (48 * 1024 + 1))
        check(False, "imagem acima do teto de RAM deveria falhar")
    except GmProgError:
        check(True, "imagem acima do teto de RAM recusada")
    try:
        gm_prog.upload_kernel(uds, b"")
        check(False, "imagem vazia deveria falhar")
    except GmProgError:
        check(True, "imagem vazia recusada")
    ecu.stop()

    print("test_gm_prog: %d PASS, %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
