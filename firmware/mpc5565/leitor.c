/* Ver leitor.h. */
#include "leitor.h"

#include "flash_nvm.h"   /* so o prototipo de e83_nvm_safe_copy (crt0.S) */
#include "sysinfo.h"
#include "timebase.h"

#define SIU_CCR_ADDR 0xC3F90980u
#define SIU_CCR_DISNEX 0x00010000u   /* bit 15 */
#define FLASH_SIZE 0x00200000u
#define SHADOW_BASE 0x00FFFC00u
#define SHADOW_SIZE 0x400u
#define BYTE_TIMEOUT_TB (500ull * E83_TB_PER_MS)
#define SILENCE_TB (50ull * E83_TB_PER_MS)

#ifdef E83_HOST_TEST
#define REG(a) e83_test_reg(a)
#else
#define REG(a) (*(volatile const uint32_t *)(a))
#endif

uint32_t e83_leitor_flash_state(uint32_t rsr, uint32_t ccr)
{
    const uint32_t bootcfg = (rsr >> 1) & 3u;
    if (bootcfg == 0u) { return E83_LEITOR_FLASH_OK; }
    if (bootcfg != 1u) { return E83_LEITOR_FLASH_UNKNOWN; }
    return (ccr & SIU_CCR_DISNEX) != 0u ? E83_LEITOR_FLASH_OK : E83_LEITOR_FLASH_DISABLED;
}

static uint32_t crc_add(uint32_t crc, uint8_t b)
{
    crc ^= b;
    for (int i = 0; i < 8; ++i) { crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u))); }
    return crc;
}

static uint32_t load_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool rx_wait(const struct e83_leitor_link *l, uint8_t *b, uint64_t timeout)
{
    const uint64_t t0 = e83_tb_read();
    while (!l->rx(b)) {
        e83_leitor_service();
        if (e83_tb_read() - t0 > timeout) { return false; }
    }
    return true;
}

/* Resposta em andamento: depois da primeira falha de envio o resto e descartado. */
struct reply {
    const struct e83_leitor_link *l;
    uint32_t crc;
    bool ok;
};

static void put(struct reply *r, uint8_t b)
{
    r->crc = crc_add(r->crc, b);
    r->ok = r->ok && r->l->tx(b);
}

static void put_le32(struct reply *r, uint32_t v)
{
    for (uint32_t i = 0u; i < 32u; i += 8u) { put(r, (uint8_t)(v >> i)); }
}

static struct reply reply_begin(const struct e83_leitor_link *l)
{
    const struct reply r = { l, 0xFFFFFFFFu, l->tx('K') };
    return r;
}

static void reply_end(struct reply *r)
{
    put_le32(r, ~r->crc);
    r->l->flush();
}

static bool in_range(uint32_t addr, uint32_t len)
{
    if (len == 0u || len > E83_LEITOR_BLOCK || ((addr | len) & 7u) != 0u) { return false; }
    if (addr < FLASH_SIZE) { return len <= FLASH_SIZE - addr; }
    return addr >= SHADOW_BASE && addr - SHADOW_BASE < SHADOW_SIZE && len <= SHADOW_SIZE - (addr - SHADOW_BASE);
}

static uint32_t flash_state(void) { return e83_leitor_flash_state(REG(E83_SIU_RSR_ADDR), REG(SIU_CCR_ADDR)); }

static void cmd_info(const struct e83_leitor_link *l)
{
    struct reply r = reply_begin(l);
    put_le32(&r, REG(E83_SIU_MIDR_ADDR));
    put_le32(&r, REG(E83_SIU_RSR_ADDR));
    put_le32(&r, REG(SIU_CCR_ADDR));
    put_le32(&r, flash_state());
    reply_end(&r);
}

static void cmd_read(const struct e83_leitor_link *l)
{
    static uint32_t data[E83_LEITOR_BLOCK / 4u];
    uint8_t map[E83_LEITOR_BLOCK / 64u] = {0};
    uint8_t f[12];
    uint32_t crc = 0xFFFFFFFFu;
    bool ok = true;
    for (uint32_t i = 0u; ok && i < sizeof f; ++i) {
        ok = rx_wait(l, &f[i], BYTE_TIMEOUT_TB);
        if (ok && i < 8u) { crc = crc_add(crc, f[i]); }
    }
    const uint32_t addr = ok ? load_le32(f) : 0u, len = ok ? load_le32(f + 4) : 0u;
    if (!ok || ~crc != load_le32(f + 8) || !in_range(addr, len) || flash_state() != E83_LEITOR_FLASH_OK) {
        /* O resto de um quadro recusado nao pode ser lido como comando. */
        uint8_t b;
        const uint64_t t0 = e83_tb_read();
        while (e83_tb_read() - t0 < BYTE_TIMEOUT_TB && rx_wait(l, &b, SILENCE_TB)) {}
        (void)l->tx('F');
        l->flush();
        return;
    }
    for (uint32_t i = 0u; i < len / 8u; ++i) {
        if (e83_nvm_safe_copy((const volatile uint32_t *)(uintptr_t)(addr + 8u * i), &data[2u * i], 2u) != 0u) {
            data[2u * i] = data[2u * i + 1u] = 0xFFFFFFFFu;
            map[i / 8u] |= (uint8_t)(1u << (i % 8u));
        }
    }
    struct reply r = reply_begin(l);
    put_le32(&r, addr);
    put_le32(&r, len);
    const uint8_t *p = (const uint8_t *)data;
    for (uint32_t i = 0u; i < len; ++i) { put(&r, p[i]); }
    for (uint32_t i = 0u; i < (len / 8u + 7u) / 8u; ++i) { put(&r, map[i]); }
    reply_end(&r);
}

void e83_leitor_poll(const struct e83_leitor_link *l)
{
    uint8_t cmd;
    if (!l->rx(&cmd)) { return; }
    if (cmd == 'S') {
        (void)l->tx('K');
        l->flush();
    } else if (cmd == 'I') {
        cmd_info(l);
    } else if (cmd == 'R') {
        cmd_read(l);
    }
}
