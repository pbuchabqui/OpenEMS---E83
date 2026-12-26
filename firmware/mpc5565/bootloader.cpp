/* Ver bootloader.h e boot_proto.h. NAO executado em chip. */
#include "bootloader.h"

#include "bam_flasher.h"
#include "boot_can_stream.h"
#include "boot_image.h"
#include "boot_proto.h"
#include "can_e83.h"
#include "timebase.h"
#include "watchdog.h"

#ifdef E83_HOST_TEST
[[noreturn]] void e83_test_jump(uint32_t entry);
#endif

namespace {

constexpr uint64_t ms_to_tb(uint32_t ms) { return static_cast<uint64_t>(ms) * E83_TB_PER_MS; }
constexpr uint64_t kCmdTimeout = ms_to_tb(2000u);
constexpr uint64_t kDrainSilence = ms_to_tb(20u);
constexpr uint64_t kDrainMax = ms_to_tb(1000u);
constexpr uint64_t kTxDrainMax = ms_to_tb(50u);
constexpr uint32_t kPayloadMax = 32u;   /* uma pagina de programa (E83_NVM_PAGE) */

struct CrcTable {
    uint32_t t[256];
    constexpr CrcTable() : t{}
    {
        for (uint32_t i = 0u; i < 256u; ++i) {
            uint32_t c = i;
            for (int b = 0; b < 8; ++b) { c = (c & 1u) != 0u ? (c >> 1) ^ 0xEDB88320u : c >> 1; }
            t[i] = c;
        }
    }
};
constexpr CrcTable kCrc;

uint32_t crc_step(uint32_t crc, const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0u; i < n; ++i) { crc = kCrc.t[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8); }
    return crc;
}

uint32_t load_be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

uint32_t load_le32(const uint8_t *p)
{
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | (uint32_t)p[0];
}

bool read_byte(uint8_t *b, uint64_t timeout)
{
    const uint64_t t0 = e83_tb_read();
    for (;;) {
        e83_wdt_kick();
        e83_bootcan_service();
        if (e83_bootcan_rx_pop(b)) { return true; }
        if (e83_tb_read() - t0 > timeout) { return false; }
    }
}

bool read_bytes(uint8_t *buf, uint32_t n)
{
    for (uint32_t i = 0u; i < n; ++i) {
        if (!read_byte(&buf[i], kCmdTimeout)) { return false; }
    }
    return true;
}

void reply(uint8_t status)
{
    e83_bootcan_tx_push(status);
    e83_bootcan_tx_kick();
}

/* O resto de um quadro recusado nao pode ser lido como comando: um 'E' solto nos dados apagaria um bloco. */
bool reject()
{
    const uint64_t t0 = e83_tb_read();
    uint8_t b;
    while (e83_tb_read() - t0 < kDrainMax && read_byte(&b, kDrainSilence)) {}
    reply(E83_BOOT_RSP_FAIL);
    return false;
}

bool cmd_program()
{
    uint8_t f[8u + kPayloadMax];
    uint8_t crcb[4];
    if (!read_bytes(f, 8u)) { return reject(); }
    const uint32_t addr = load_le32(f);
    const uint32_t len = load_le32(f + 4);
    if (len == 0u || len > kPayloadMax) { return reject(); }
    if (!read_bytes(f + 8, len) || !read_bytes(crcb, sizeof crcb)) { return reject(); }
    if (e83_flasher_crc32(f, 8u + len, 0u) != load_le32(crcb)) { return reject(); }

    uint8_t back[kPayloadMax];
    if (addr < E83_APP_BASE || !e83_flasher_program(addr, f + 8, len) || !e83_flasher_read(addr, back, len)) {
        reply(E83_BOOT_RSP_FAIL);
        return true;
    }
    const uint32_t crc = e83_flasher_crc32(back, len, 0u);
    e83_bootcan_tx_push(E83_BOOT_RSP_OK);
    for (uint32_t i = 0u; i < 4u; ++i) { e83_bootcan_tx_push(static_cast<uint8_t>(crc >> (8u * i))); }
    e83_bootcan_tx_kick();
    return true;
}

