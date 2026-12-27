/* Modelo simples do modulo de Flash, para os simuladores de PC que rodam o bam_flasher.c de verdade. Vem da mesma
 * leitura do RM que o driver: nao prova o chip. */
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

#include "bam_flasher.h"
#include "flash_nvm.h"
#include "nvm_layout.h"
#include "timebase.h"

namespace {
std::vector<uint8_t> g_flash(0x200000u, 0xFFu);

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
}
