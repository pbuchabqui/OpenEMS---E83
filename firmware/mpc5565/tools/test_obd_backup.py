#!/usr/bin/env python3
"""Testa o obd_backup.py de ponta a ponta contra o simulador: fase 1 (subir o leitor pelo carregador GMLAN) e
fase 2 (puxar a Flash pelo protocolo do leitor), no mesmo link. Seed/key de teste, nao o da GM. Sem hardware."""
import os
import shutil
import sys
import tempfile

import boot_can_update
import gm_prog
import le_flash
import obd_backup
from isotp import IsoTpError
from uds import UdsError
from sim_ecu import EcuSim, fake_key, loop_pair

PASS = FAIL = 0
LOAD_ADDR = 0x40008000   # placeholder: na E83 vem do carregador de fabrica (ver docs)


def check(cond, nome):
    global PASS, FAIL
    if cond:
        PASS += 1
    else:
        FAIL += 1
        print("  FALHA:", nome)


def flash_pattern(size):
    b = bytearray((i * 37 + 11) & 0xFF for i in range(size))
    b[1] = 0x5A   # identificador de boot em 0x0001, para assess() aceitar
    return bytes(b)


def novo(regions, **kw):
    la, lb = loop_pair()
    ecu = EcuSim(lb, regions=regions, **kw)
    ecu.start()
    return la, ecu


def main():
    # Backup completo, com a Flash reduzida para o teste ser rapido. assess() indexa BOOT_BLOCKS, entao reduzo tambem.
    le_flash.REGIONS = (("shadow", 0x00FFFC00, 0x400), ("flash", 0x00000000, 0x4000))
    le_flash.BOOT_BLOCKS = (0x0,)
    flash = flash_pattern(0x4000)
    shadow = bytes((i * 7) & 0xFF for i in range(0x400))
    regions = [(0x00000000, flash), (0x00FFFC00, shadow)]

    tmp = tempfile.mkdtemp()
    try:
        out = os.path.join(tmp, "bkp")
        link, ecu = novo(regions)
        rc = obd_backup.obd_backup(link, b"\xDE\xAD" * 500, fake_key, out, LOAD_ADDR, log=lambda *a: None)
        check(ecu.unlocked, "fase 1 destravou a ECU")
        check(min(ecu.ram) == LOAD_ADDR, "leitor subiu no endereco de carga")
        check(ecu.entry == LOAD_ADDR, "executou o leitor")
        check(rc == 0, "backup completo (duas leituras iguais)")
        with open(os.path.join(out, "flash.bin"), "rb") as f:
            check(f.read() == flash, "flash.bin bate com a Flash de mentira")
        with open(os.path.join(out, "shadow.bin"), "rb") as f:
            check(f.read() == shadow, "shadow.bin bate")
        ecu.stop()

        # ECU com a censura ligada (state=1): o backup para e avisa, sem apagar nada
        link, ecu = novo(regions, leitor_state=1)
        try:
            obd_backup.obd_backup(link, b"\x00" * 100, fake_key, os.path.join(tmp, "bkp2"), LOAD_ADDR, log=lambda *a: None)
            check(False, "deveria recusar a Flash censurada")
        except le_flash.Blocked:
            check(True, "Flash censurada (state=1) tratada como bloqueada")
        ecu.stop()

        # key errada: a fase 1 falha antes de qualquer leitura, com um erro que o main() trata (nada de traceback)
        caught = (le_flash.ReadError, le_flash.Blocked, boot_can_update.UpdateError,
                  gm_prog.GmProgError, UdsError, IsoTpError, OSError)
        link, ecu = novo(regions)
        try:
            obd_backup.load_reader(link, b"\x01" * 104, lambda s: b"\x00" * len(s), LOAD_ADDR, settle=0)
            check(False, "key errada deveria falhar")
        except caught:
            check(not ecu.started, "key errada barrou antes de subir o leitor (erro tratado pelo main)")
        ecu.stop()

        # endereco de carga invalido: barrado antes de destravar/calar o barramento
        link, ecu = novo(regions)
        try:
            obd_backup.load_reader(link, b"\x01" * 104, fake_key, 0x40014000, settle=0)
            check(False, "endereco invalido deveria falhar")
        except gm_prog.GmProgError:
            check(not ecu.unlocked and ecu.session == 1 and not ecu.ram,
                  "endereco invalido barrado antes de tocar na ECU")
        ecu.stop()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    print("test_obd_backup: %d PASS, %d FAIL" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
