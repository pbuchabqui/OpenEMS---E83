/* Estagio 1 rodando no PC para test_boot_can_update.py: bootloader.cpp, boot_can_stream.cpp e bam_flasher.c de verdade,
 * sobre um modelo simples do modulo de Flash e um socket no lugar do FlexCAN. O modelo vem da mesma leitura do RM que
 * o driver: nao prova o chip.
 * Uso: sim_bootloader <fd> <flash.bin> [falha n]
 *   rx n: perde o n-esimo quadro recebido, contado do primeiro 'P'    bit n: corrompe esse quadro
 *   tx n: perde a n-esima resposta de 5 B                             jk 0: perde a resposta ao 'J'
 *   off n: "desliga" no n-esimo quadro recebido
 * Ao saltar ou desligar, grava a Flash no arquivo, escreve uma linha no stdout e fica surdo. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <linux/can.h>
#include <sys/socket.h>
#include <unistd.h>

#include "bam_flasher.h"
#include "boot_can_stream.h"
#include "boot_proto.h"
#include "bootloader.h"
#include "can_e83.h"
#include "flash_nvm.h"
#include "hal/can.h"
#include "nvm_layout.h"
#include "timebase.h"
#include "watchdog.h"

namespace {
int g_fd;
std::string g_path, g_fault;
int g_n, g_rx_n, g_tx_n;
bool g_drop_tx;
std::vector<uint8_t> g_flash(0x200000u, 0xFFu);

[[noreturn]] void finish(const char *what, uint32_t v)
{
    std::FILE *f = std::fopen(g_path.c_str(), "wb");
    if (f == nullptr || std::fwrite(g_flash.data(), 1u, g_flash.size(), f) != g_flash.size()) { std::exit(9); }
    std::fclose(f);
    std::printf("%s 0x%08x\n", what, (unsigned)v);
    std::fflush(stdout);
    can_frame c;
    while (recv(g_fd, &c, sizeof c, 0) > 0) {}
    std::exit(0);
}

/* Modulo de Flash. */
constexpr uint32_t kMcr = E83_FLASH_REG_BASE, kLmlr = kMcr + 4u, kHlr = kMcr + 8u, kSlmlr = kMcr + 0xCu,
                   kLmsr = kMcr + 0x10u, kHsr = kMcr + 0x14u;
constexpr uint32_t kDone = 0x400u, kPeg = 0x200u, kPgm = 0x10u, kErs = 4u, kEhv = 1u, kEnable = 0x80000000u;
uint32_t g_mcr = kDone, g_lmlr = 0x7FFFFFFFu, g_slmlr = 0x7FFFFFFFu, g_hlr = 0x7FFFFFFFu, g_lmsr, g_hsr;
struct Latched { uint32_t a, v; };
std::vector<Latched> g_latched;

bool unlocked(const e83_flash_block &b)
{
    const uint32_t m = 1u << b.lock_bit;
    return b.high ? (g_hlr & m) == 0u : ((g_lmlr | g_slmlr) & m) == 0u;
}
bool commit_program()
{
    for (const Latched &l : g_latched) {
        const e83_flash_block *b = e83_flasher_find_block(l.a, 4u);
        uint32_t old;
        std::memcpy(&old, &g_flash[l.a], 4u);
        if (b == nullptr || !unlocked(*b) || (old != 0xFFFFFFFFu && old != l.v)) { return false; }
        std::memcpy(&g_flash[l.a], &l.v, 4u);
    }
    return !g_latched.empty();
}
bool commit_erase()
{
    bool any = false;
    for (uint32_t i = 0u; i < e83_flash_blocks_count; ++i) {
        const e83_flash_block &b = e83_flash_blocks[i];
        if (((b.high ? g_hsr : g_lmsr) & (1u << b.lock_bit)) == 0u) { continue; }
        if (!unlocked(b)) { return false; }
        std::memset(&g_flash[b.addr], 0xFF, b.size);
        any = true;
    }
    return any;
}
void lock_write(uint32_t &r, uint32_t v, uint32_t pass)
{
    if (v == pass) { r |= kEnable; } else if ((r & kEnable) != 0u) { r = v | kEnable; }
}
}  // namespace

