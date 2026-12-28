#!/usr/bin/env python3
"""Sequencia GMLAN de programacao: destravar, entrar em modo de programacao, subir um kernel para a RAM e
executa-lo. Implementacao propria sobre uds.py, escrita a partir da descricao publica do protocolo (duas
fontes abertas independentes concordam na sequencia). Sem seed/key embutido: unlock recebe key_fn.

Objetivo no projeto E83: subir o NOSSO leitor para a SRAM pela tomada de diagnostico e deixa-lo devolver a
Flash pela CAN, sem abrir o modulo. Nao testado em ECU real; so contra o simulador (sim_ecu.py).
"""
import struct

from uds import Uds, NegativeResponse

KERNEL_LOAD_ADDR = 0x40014000    # igual ao do projeto da E78 (MPC5566); confirmar para a E83
MAX_RAM = 48 * 1024
CHUNK = 2042                     # 2048 - 6 (cabecalho addr) por bloco de TransferData


class GmProgError(Exception):
    pass


def unlock(uds: Uds, key_fn, level: int = 1) -> bool:
    """Destrava o acesso de diagnostico. key_fn(seed_bytes)->key_bytes vem de fora (diretorio privado)."""
    return uds.security_access(key_fn, level=level)


def suppress_broadcast(uds: Uds) -> None:
    """DisableNormalCommunication (0x28): cala o transito normal no barramento. Resposta pode faltar."""
    uds.request(0x28, tolerate_no_response=True)


def programming_session(uds: Uds) -> None:
    uds.diagnostic_session(0x02)


def enter_loader(uds: Uds) -> None:
    """Os dois passos GM (0xA5 01 e 0xA5 03) que entram no carregador de fabrica. Podem nao responder."""
    uds.request(0xA5, b"\x01", tolerate_no_response=True)
    uds.request(0xA5, b"\x03", tolerate_no_response=True)


def upload_kernel(uds: Uds, image: bytes, load_addr: int = KERNEL_LOAD_ADDR, chunk: int = CHUNK) -> None:
    """Sobe a imagem para a RAM: RequestDownload (0x34) com o tamanho total e TransferData (0x36 00 addr)."""
    if not image:
        raise GmProgError("imagem vazia")
    if len(image) > MAX_RAM:
        raise GmProgError("imagem de %d bytes passa do teto de RAM (%d)" % (len(image), MAX_RAM))
    total = 0
    for off in range(0, len(image), chunk):
        total += 6 + len(image[off:off + chunk])
    uds.request(0x34, b"\x00" + struct.pack(">I", total)[1:])   # 0x34 00 <len:3>
    for off in range(0, len(image), chunk):
        part = image[off:off + chunk]
        uds.request(0x36, b"\x00" + struct.pack(">I", load_addr + off) + part)


def execute(uds: Uds, entry: int = KERNEL_LOAD_ADDR) -> None:
    """Passa o controle para o codigo carregado (0x36 80 <entry:4>). O carregador de fabrica pode saltar sem
    responder ao UDS: a prontidao se confirma na fase 2, quando o nosso leitor comeca a responder. Por isso tolera
    a falta de resposta; um 7F explicito (entry recusado) ainda e erro."""
    uds.request(0x36, b"\x80" + struct.pack(">I", entry), tolerate_no_response=True)


def load_and_run(uds: Uds, image: bytes, key_fn, load_addr: int = KERNEL_LOAD_ADDR) -> None:
    """Fluxo completo: destrava, cala o barramento, entra em programacao e no carregador, sobe e executa."""
    unlock(uds, key_fn)
    suppress_broadcast(uds)
    programming_session(uds)
    enter_loader(uds)
    upload_kernel(uds, image, load_addr=load_addr)
    execute(uds, entry=load_addr)
