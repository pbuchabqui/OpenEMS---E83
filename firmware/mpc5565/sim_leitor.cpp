/* leitor.c (e, com SIM_CAN, byte_link_can.c e boot_can_stream.cpp) de verdade no PC, para test_le_flash.py. A Flash e um
 * arquivo; o modelo vem do RM e nao prova o chip.
 * Uso: sim_leitor <fd> <flash+shadow.bin> <rsr> <ccr> [falha n]...
 *   ecc a: doubleword a com erro   dif a: a doubleword a muda a partir da segunda leitura
 *   perde n | bit n | tarde n: a n-esima resposta de bloco some, vem corrompida ou atrasa 1,3 s
 *   morre n: para de responder na n-esima
 * Sai com 7 se a Flash for lida com o acesso desabilitado. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <sys/socket.h>
#include <unistd.h>

#include "flash_nvm.h"
#include "leitor.h"
#include "sysinfo.h"
#include "timebase.h"
#ifdef SIM_CAN
#include <linux/can.h>
#include "boot_can_stream.h"
#include "boot_proto.h"
#include "hal/can.h"
#endif

namespace {
int g_fd;
uint32_t g_rsr, g_ccr;
std::vector<uint8_t> g_mem(0x200400u);
std::set<uint32_t> g_ecc;
std::map<uint32_t, int> g_dif;
std::map<std::string, int> g_at;
int g_reads;          /* blocos pedidos ate agora */
bool g_block_reply;   /* a resposta em montagem e de um bloco */
std::vector<uint8_t> g_out;

bool hit(const char *f) { return g_block_reply && g_at.count(f) != 0u && g_at[f] == g_reads; }
void tx_all(const void *p, size_t n)
{
    if (send(g_fd, p, n, MSG_NOSIGNAL) != ssize_t(n)) { std::exit(0); }
}
/* true = a resposta segue para o PC */
bool fault()
{
    if (g_block_reply && g_at.count("morre") != 0u && g_reads >= g_at["morre"]) { return false; }
    if (hit("tarde")) { g_at.erase("tarde"); usleep(1300000); }
    if (hit("perde")) { return false; }
    return true;
}
}  // namespace

extern "C" {
uint32_t e83_test_reg(uint32_t a)
{
    switch (a) {
    case E83_SIU_MIDR_ADDR: return 0x55650010u;
    case E83_SIU_RSR_ADDR: return g_rsr;
    case 0xC3F90980u: return g_ccr;
    default: std::exit(9);
    }
}
uint32_t e83_nvm_safe_copy(const volatile uint32_t *src, uint32_t *dst, uint32_t n) noexcept
{
    const uint32_t a = uint32_t(reinterpret_cast<uintptr_t>(src));
    if (e83_leitor_flash_state(g_rsr, g_ccr) != E83_LEITOR_FLASH_OK) { std::exit(7); }
    if (!g_block_reply) { ++g_reads; g_block_reply = true; }
    const uint32_t off = a >= 0x00FFFC00u ? a - 0x00FFFC00u + 0x200000u : a;
    if (off + 4u * n > g_mem.size() || (a >= 0x200000u && a < 0x00FFFC00u)) { std::exit(9); }
    std::memcpy(dst, &g_mem[off], 4u * n);
    if (g_dif.count(a) != 0u && g_dif[a]++ > 0) { dst[0] ^= 1u; }
    if (g_ecc.count(a) != 0u) { dst[0] = 0x12345678u; return 1u; }
    return 0u;
}
uint64_t e83_tb_read(void)
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec)) * E83_TB_PER_US / 1000u;
}
void e83_link_service(void) { usleep(20); }
void e83_wdt_kick(void) {}
bool e83_can_tx_idle(void) { return true; }
void e83_can_clock_ok(int) {}
}

#ifdef SIM_CAN
namespace ems::hal {
void can0_init() noexcept {}
bool can0_bus_off() noexcept { return false; }
bool can0_recover() noexcept { return false; }
bool can0_tx(const CanFrame &f) noexcept
{
    static bool pass = true;
    static int nth = 0;
    static int block = -1;
    if (block != g_reads || !g_block_reply) { block = g_reads; nth = 0; pass = fault(); }
    if (++nth == 5 && hit("perde1")) { return true; }
    if (!pass) { return true; }
    can_frame c{};
    c.can_id = f.id;
    c.can_dlc = f.dlc;
    std::memcpy(c.data, f.data, 8u);
    if (nth == 5 && hit("bit")) { c.data[2] ^= 0x10u; }
    tx_all(&c, sizeof c);
    return true;
}
bool can0_rx_pop(CanFrame &out) noexcept
{
    can_frame c;
    const ssize_t r = recv(g_fd, &c, sizeof c, MSG_DONTWAIT);
    if (r == 0) { std::exit(0); }
    if (r != ssize_t(sizeof c)) { return false; }
    out = CanFrame{};
    out.id = c.can_id;
    out.dlc = c.can_dlc;
    std::memcpy(out.data, c.data, 8u);
    return true;
}
}  // namespace ems::hal
#else
namespace {
bool sim_rx(uint8_t *b)
{
    const ssize_t r = recv(g_fd, b, 1u, MSG_DONTWAIT);
    if (r == 0) { std::exit(0); }
    return r == 1;
}
bool sim_tx(uint8_t b) { g_out.push_back(b); return true; }
void sim_flush()
{
    if (fault()) {
        if (hit("bit")) { g_out[50] ^= 0x10u; }
        if (hit("perde1")) { g_out.erase(g_out.begin() + 50); }
        tx_all(g_out.data(), g_out.size());
    }
    g_out.clear();
}
const e83_byte_link e83_leitor_sim = { sim_rx, sim_tx, sim_flush };
}  // namespace
#endif

int main(int argc, char **argv)
{
    if (argc < 5 || (argc - 5) % 2 != 0) { return 2; }
    g_fd = std::atoi(argv[1]);
    g_rsr = uint32_t(std::strtoul(argv[3], nullptr, 0));
    g_ccr = uint32_t(std::strtoul(argv[4], nullptr, 0));
    for (int i = 5; i < argc; i += 2) {
        const std::string f = argv[i];
        const uint32_t v = uint32_t(std::strtoul(argv[i + 1], nullptr, 0));
        if (f == "ecc") { g_ecc.insert(v); } else if (f == "dif") { g_dif[v] = 0; } else { g_at[f] = int(v); }
    }
    std::FILE *f = std::fopen(argv[2], "rb");
    if (f == nullptr || std::fread(g_mem.data(), 1u, g_mem.size(), f) != g_mem.size()) { return 9; }
    std::fclose(f);
#ifdef SIM_CAN
    e83_link_can_init();
    const e83_byte_link &link = e83_link_can;
#else
    const e83_byte_link &link = e83_leitor_sim;
#endif
    for (;;) {
        e83_leitor_poll(&link);
        g_block_reply = false;
        e83_link_service();
    }
}
