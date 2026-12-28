#!/usr/bin/env python3
"""Backup da E83 pela tomada de diagnostico (OBD), SEM abrir o modulo.

Duas fases, no mesmo barramento CAN que o CYD ja transporta (ou SocketCAN):
  1. Sobe o NOSSO leitor (build_leitor_obd.sh) para a SRAM pelo carregador de fabrica GMLAN (gm_prog) e executa.
  2. Puxa a Flash pelo protocolo do leitor (le_flash), que contorna a censura por ler pelo nucleo.

Depende do firmware da GM intacto e do seed/key de diagnostico. O seed/key NAO esta aqui: passe um arquivo que
defina key(seed)->bytes (fica no diretorio privado). O endereco de carga (--load-addr) e obrigatorio e vem do
carregador da E83, ainda NAO confirmado: o 0x40014000 do projeto da E78/MPC5566 (128 KB) e justamente o FIM da
SRAM de 80 KB da E83, logo invalido aqui; gm_prog.check_load rejeita qualquer endereco fora da SRAM ou desalinhado.
NADA testado em ECU real.
"""
import argparse
import importlib.util
import sys
import time

import boot_can_update
import can_port
import gm_prog
import le_flash
from isotp import IsoTp, IsoTpError
from uds import Uds, UdsError


def open_link(port: str, bitrate: int = 500000):
    """CYD (porta /dev/...) ou SocketCAN (canN). Sem filtro: a fase 1 usa 0x7E8 e a fase 2 usa 0x6F1."""
    if port.startswith("/"):
        return can_port.CydCan(can_port.open_serial(port), bitrate)
    return can_port.open_can(port, bitrate, None)


def load_reader(link, image: bytes, key_fn, load_addr: int, settle: float = 0.3) -> None:
    """Fase 1: destrava, sobe o leitor para load_addr e passa o controle a ele."""
    gm_prog.load_and_run(Uds(IsoTp(link, tx_id=0x7E0, rx_id=0x7E8)), image, key_fn, load_addr=load_addr)
    time.sleep(settle)   # o leitor sobe, assume o CAN e passa a responder nos IDs do leitor (0x6F0/0x6F1)


def obd_backup(link, image: bytes, key_fn, out_dir: str, load_addr: int,
               log=print, progress=lambda done, total: None) -> int:
    """Fluxo completo: sobe o leitor e grava o backup em out_dir. Devolve o mesmo codigo de le_flash.backup."""
    log("subindo o leitor pela OBD: %d bytes em 0x%08X" % (len(image), load_addr))
    load_reader(link, image, key_fn, load_addr)
    log("leitor rodando; lendo a Flash pelo protocolo do leitor")
    return le_flash.backup(le_flash.CanLink(link), out_dir, log=log, progress=progress)


def _load_key(path: str):
    spec = importlib.util.spec_from_file_location("seedkey_externo", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    if not hasattr(mod, "key"):
        raise SystemExit("%s precisa definir key(seed: bytes) -> bytes" % path)
    return mod.key


def main() -> int:
    ap = argparse.ArgumentParser(description="Backup da E83 pela OBD (sobe o leitor pelo carregador de fabrica).")
    ap.add_argument("port", help="porta do CYD (/dev/ttyUSB0) ou interface SocketCAN (can0)")
    ap.add_argument("imagem", help="e83_leitor_obd.bin do build_leitor_obd.sh")
    ap.add_argument("saida", help="pasta nova para o backup")
    ap.add_argument("--load-addr", required=True, help="endereco de carga do leitor na SRAM (hex), do carregador da E83")
    ap.add_argument("--key-file", required=True, help="arquivo .py com key(seed)->bytes (diretorio privado)")
    ap.add_argument("--bitrate", type=int, default=500000)
    args = ap.parse_args()

    with open(args.imagem, "rb") as f:
        image = f.read()
    key_fn = _load_key(args.key_file)
    load_addr = int(args.load_addr, 0)

    def progress(done, total):
        print("\r  %d/%d KB" % (done // 1024, total // 1024), end="", file=sys.stderr, flush=True)

    try:
        link = open_link(args.port, args.bitrate)
    except OSError as e:
        print("nao deu para abrir %s: %s" % (args.port, e), file=sys.stderr)
        return 1
    try:
        rc = obd_backup(link, image, key_fn, args.saida, load_addr, progress=progress)
    except (le_flash.ReadError, le_flash.Blocked, boot_can_update.UpdateError,
            gm_prog.GmProgError, UdsError, IsoTpError, OSError) as e:
        print("\nfalhou:", e, file=sys.stderr)
        return 1
    finally:
        close = getattr(link, "close", None)
        if close:
            close()
    print()
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
