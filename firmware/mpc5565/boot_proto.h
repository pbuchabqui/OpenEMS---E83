/* Protocolo do bootloader de 2 estagios (estagio 1: este arquivo + bootloader.h/.cpp). NAO executado em chip.
 *
 * Ideia (aprovada pelo usuario em 2026-12-26): a primeira gravacao da E83 ainda precisa de BAM/JTAG/I-O-Terminal
 * (docs/bancada.md). A partir dai, um estagio 1 pequeno, gravado uma vez em L0, escuta CAN por uma janela curta
 * a cada boot; sem pedido, pula direto para o estagio 2 (OpenEMS de verdade, em M0+, sem mudanca nenhuma no
 * mpc5565_e83.ld do app). Com pedido, grava a imagem nova usando o MESMO motor do bam_flasher.c (e83_flasher_*),
 * so que recebendo os bytes por CAN em vez de pela eSCI do BAM.
 *
 * Dois IDs CAN proprios, INVENTADOS por este projeto (nao sao UDS/diagnostico real da GM): servem so na bancada,
 * com a E83 fora do carro. Antes de qualquer uso com o chicote real ligado, confirmar que nenhum modulo de
 * verdade usa esses IDs no barramento (varrer com o osciloscopio/analisador, nao supor).
 *
 * Fluxo de bytes: as mesmas 8 B de cada quadro CAN viram um fluxo continuo de bytes (boot_can_stream.h), do
 * mesmo jeito que o bam_flasher_main.c ja consome bytes da UART. O protocolo de COMANDO por cima e o mesmo do
 * bam_flasher_main.c (ver o cabecalho dele), com dois comandos a mais:
 *   'J'                                      -> 'K'                        pula para o estagio 2 (M0), fim da janela
 *   'W' (so do PC para o ECU, durante a janela de boot, antes de qualquer outro byte) entra em modo atualizacao;
 *       sem esse byte dentro de E83_BOOT_WINDOW_MS, o estagio 1 pula direto para o estagio 2 sozinho.
 */
#pragma once
#include <stdint.h>

/* IDs CAN padrao (11 bits). Arbitrarios, fora da faixa tipica de diagnostico GM (0x7E0-0x7EF); a definir de
 * verdade antes de usar com o chicote real ligado - ver aviso acima. */
#ifndef E83_BOOTCAN_CMD_ID
#define E83_BOOTCAN_CMD_ID 0x6F0u
#endif
#ifndef E83_BOOTCAN_RSP_ID
#define E83_BOOTCAN_RSP_ID 0x6F1u
#endif

/* Janela de espera pelo byte 'W' a cada boot, antes de pular para o estagio 2. Numero de trabalho, a medir na
 * bancada (tem de ser maior que o pior caso de latencia do host para mandar o 'W' depois de ver o primeiro
 * quadro de "cheguei", e menor que o atraso de partida que o motor tolera). */
#ifndef E83_BOOT_WINDOW_MS
#define E83_BOOT_WINDOW_MS 200u
#endif

#define E83_BOOT_CMD_ENTER_UPDATE 'W'
#define E83_BOOT_CMD_PING         'S'
#define E83_BOOT_CMD_PROGRAM      'P'
#define E83_BOOT_CMD_ERASE        'E'
#define E83_BOOT_CMD_JUMP         'J'

#define E83_BOOT_RSP_OK   'K'
#define E83_BOOT_RSP_FAIL 'F'
