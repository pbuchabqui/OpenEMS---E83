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
#include <string>
#include <vector>

#include <linux/can.h>
#include <sys/socket.h>
#include <unistd.h>

#include "boot_can_stream.h"
#include "boot_proto.h"
#include "bootloader.h"
#include "can_e83.h"
#include "hal/can.h"
#include "sim_flash.hpp"
#include "watchdog.h"

namespace {
int g_fd;
std::string g_path, g_fault;
int g_n, g_rx_n, g_tx_n;
bool g_drop_tx;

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

}  // namespace

extern "C" {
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
