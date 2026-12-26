/* main da imagem de GRAVACAO via BAM (bam_flasher.h). NAO executado em chip.
 *
 * Imagem separada da de bancada (bancada_main.c): carrega na SRAM do mesmo jeito (etapa 3 do roteiro), mas em
 * vez de so reportar status, recebe pela eSCI um comando de cada vez e grava ou apaga a Flash de verdade.
 * E83_BAM_FLASH_WRITE_VERIFIED/E83_BAM_FLASH_ERASE_VERIFIED continuam em 0 por padrao (bam_flasher.h): sem
 * ligar nenhum dos dois, todo comando desta imagem responde 'F' sem tocar em registrador nenhum.
 *
 * Protocolo (eSCI A, 115200, depois do PLL travar; ver tools/bam_flash_sender.py):
 *   'S'                                      -> 'K'                         ping/handshake
 *   'P' addr[4 LE] len[4 LE] dado[len] crc[4 LE]  -> 'K' crc_lido[4 LE] | 'F'   programa (len <= 32, multiplo de 8)
 *   'E' indice[4 LE]                         -> 'K' | 'F'                   apaga o bloco de indice (e83_flash_blocks)
 * Qualquer byte de comando desconhecido e ignorado (resincroniza sozinho). Timeout de 2 s sem byte novo no meio
 * de um comando: aborta e volta a esperar o proximo comando (nao trava esperando um PC que caiu).
 */
#include "bam_flasher.h"
#include "clock.h"
#include "flash_biu.h"
#include "intc.h"
#include "timebase.h"
#include "uart.h"
#include "watchdog.h"

#define CMD_TIMEOUT_TB (2ull * E83_FSYS_HZ)

static int read_byte_timeout(uint8_t *b)
{
    const uint64_t t0 = e83_tb_read();
    for (;;) {
        e83_wdt_kick();
        if (e83_uart_rx_pop(b)) { return 1; }
        if (e83_tb_read() - t0 > CMD_TIMEOUT_TB) { return 0; }
    }
}

static int read_bytes_timeout(uint8_t *buf, uint32_t n)
{
    for (uint32_t i = 0u; i < n; ++i) {
        if (!read_byte_timeout(&buf[i])) { return 0; }
    }
    return 1;
}

static void write_byte(uint8_t b)
{
    while (!e83_uart_tx_push(b)) { e83_wdt_kick(); e83_uart_tx_kick(); }
    e83_uart_tx_kick();
}

static uint32_t load_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void write_le32(uint32_t v)
{
    write_byte((uint8_t)v);
    write_byte((uint8_t)(v >> 8));
    write_byte((uint8_t)(v >> 16));
    write_byte((uint8_t)(v >> 24));
}

#define PAYLOAD_MAX 32u   /* E83_NVM_PAGE: maior pagina que o modulo de Flash programa de uma vez */

static void cmd_program(void)
{
    uint8_t hdr[8];
    if (!read_bytes_timeout(hdr, sizeof hdr)) { return; }   /* timeout: sem resposta, o PC reenvia */
    const uint32_t addr = load_le32(hdr);
    const uint32_t len = load_le32(hdr + 4);
    if (len == 0u || len > PAYLOAD_MAX) { write_byte('F'); return; }
    uint8_t payload[PAYLOAD_MAX];
    if (!read_bytes_timeout(payload, len)) { return; }
    uint8_t crcb[4];
    if (!read_bytes_timeout(crcb, sizeof crcb)) { return; }
    if (e83_flasher_crc32(payload, len, 0u) != load_le32(crcb)) { write_byte('F'); return; }   /* transferencia corrompida */
    if (!e83_flasher_program(addr, payload, len)) { write_byte('F'); return; }
    uint8_t back[PAYLOAD_MAX];
    if (!e83_flasher_read(addr, back, len)) { write_byte('F'); return; }
    write_byte('K');
    write_le32(e83_flasher_crc32(back, len, 0u));   /* o PC confere contra o crc do arquivo original */
}

static void cmd_erase(void)
{
    uint8_t idxb[4];
    if (!read_bytes_timeout(idxb, sizeof idxb)) { return; }
    const uint32_t idx = load_le32(idxb);
    if (!e83_flasher_erase_start(idx)) { write_byte('F'); return; }
    int8_t r;
    do { e83_wdt_kick(); r = e83_flasher_erase_poll(); } while (r == 0);
    write_byte(r == 1 ? 'K' : 'F');
}

int main(void)
{
    e83_wdt_kick();
    const int clock_ok = e83_clock_init() == E83_CLOCK_OK;
    e83_wdt_start(E83_WDT_N_BOOT);
    if (!clock_ok) {
        for (;;) { e83_wdt_kick(); }   /* sem clock certo: nada de Flash, so segura o watchdog */
    }
    e83_flash_biu_init();
    e83_flasher_init(1);
    e83_uart_clock_ok(1);
    e83_uart_init(115200u);
    e83_uart_enable_rx();
    e83_irq_enable();

    for (;;) {
        e83_wdt_kick();
        uint8_t cmd;
        if (!read_byte_timeout(&cmd)) { continue; }
        switch (cmd) {
        case 'S': write_byte('K'); break;
        case 'P': cmd_program(); break;
        case 'E': cmd_erase(); break;
        default: break;   /* byte fora de um comando conhecido: ignora e resincroniza */
        }
    }
}