extern "C" {
uint32_t e83_test_rd(uint32_t a)
{
    switch (a) {
    case kMcr: return g_mcr;
    case kLmlr: return g_lmlr;
    case kHlr: return g_hlr;
    case kSlmlr: return g_slmlr;
    case kLmsr: return g_lmsr;
    case kHsr: return g_hsr;
    default: std::fprintf(stderr, "leitura inesperada em 0x%08x\n", (unsigned)a); std::exit(9);
    }
}
void e83_test_wr(uint32_t a, uint32_t v)
{
    switch (a) {
    case kMcr:
        if ((v & kEhv) != 0u && (g_mcr & kEhv) == 0u) {
            const bool ok = (v & kPgm) != 0u ? commit_program() : (v & kErs) != 0u && commit_erase();
            g_mcr = (v & ~kPeg) | kDone | (ok ? kPeg : 0u);
        } else {
            g_mcr = (v & ~kPeg) | kDone | (g_mcr & kPeg);
        }
        if ((v & (kPgm | kErs)) == 0u) { g_latched.clear(); g_lmsr = g_hsr = 0u; }
        break;
    case kLmlr: lock_write(g_lmlr, v, E83_FLASH_LMLR_PASSWORD); break;
    case kHlr: lock_write(g_hlr, v, E83_FLASH_HLR_PASSWORD); break;
    case kSlmlr: lock_write(g_slmlr, v, E83_FLASH_SLMLR_PASSWORD); break;
    case kLmsr: g_lmsr = v; break;
    case kHsr: g_hsr = v; break;
    default:
        if (a + 4u > g_flash.size()) { std::fprintf(stderr, "escrita inesperada em 0x%08x\n", (unsigned)a); std::exit(9); }
        if ((g_mcr & kPgm) != 0u) { g_latched.push_back({a, v}); }
    }
}
uint64_t e83_test_tb(void) { return e83_tb_read(); }
void e83_test_prefetch(int) {}
uint32_t e83_test_ee_on(void) { return 0u; }
void e83_test_ee_restore(uint32_t) {}
uint32_t e83_test_safe_copy(uint32_t a, uint32_t *d, uint32_t n)
{
    if (a + 4u * n > g_flash.size()) { return 1u; }
    std::memcpy(d, &g_flash[a], 4u * n);
    return 0u;
}

uint64_t e83_tb_read(void)
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec)) * E83_TB_PER_US / 1000u;
}
void e83_wdt_kick(void) {}
bool e83_can_tx_idle(void) noexcept { return true; }
bool e83_can_stop(void) noexcept { return true; }
}
void e83_test_jump(uint32_t entry) { finish("saltou", entry); }

namespace ems::hal {
void can0_init() noexcept {}
bool can0_bus_off() noexcept { return false; }
bool can0_recover() noexcept { return false; }
bool can0_tx(const CanFrame &f) noexcept
{
    if ((g_fault == "tx" && f.dlc == 5u && ++g_tx_n == g_n) || g_drop_tx) { g_drop_tx = false; return true; }
    can_frame c{};
    c.can_id = 0x123u;   /* outro modulo falando antes de cada resposta */
    c.can_dlc = 1u;
    c.data[0] = 'F';
    if (send(g_fd, &c, sizeof c, 0) != ssize_t(sizeof c)) { return false; }
    c.can_id = f.id;
    c.can_dlc = f.dlc;
    std::memcpy(c.data, f.data, 8u);
    return send(g_fd, &c, sizeof c, 0) == ssize_t(sizeof c);
}
bool can0_rx_pop(CanFrame &out) noexcept
{
    can_frame c;
    const ssize_t r = recv(g_fd, &c, sizeof c, MSG_DONTWAIT);
    if (r == 0) { std::exit(8); }   /* o PC fechou */
    if (r != ssize_t(sizeof c)) { usleep(20); return false; }
    if (c.can_id == E83_BOOTCAN_CMD_ID && (g_rx_n > 0 || (c.data[0] == 'P' && c.can_dlc == 8u))) {
        ++g_rx_n;
        if (g_rx_n == g_n) {
            if (g_fault == "rx") { return false; }
            if (g_fault == "bit") { c.data[3] ^= 0x10u; }
            if (g_fault == "off") { finish("desligou", 0u); }
        }
        if (g_fault == "jk" && c.can_dlc == 1u && c.data[0] == 'J') { g_drop_tx = true; }
    }
    out = CanFrame{};
    out.id = c.can_id;
    out.dlc = c.can_dlc;
    std::memcpy(out.data, c.data, 8u);
    return true;
}
}  // namespace ems::hal

int main(int argc, char **argv)
{
    if (argc != 3 && argc != 5) { return 2; }
    g_fd = std::atoi(argv[1]);
    g_path = argv[2];
    if (argc == 5) { g_fault = argv[3]; g_n = std::atoi(argv[4]); }
    std::FILE *f = std::fopen(argv[2], "rb");
    if (f == nullptr || std::fread(g_flash.data(), 1u, g_flash.size(), f) != g_flash.size()) { return 9; }
    std::fclose(f);
    e83_flasher_init(1);
    e83_bootcan_init();
    e83_boot_jump(e83_boot_run());
}
