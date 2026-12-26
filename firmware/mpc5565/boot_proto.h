/* Protocolo do bootloader de 2 estagios (bootloader.h). NAO executado em chip.
 *
 * A primeira gravacao ainda precisa de BAM/JTAG/ferramenta comercial (docs/bancada.md). Depois, o estagio 1 (L0)
 * escuta o CAN por E83_BOOT_WINDOW_MS a cada boot; sem pedido e com app valido, salta para o estagio 2 (M0).
 *
 * Os dois IDs CAN sao INVENTADOS por este projeto (nao sao UDS da GM): so para a bancada, com a E83 fora do carro.
 * Antes de ligar o chicote real, varrer o barramento e confirmar que nenhum modulo os usa.
 *
 * Os bytes dos quadros formam um fluxo continuo (boot_can_stream.h). Inteiros em little-endian, crc = CRC-32 (zlib):
 *   'W'                                          -> 'K'                 entra (ou segue) no modo de atualizacao; o PC
 *                                                                       repete ate receber 'K', a janela e curta
 *   'S'                                          -> 'K'                 ping
 *   'P' addr[4] len[4] dado[len] crc[4]          -> 'K' crc_lido[4] | 'F'   programa (len <= 32, multiplo de 8); o crc
 *                                                                       cobre addr+len+dado; crc_lido so o dado relido
 *   'E' indice[4] crc[4]                         -> 'K' | 'F'           apaga um bloco de e83_flash_blocks
 *   'J'                                          -> 'K' | 'F'           salta; 'F' = app invalido, nao salta
 * 'P' e 'E' abaixo de M0 (estagio 1 e NVM) sao recusados. Quadro invalido ou incompleto: descarta a entrada ate
 * haver silencio e responde 'F'. Sem comando valido por E83_BOOT_IDLE_MS, salta se o app for valido.
 */
#pragma once
#include <stdint.h>

#ifndef E83_BOOTCAN_CMD_ID
#define E83_BOOTCAN_CMD_ID 0x6F0u
#endif
#ifndef E83_BOOTCAN_RSP_ID
#define E83_BOOTCAN_RSP_ID 0x6F1u
#endif

/* Valores de trabalho, a conferir na bancada. */
#ifndef E83_BOOT_WINDOW_MS
#define E83_BOOT_WINDOW_MS 200u
#endif
#ifndef E83_BOOT_IDLE_MS
#define E83_BOOT_IDLE_MS 30000u
#endif

#define E83_BOOT_CMD_ENTER_UPDATE 'W'
#define E83_BOOT_CMD_PING         'S'
#define E83_BOOT_CMD_PROGRAM      'P'
#define E83_BOOT_CMD_ERASE        'E'
#define E83_BOOT_CMD_JUMP         'J'

#define E83_BOOT_RSP_OK   'K'
#define E83_BOOT_RSP_FAIL 'F'
