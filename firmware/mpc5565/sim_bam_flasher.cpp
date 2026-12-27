/* bam_flasher_cmd.c e bam_flasher.c de verdade no PC, para test_bam_flash_sender.py, sobre sim_flash.hpp e um socket no
 * lugar da serial. Uso: sim_bam_flasher <fd> <flash.bin> [perde n]     perde: some com a n-esima resposta
 * Quando o PC fecha, grava a Flash no arquivo. */
#include <string>

#include <sys/socket.h>
#include <unistd.h>

#include "byte_link.h"
#include "sim_flash.hpp"

namespace {
int g_fd, g_lose, g_n;
const char *g_path;
std::vector<uint8_t> g_out;

void finish()
{
    std::FILE *f = std::fopen(g_path, "wb");
    if (f == nullptr || std::fwrite(g_flash.data(), 1u, g_flash.size(), f) != g_flash.size()) { std::exit(9); }
    std::fclose(f);
    std::exit(0);
}
bool rx(uint8_t *b)
{
    const ssize_t r = recv(g_fd, b, 1u, MSG_DONTWAIT);
    if (r == 0) { finish(); }
    return r == 1;
}
bool tx(uint8_t b) { g_out.push_back(b); return true; }
void flush()
{
    if (++g_n != g_lose && send(g_fd, g_out.data(), g_out.size(), MSG_NOSIGNAL) < 0) { finish(); }
    g_out.clear();
}
const e83_byte_link kLink = { rx, tx, flush };
}  // namespace

extern "C" void e83_link_service(void) { usleep(20); }
extern "C" void e83_wdt_kick(void) {}

int main(int argc, char **argv)
{
    if (argc != 3 && argc != 5) { return 2; }
    g_fd = std::atoi(argv[1]);
    g_path = argv[2];
    if (argc == 5) { g_lose = std::atoi(argv[4]); }
    std::FILE *f = std::fopen(g_path, "rb");
    if (f == nullptr || std::fread(g_flash.data(), 1u, g_flash.size(), f) != g_flash.size()) { return 9; }
    std::fclose(f);
    e83_flasher_init(1);
    for (;;) {
        e83_flasher_poll(&kLink);
        e83_link_service();
    }
}