bool cmd_erase()
{
    uint8_t f[8];
    if (!read_bytes(f, sizeof f) || e83_flasher_crc32(f, 4u, 0u) != load_le32(f + 4)) { return reject(); }
    const uint32_t idx = load_le32(f);
    if (idx >= e83_flash_blocks_count || e83_flash_blocks[idx].addr < E83_APP_BASE || !e83_flasher_erase_start(idx)) {
        reply(E83_BOOT_RSP_FAIL);
        return true;
    }
    int8_t r;
    do { e83_wdt_kick(); r = e83_flasher_erase_poll(); } while (r == 0);
    reply(r == 1 ? E83_BOOT_RSP_OK : E83_BOOT_RSP_FAIL);
    return true;
}

bool window()
{
    const uint64_t t0 = e83_tb_read();
    const uint64_t limit = ms_to_tb(E83_BOOT_WINDOW_MS);
    for (;;) {
        const uint64_t elapsed = e83_tb_read() - t0;
        uint8_t b;
        if (elapsed >= limit || !read_byte(&b, limit - elapsed)) { return false; }
        if (b == E83_BOOT_CMD_ENTER_UPDATE) { reply(E83_BOOT_RSP_OK); return true; }
    }
}

uint32_t update_loop()
{
    uint64_t last = e83_tb_read();
    uint32_t entry;
    for (;;) {
        uint8_t cmd;
        bool valid = false;
        if (read_byte(&cmd, ms_to_tb(100u))) {
            switch (cmd) {
            case E83_BOOT_CMD_ENTER_UPDATE:
            case E83_BOOT_CMD_PING: reply(E83_BOOT_RSP_OK); valid = true; break;
            case E83_BOOT_CMD_PROGRAM: valid = cmd_program(); break;
            case E83_BOOT_CMD_ERASE: valid = cmd_erase(); break;
            case E83_BOOT_CMD_JUMP:
                if (e83_boot_app_valid(&entry)) { reply(E83_BOOT_RSP_OK); return entry; }
                reply(E83_BOOT_RSP_FAIL);
                valid = true;
                break;
            default: break;
            }
        }
        if (valid) { last = e83_tb_read(); }
        if (e83_tb_read() - last > ms_to_tb(E83_BOOT_IDLE_MS)) {
            if (e83_boot_app_valid(&entry)) { return entry; }
            last = e83_tb_read();
        }
    }
}

}  // namespace

extern "C" bool e83_boot_app_valid(uint32_t *entry)
{
    uint8_t buf[256];
    if (!e83_flasher_read(E83_APP_BASE, buf, E83_APP_HDR_SIZE)) { return false; }
    const uint32_t start = load_be32(buf + 4);
    const uint32_t len = load_be32(buf + 8);
    const uint32_t want = load_be32(buf + 12);
    if (load_be32(buf) != E83_APP_MAGIC || len <= E83_APP_HDR_SIZE || len > E83_APP_END - E83_APP_BASE ||
        (len & 7u) != 0u || (start & 3u) != 0u || start < E83_APP_BASE + E83_APP_HDR_SIZE ||
        start >= E83_APP_BASE + len) {
        return false;
    }
    uint32_t crc = crc_step(0xFFFFFFFFu, buf, 12u);
    for (uint32_t off = E83_APP_HDR_SIZE; off < len;) {
        const uint32_t n = len - off < sizeof buf ? len - off : (uint32_t)sizeof buf;
        e83_wdt_kick();
        if (!e83_flasher_read(E83_APP_BASE + off, buf, n)) { return false; }
        crc = crc_step(crc, buf, n);
        off += n;
    }
    if (~crc != want) { return false; }
    *entry = start;
    return true;
}

extern "C" uint32_t e83_boot_run(void)
{
    uint32_t entry;
    if (!window() && e83_boot_app_valid(&entry)) { return entry; }
    return update_loop();
}

extern "C" void e83_boot_jump(uint32_t entry)
{
    const uint64_t t0 = e83_tb_read();
    while (!e83_can_tx_idle() && e83_tb_read() - t0 < kTxDrainMax) {}
    (void)e83_can_stop();
    e83_wdt_kick();
#ifdef E83_HOST_TEST
    e83_test_jump(entry);
#else
    __asm__ volatile("wrteei 0\n\tmtctr %0\n\tbctr" : : "r"(entry) : "ctr", "memory");
    __builtin_unreachable();
#endif
}
