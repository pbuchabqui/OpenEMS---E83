/* Cabecalho da imagem do estagio 2 (OpenEMS), no inicio de M0. NAO executado em chip.
 *
 * O mpc5565_e83.ld reserva os 16 B e grava magic e entry; tools/carimba_app.py grava length e crc depois do link. O
 * estagio 1 (bootloader.cpp) so salta para uma imagem com o CRC certo. No boot direto (sem bootloader) nada le isto.
 *   +0 magic   +4 entry (_start)   +8 length (desde E83_APP_BASE, cabecalho incluso, multiplo de 8)   +12 crc
 * Campos em big-endian. crc = CRC-32 (zlib) dos bytes 0..11 seguidos dos bytes 16..length-1. */
#pragma once

#define E83_APP_BASE     0x00040000u   /* M0 */
#define E83_APP_END      0x001FFFC0u   /* fim da regiao FLASH do mpc5565_e83.ld */
#define E83_APP_HDR_SIZE 16u
#define E83_APP_MAGIC    0x45383341u   /* "E83A" */
