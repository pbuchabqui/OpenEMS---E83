#!/usr/bin/env python3
"""Primeiro contato com a E83 pela tomada de diagnostico: SO LEITURA. Serve para descobrir, antes de qualquer
gravacao, se a E83 abre o carregador de fabrica e qual seed/key ela usa.

O que ele faz, e so isso:
  - escuta o barramento (passivo) e lista os IDs que aparecem, para ver se os nossos nao colidem com outro modulo;
  - pede o seed (UDS 0x27 01) e mostra o valor. Pedir seed NAO altera nada na ECU.
  - opcional (--key-file): calcula a key candidata nas duas ordens de bytes e MOSTRA, sem enviar.
  - opcional (--try-key): envia a key so para ver se destrava (0x67 02). Isso tambem nao grava nada.

O que ele NAO faz: nao cala o barramento (0x28), nao entra em sessao de programacao (0x10), nao sobe nada para a
RAM (0x34/0x36), nao apaga nem grava. Para o backup completo, depois de confirmar tudo aqui, use obd_backup.py.

Faca isto com a E83 na BANCADA (fora do carro) ou com o motor desligado. Um no CAN normal (o CYD) devolve ACK aos
quadros do barramento; isso e comportamento normal de CAN, mas e mais um motivo para nao fazer com o carro em uso.
NADA testado em ECU real.
"""
import argparse
import collections
import struct
import sys
import time

import can_port
from isotp import FRAME, IsoTp, IsoTpTimeout
from uds import Uds, NegativeResponse


def open_link(port: str, bitrate: int = 500000):
    if port.startswith("/"):
        return can_port.CydCan(can_port.open_serial(port), bitrate)
    return can_port.open_can(port, bitrate, None)


def sniff(link, seconds: float) -> "collections.Counter":
    """Escuta o barramento por 'seconds' e conta os quadros por ID. Nao transmite nada."""
    seen = collections.Counter()
    end = time.monotonic() + seconds
    while (left := end - time.monotonic()) > 0:
        link.settimeout(left)
        try:
            raw = link.recv(16)
        except (TimeoutError, OSError):
            break
        if len(raw) >= FRAME.size:
            can_id = FRAME.unpack(raw[:FRAME.size])[0]
            seen[can_id] += 1
    return seen


def request_seed(uds: Uds, level: int = 1):
    """(seed_bytes, None) se a ECU devolveu o seed; (None, motivo) se recusou ou nao respondeu."""
    try:
        resp = uds.request(0x27, bytes([level]))
    except NegativeResponse as e:
        return None, "a ECU recusou o pedido de seed: %s" % e
    except IsoTpTimeout:
        return None, "nenhuma resposta ao pedido de seed: a E83 pode nao expor o diagnostico nesses IDs"
    return bytes(resp[1:]), None


def candidate_keys(seed: bytes, key_fn):
    """Keys candidatas sem enviar nada: o seed como veio e com os bytes trocados (a ordem varia por ferramenta)."""
    out = [("seed como veio", key_fn(seed))]
    if len(seed) == 2:
        out.append(("seed com bytes trocados", key_fn(bytes(reversed(seed)))))
    return out


def _hex(b: bytes) -> str:
    return b.hex().upper() if b else "(vazio)"


def main() -> int:
    ap = argparse.ArgumentParser(description="Sondagem SO LEITURA da E83 pela OBD (seed e escuta do barramento).")
    ap.add_argument("port", help="porta do CYD (/dev/ttyUSB0) ou interface SocketCAN (can0)")
    ap.add_argument("--bitrate", type=int, default=500000)
    ap.add_argument("--tx-id", default="0x7E0", help="ID de envio do diagnostico (padrao 0x7E0)")
    ap.add_argument("--rx-id", default="0x7E8", help="ID de resposta (padrao 0x7E8)")
    ap.add_argument("--level", type=lambda s: int(s, 0), default=1, help="nivel do SecurityAccess (padrao 1)")
    ap.add_argument("--sniff", type=float, default=3.0, help="segundos de escuta passiva antes (0 pula)")
    ap.add_argument("--key-file", help="arquivo .py com key(seed)->bytes (diretorio privado); so mostra a key")
    ap.add_argument("--try-key", action="store_true", help="envia a key para ver se destrava (nao grava nada)")
    args = ap.parse_args()

    tx_id, rx_id = int(args.tx_id, 0), int(args.rx_id, 0)
    link = open_link(args.port, args.bitrate)
    try:
        if args.sniff > 0:
            print("escutando o barramento por %.0f s (passivo)..." % args.sniff)
            seen = sniff(link, args.sniff)
            if not seen:
                print("  nenhum quadro: barramento parado, taxa errada, ou nada ligado")
            for can_id, n in sorted(seen.items()):
                aviso = "  <-- colide com o nosso!" if can_id in (tx_id, rx_id, 0x6F0, 0x6F1) else ""
                print("  ID 0x%03X: %d quadros%s" % (can_id, n, aviso))

        uds = Uds(IsoTp(link, tx_id=tx_id, rx_id=rx_id))
        print("pedindo o seed (0x27 %02X) em 0x%03X..." % (args.level, tx_id))
        seed, motivo = request_seed(uds, args.level)
        if seed is None:
            print("  " + motivo)
            return 1
        if not any(seed):
            print("  seed todo zero: o diagnostico ja esta destravado")
            return 0
        print("  seed: %s (%d bytes)" % (_hex(seed), len(seed)))

        if args.key_file:
            import importlib.util
            spec = importlib.util.spec_from_file_location("seedkey_externo", args.key_file)
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            cands = candidate_keys(seed, mod.key)
            for rotulo, key in cands:
                print("  key candidata (%s): %s" % (rotulo, _hex(key)))
            if args.try_key:
                for rotulo, key in cands:
                    try:
                        uds.request(0x27, bytes([args.level + 1]) + bytes(key))
                        print("  DESTRAVOU com a key %s. Guarde isto (diretorio privado)." % rotulo)
                        return 0
                    except NegativeResponse as e:
                        print("  key %s recusada: %s" % (rotulo, e))
                print("  nenhuma candidata destravou; pode ser outro algoritmo (varrer a tabela, ver pesquisa privada)")
                return 1
    finally:
        close = getattr(link, "close", None)
        if close:
            close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
