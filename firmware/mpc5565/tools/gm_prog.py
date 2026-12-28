#!/usr/bin/env python3
"""Sequencia GMLAN de programacao: destravar, entrar em modo de programacao, subir um kernel para a RAM e
executa-lo. Implementacao propria sobre uds.py, escrita a partir da descricao publica do protocolo (duas
fontes abertas independentes concordam na sequencia). Sem seed/key embutido: unlock recebe key_fn.

Objetivo no projeto E83: subir o NOSSO leitor para a SRAM pela tomada de diagnostico e deixa-lo devolver a
Flash pela CAN, sem abrir o modulo. Nao testado em ECU real; so contra o simulador (sim_ecu.py).
"""
import struct

from uds import Uds, NegativeResponse

# Limites da SRAM do MPC5565 na E83: 80 KB, de 0x40000000 ao fim EXCLUSIVO 0x40014000 (medido no projeto).
# NAO ha endereco de carga padrao: o do projeto da E78 (0x40014000) e o FIM da SRAM da E83 (a E78/MPC5566 tem
# 128 KB), logo invalido aqui. O endereco real vem do carregador de fabrica da E83, ainda nao confirmado, e e
# obrigatorio em quem chama (load_and_run/upload_kernel/execute).
SRAM_BASE = 0x40000000
SRAM_END = 0x40014000            # fim exclusivo (0x40000000 + 80 KB)
STACK_SIZE = 8 * 1024            # pilha reservada no topo da SRAM (mpc5565_e83_obd.ld.in)
MAX_RAM = 48 * 1024
CHUNK = 2040                     # 2048 - 6 (cabecalho addr) por bloco, arredondado para baixo ao multiplo de 8:
                                 # a ECC da SRAM do MPC5565 exige escrita alinhada a doubleword (a E78 usa 2042)


class GmProgError(Exception):
    pass


def check_load(image: bytes, load_addr: int) -> None:
    """Valida imagem e endereco de carga ANTES de tocar na ECU (o fluxo ja destravou/calou o barramento depois)."""
    if not image:
        raise GmProgError("imagem vazia")
    if len(image) > MAX_RAM:
        raise GmProgError("imagem de %d bytes passa do teto de RAM (%d)" % (len(image), MAX_RAM))
    if load_addr % 8:
        raise GmProgError("endereco de carga 0x%08X nao e multiplo de 8 (ECC da SRAM exige doubleword)" % load_addr)
    if not (SRAM_BASE <= load_addr < SRAM_END):
        raise GmProgError("endereco de carga 0x%08X fora da SRAM da E83 [0x%08X, 0x%08X)"
                          % (load_addr, SRAM_BASE, SRAM_END))
    if load_addr + len(image) > SRAM_END - STACK_SIZE:
        raise GmProgError("imagem de %d bytes em 0x%08X invade a pilha (SRAM ate 0x%08X, %d KB de pilha)"
                          % (len(image), load_addr, SRAM_END, STACK_SIZE // 1024))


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


def upload_kernel(uds: Uds, image: bytes, load_addr: int, chunk: int = CHUNK) -> None:
    """Sobe a imagem para a RAM: RequestDownload (0x34) com o tamanho total e TransferData (0x36 00 addr)."""
    check_load(image, load_addr)
    total = 0
    for off in range(0, len(image), chunk):
        total += 6 + len(image[off:off + chunk])
    uds.request(0x34, b"\x00" + struct.pack(">I", total)[1:])   # 0x34 00 <len:3>
    for off in range(0, len(image), chunk):
        part = image[off:off + chunk]
        uds.request(0x36, b"\x00" + struct.pack(">I", load_addr + off) + part)


def execute(uds: Uds, entry: int) -> None:
    """Passa o controle para o codigo carregado (0x36 80 <entry:4>). O carregador de fabrica pode saltar sem
    responder ao UDS: a prontidao se confirma na fase 2, quando o nosso leitor comeca a responder. Por isso tolera
    a falta de resposta; um 7F explicito (entry recusado) ainda e erro."""
    uds.request(0x36, b"\x80" + struct.pack(">I", entry), tolerate_no_response=True)


def load_and_run(uds: Uds, image: bytes, key_fn, load_addr: int) -> None:
    """Fluxo completo: destrava, cala o barramento, entra em programacao e no carregador, sobe e executa.
    Valida imagem e endereco ANTES de destravar/calar o barramento, para nao deixar a ECU num estado alterado
    (barramento calado, sessao de programacao) so para falhar depois na checagem de tamanho."""
    check_load(image, load_addr)
    unlock(uds, key_fn)
    suppress_broadcast(uds)
    programming_session(uds)
    enter_loader(uds)
    upload_kernel(uds, image, load_addr=load_addr)
    execute(uds, entry=load_addr)
