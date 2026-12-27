/* Comandos da imagem de GRAVACAO via BAM (bam_flasher.h). NAO executado em chip.
 *
 * Imagem separada da de bancada (bancada_main.c): carrega na SRAM do mesmo jeito (etapa 3 do roteiro), mas em
 * vez de so reportar status, recebe pela eSCI A ou pelo CAN A um comando de cada vez e grava ou apaga a Flash de verdade.
 * E83_BAM_FLASH_WRITE_VERIFIED/E83_BAM_FLASH_ERASE_VERIFIED continuam em 0 por padrao (bam_flasher.h): sem
 * ligar nenhum dos dois, todo comando desta imagem responde 'F' sem tocar em registrador nenhum.
 *
 * Protocolo (byte_link.h, depois do PLL travar; ver tools/bam_flash_sender.py):
 *   'S'                                      -> 'K'                         ping/handshake
 *   'P' addr[4 LE] len[4 LE] dado[len] crc[4 LE]  -> 'K' crc_lido[4 LE] | 'F'   programa (len <= 32, multiplo de 8)
 *   'E' indice[4 LE] crc[4 LE]               -> 'K' | 'F'                   apaga o bloco de indice (e83_flash_blocks)
 * O crc do 'P' cobre addr+len+dado e o do 'E' o indice; crc_lido cobre so o dado relido. Byte de comando
 * desconhecido e ignorado. Quadro invalido, ou 2 s sem byte novo no meio dele: descarta a entrada ate haver silencio
 * e responde 'F'.
 */
#include "bam_flasher.h"
#include "timebase.h"

#define CMD_TIMEOUT_TB (2ull * E83_FSYS_HZ)
#define PAYLOAD_MAX 32u   /* E83_NVM_PAGE: maior pagina que o modulo de Flash programa de uma vez */

static bool read_bytes(const struct e83_byte_link *l, uint8_t *buf, uint32_t n)
{
    for (uint32_t i = 0u; i < n; ++i) {
        if (!e83_link_rx_wait(l, &buf[i], CMD_TIMEOUT_TB)) { return false; }
    }
    return true;
}

static uint32_t load_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void answer(const struct e83_byte_link *l, uint8_t b)
{
    (void)l->tx(b);
    l->flush();
}

static void cmd_program(const struct e83_byte_link *l)
{
    uint8_t f[8u + PAYLOAD_MAX];
    uint8_t crcb[4];
    if (!read_bytes(l, f, 8u)) { e83_link_reject(l); return; }
    const uint32_t addr = load_le32(f);
    const uint32_t len = load_le32(f + 4);
    if (len == 0u || len > PAYLOAD_MAX || !read_bytes(l, f + 8, len) || !read_bytes(l, crcb, sizeof crcb)
        || e83_flasher_crc32(f, 8u + len, 0u) != load_le32(crcb)) {
        e83_link_reject(l);
        return;
    }
    uint8_t back[PAYLOAD_MAX];
    if (!e83_flasher_program(addr, f + 8, len) || !e83_flasher_read(addr, back, len)) { answer(l, 'F'); return; }
    const uint32_t crc = e83_flasher_crc32(back, len, 0u);   /* o PC confere contra o crc do arquivo original */
    bool ok = l->tx('K');
    for (uint32_t i = 0u; ok && i < 32u; i += 8u) { ok = l->tx((uint8_t)(crc >> i)); }
    l->flush();
}

static void cmd_erase(const struct e83_byte_link *l)
{
    uint8_t f[8];
    if (!read_bytes(l, f, sizeof f) || e83_flasher_crc32(f, 4u, 0u) != load_le32(f + 4)) { e83_link_reject(l); return; }
    if (!e83_flasher_erase_start(load_le32(f))) { answer(l, 'F'); return; }
    int8_t r;
    do { e83_link_service(); r = e83_flasher_erase_poll(); } while (r == 0);
    answer(l, r == 1 ? 'K' : 'F');
}

void e83_flasher_poll(const struct e83_byte_link *l)
{
    uint8_t cmd;
    if (!l->rx(&cmd)) { return; }
    switch (cmd) {
    case 'S': answer(l, 'K'); break;
    case 'P': cmd_program(l); break;
    case 'E': cmd_erase(l); break;
    default: break;   /* byte fora de um comando conhecido: ignora e resincroniza */
    }
}
