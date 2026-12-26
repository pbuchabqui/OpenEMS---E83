/* Ver bootloader.h. NAO executado em chip.
 *
 * Loop de comando quase identico ao bam_flasher_main.c (mesmo protocolo S/P/E, mesmo motor e83_flasher_*), so
 * trocando a origem dos bytes (eSCI -> boot_can_stream.h sobre CAN) e acrescentando 'J' (salto) e a espera por
 * 'W' (e83_boot_window). Extern "C" porque bam_flasher.h, boot_can_stream.h e watchdog.h/timebase.h ja sao. */
#include "bootloader.h"

#include "boot_can_stream.h"
#include "boot_entry.h"
#include "boot_proto.h"

extern "C" {
#include "bam_flasher.h"
#include "timebase.h"
#include "watchdog.h"
}

namespace {

#define TB_PER_MS (E83_FSYS_HZ / 1000ull)
#define PAYLOAD_MAX 32u   /* E83_NVM_PAGE: maior pagina que o modulo de Flash programa de uma vez (bam_flasher_main.c) */

bool read_byte_timeout(uint8_t *b, uint64_t t0, uint64_t timeout_tb)
{
    for (;;) {
        e83_wdt_kick();
        if (e83_bootcan_rx_pop(b)) { return true; }
        if (e83_tb_read() - t0 > timeout_tb) { return false; }
    }
}

bool read_bytes_timeout(uint8_t *buf, uint32_t n, uint64_t timeout_tb)
{
    const uint64_t t0 = e83_tb_read();
    for (uint32_t i = 0u; i < n; ++i) {
        if (!read_byte_timeout(&buf[i], t0, timeout_tb)) { return false; }
    }
    return true;
}

void write_byte(uint8_t b)
{
    e83_bootcan_tx_push(b);
}

uint32_t load_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void write_le32(uint32_t v)
{
    write_byte((uint8_t)v);
    write_byte((uint8_t)(v >> 8));
    write_byte((uint8_t)(v >> 16));
    write_byte((uint8_t)(v >> 24));
}

#define CMD_TIMEOUT_TB (2ull * E83_FSYS_HZ)   /* mesma janela do bam_flasher_main.c */

void cmd_program()
{
    uint8_t hdr[8];
    if (!read_bytes_timeout(hdr, sizeof hdr, CMD_TIMEOUT_TB)) { return; }
    const uint32_t addr = load_le32(hdr);
    const uint32_t len = load_le32(hdr + 4);
    if (len == 0u || len > PAYLOAD_MAX) { write_byte(E83_BOOT_RSP_FAIL); e83_bootcan_tx_kick(); return; }
    uint8_t payload[PAYLOAD_MAX];
    if (!read_bytes_timeout(payload, len, CMD_TIMEOUT_TB)) { return; }
    uint8_t crcb[4];
    if (!read_bytes_timeout(crcb, sizeof crcb, CMD_TIMEOUT_TB)) { return; }
    if (e83_flasher_crc32(payload, len, 0u) != load_le32(crcb)) {
        write_byte(E83_BOOT_RSP_FAIL); e83_bootcan_tx_kick(); return;
    }
    if (!e83_flasher_program(addr, payload, len)) { write_byte(E83_BOOT_RSP_FAIL); e83_bootcan_tx_kick(); return; }
    uint8_t back[PAYLOAD_MAX];
    if (!e83_flasher_read(addr, back, len)) { write_byte(E83_BOOT_RSP_FAIL); e83_bootcan_tx_kick(); return; }
    write_byte(E83_BOOT_RSP_OK);
    write_le32(e83_flasher_crc32(back, len, 0u));
    e83_bootcan_tx_kick();
}

void cmd_erase()
{
    uint8_t idxb[4];
    if (!read_bytes_timeout(idxb, sizeof idxb, CMD_TIMEOUT_TB)) { return; }
    const uint32_t idx = load_le32(idxb);
    if (!e83_flasher_erase_start(idx)) { write_byte(E83_BOOT_RSP_FAIL); e83_bootcan_tx_kick(); return; }
    int8_t r;
    do { e83_wdt_kick(); r = e83_flasher_erase_poll(); } while (r == 0);
    write_byte(r == 1 ? E83_BOOT_RSP_OK : E83_BOOT_RSP_FAIL);
    e83_bootcan_tx_kick();
}

}  // namespace

extern "C" bool e83_boot_window(uint32_t window_ms)
{
    const uint64_t t0 = e83_tb_read();
    const uint64_t timeout_tb = (uint64_t)window_ms * TB_PER_MS;
    for (;;) {
        e83_wdt_kick();
        uint8_t b;
        if (e83_bootcan_rx_pop(&b)) {
            if (b == E83_BOOT_CMD_ENTER_UPDATE) { return true; }
            /* byte desconhecido fora de um comando: ignora, igual ao bam_flasher_main.c */
        }
        if (e83_tb_read() - t0 > timeout_tb) { return false; }
    }
}

extern "C" void e83_boot_update_loop()
{
    for (;;) {
        e83_wdt_kick();
        uint8_t cmd;
        if (!read_byte_timeout(&cmd, e83_tb_read(), CMD_TIMEOUT_TB)) { continue; }
        switch (cmd) {
        case E83_BOOT_CMD_PING: write_byte(E83_BOOT_RSP_OK); e83_bootcan_tx_kick(); break;
        case E83_BOOT_CMD_PROGRAM: cmd_program(); break;
        case E83_BOOT_CMD_ERASE: cmd_erase(); break;
        case E83_BOOT_CMD_JUMP: write_byte(E83_BOOT_RSP_OK); e83_bootcan_tx_kick(); return;
        default: break;   /* resincroniza sozinho, igual ao bam_flasher_main.c */
        }
    }
}

extern "C" void e83_boot_jump_to_app()
{
    const uint32_t entry = *(volatile uint32_t *)E83_STAGE2_ENTRY_PTR_ADDR;
    __asm__ volatile(
        "wrteei 0\n\t"           /* interrupcoes fora antes do salto; o crt0 do estagio 2 regrava o MSR do zero */
        "mtctr %1\n\t"
        "mr 3, %0\n\t"           /* marca de boot_entry.h: o crt0 do estagio 2 captura isto em r14 logo na entrada */
        "bctr\n\t"
        :
        : "r"(static_cast<uint32_t>(E83_BOOT_REASON_JUMPED)), "r"(entry)
        : "r3", "ctr", "memory");
    __builtin_unreachable();
}
