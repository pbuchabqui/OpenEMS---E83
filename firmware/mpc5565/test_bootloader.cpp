/* Teste de host do bootloader.cpp com Flash, CAN e tempo falsos: recusas abaixo de M0, quadros invalidos, validacao
 * do app, janela e ociosidade. Com um argumento, confere tambem que a imagem carimbada (carimba_app.py) e aceita. */
#include <cstdio>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <string>
#include <vector>

#include "bam_flasher.h"
#include "boot_can_stream.h"
#include "boot_image.h"
#include "boot_proto.h"
#include "bootloader.h"
#include "can_e83.h"
#include "timebase.h"
#include "watchdog.h"

static int g_pass, g_fail;
#define CHECK(c) do { if (c) { ++g_pass; } else { ++g_fail; std::printf("FAIL linha %d: %s\n", __LINE__, #c); } } while (0)

namespace {
using Bytes = std::vector<uint8_t>;
struct Timed { uint64_t at; uint8_t b; };
struct Jumped { uint32_t entry; };

uint64_t now, last_kick, max_gap;
std::deque<Timed> rx;
Bytes tx;
Bytes flash(0x200000u, 0xFFu);
uint32_t ecc_bad;          /* endereco com erro de ECC (0: nenhum) */
unsigned programs, erases, stops, idle_after;
uint32_t erased_idx;
bool stopped_before_jump;

uint64_t ms(uint64_t n) { return n * E83_TB_PER_MS; }

void reset()
{
    now = last_kick = max_gap = 0u;
    rx.clear();
    tx.clear();
    flash.assign(flash.size(), 0xFFu);
    ecc_bad = 0u;
    programs = erases = stops = idle_after = 0u;
    erased_idx = 0xFFFFFFFFu;
}
void send(uint64_t at_ms, const Bytes &b) { for (uint8_t x : b) { rx.push_back({ms(at_ms), x}); } }
void le(Bytes &b, uint32_t v) { for (int i = 0; i < 4; ++i) { b.push_back(uint8_t(v >> (8 * i))); } }
void be(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; ++i) { p[i] = uint8_t(v >> (24 - 8 * i)); } }

Bytes cmd(char c, Bytes body, bool good_crc = true)
{
    le(body, e83_flasher_crc32(body.data(), uint32_t(body.size()), 0u) ^ (good_crc ? 0u : 1u));
    body.insert(body.begin(), uint8_t(c));
    return body;
}
Bytes erase(uint32_t idx, bool good = true) { Bytes b; le(b, idx); return cmd('E', b, good); }
Bytes program(uint32_t addr, const Bytes &d, bool good = true)
{
    Bytes b; le(b, addr); le(b, uint32_t(d.size())); b.insert(b.end(), d.begin(), d.end());
    return cmd('P', b, good);
}
void stamp(uint32_t entry, uint32_t len)
{
    uint8_t *p = &flash[E83_APP_BASE];
    be(p, E83_APP_MAGIC); be(p + 4, entry); be(p + 8, len);
    uint32_t c = e83_flasher_crc32(p, 12u, 0u);
    if (len > 16u && len < 0x100000u) { c = e83_flasher_crc32(p + 16, len - 16u, c); }
    be(p + 12, c);
}
void good_app()
{
    for (uint32_t i = 16u; i < 1000u; ++i) { flash[E83_APP_BASE + i] = uint8_t(i * 7u); }
    stamp(E83_APP_BASE + 0x20u, 1000u);
}
std::string sent() { return std::string(tx.begin(), tx.end()); }
}  // namespace

extern "C" {
uint64_t e83_tb_read(void) { return now += 800u; }   /* 10 us por leitura */
void e83_wdt_kick(void) { if (now - last_kick > max_gap) { max_gap = now - last_kick; } last_kick = now; }
void e83_bootcan_service(void) {}
bool e83_bootcan_rx_pop(uint8_t *b)
{
    if (rx.empty() || rx.front().at > now) { return false; }
    *b = rx.front().b;
    rx.pop_front();
    return true;
}
void e83_bootcan_tx_push(uint8_t b) { tx.push_back(b); }
void e83_bootcan_tx_kick(void) {}
bool e83_can_tx_idle(void) noexcept { return ++idle_after > 3u; }
bool e83_can_stop(void) noexcept { ++stops; return true; }

const struct e83_flash_block e83_flash_blocks[] = {
    {0x00000000u, 0x4000u, 0u, false}, {0x4000u, 0xC000u, 1u, false}, {0x10000u, 0xC000u, 2u, false},
    {0x1C000u, 0x4000u, 3u, false}, {0x20000u, 0x10000u, 4u, false}, {0x30000u, 0x10000u, 5u, false},
    {0x40000u, 0x20000u, 16u, false}, {0x60000u, 0x20000u, 17u, false},
};
const uint32_t e83_flash_blocks_count = 8u;
bool e83_flasher_program(uint32_t a, const void *s, uint32_t n) noexcept
{
    ++programs;
    std::memcpy(&flash[a], s, n);
    return true;
}
bool e83_flasher_erase_start(uint32_t i) noexcept
{
    ++erases;
    erased_idx = i;
    std::memset(&flash[e83_flash_blocks[i].addr], 0xFF, e83_flash_blocks[i].size);
    return true;
}
int8_t e83_flasher_erase_poll(void) noexcept { return 1; }
bool e83_flasher_read(uint32_t a, void *d, uint32_t n) noexcept
{
    if (((a | n) & 3u) != 0u || a + n > flash.size() || (ecc_bad >= a && ecc_bad < a + n)) { return false; }
    std::memcpy(d, &flash[a], n);
    return true;
}
uint32_t e83_flasher_crc32(const void *data, uint32_t len, uint32_t seed) noexcept
{
    uint32_t c = ~seed;
    for (uint32_t i = 0u; i < len; ++i) {
        c ^= static_cast<const uint8_t *>(data)[i];
        for (int b = 0; b < 8; ++b) { c = (c >> 1) ^ ((c & 1u) ? 0xEDB88320u : 0u); }
    }
    return ~c;
}
}
void e83_test_jump(uint32_t entry) { stopped_before_jump = stops == 1u; throw Jumped{entry}; }

int main(int argc, char **argv)
{
    const Bytes d8 = {1, 2, 3, 4, 5, 6, 7, 8};
    uint32_t e = 0u;

    /* Validacao do app. */
    reset();
    CHECK(!e83_boot_app_valid(&e));                                   /* apagado */
    good_app();
    CHECK(e83_boot_app_valid(&e) && e == E83_APP_BASE + 0x20u);
    flash[E83_APP_BASE + 999u] ^= 1u;
    CHECK(!e83_boot_app_valid(&e));                                   /* ultimo byte */
    flash[E83_APP_BASE + 999u] ^= 1u;
    ecc_bad = E83_APP_BASE + 600u;
    CHECK(!e83_boot_app_valid(&e));
    ecc_bad = E83_APP_BASE + 4u;
    CHECK(!e83_boot_app_valid(&e));
    ecc_bad = 0u;
    for (uint32_t len : {0u, 8u, 16u, 1001u, 1004u, 0xFFFFFFF8u, 0x001C0000u}) { stamp(E83_APP_BASE + 0x20u, len); CHECK(!e83_boot_app_valid(&e)); }
    for (uint32_t en : {0u, E83_APP_BASE, E83_APP_BASE + 0x22u, E83_APP_BASE + 1000u, 0xFFFFFFFCu}) {
        stamp(en, 1000u);
        CHECK(!e83_boot_app_valid(&e));
    }

    /* Sem pedido e com app valido: salta logo depois da janela, sem responder nada. */
    reset();
    good_app();
    CHECK(e83_boot_run() == E83_APP_BASE + 0x20u && tx.empty() && now >= ms(E83_BOOT_WINDOW_MS) && now < ms(250u));
    /* Trafego sem 'W' nao estica a janela. */
    reset();
    good_app();
    for (uint64_t t = 0u; t < 1000u; t += 5u) { send(t, {'x'}); }
    CHECK(e83_boot_run() != 0u && now < ms(250u));

    /* 'W', ping, 'J'. */
    reset();
    good_app();
    send(100u, {'W'}); send(300u, {'W', 'S', 'J'});
    CHECK(e83_boot_run() == E83_APP_BASE + 0x20u && sent() == "KKKK");

    /* Estagio 1 e NVM fora do alcance; indice fora da tabela; nada disso chega ao motor de Flash. */
    reset();
    good_app();
    send(0u, {'W'});
    for (uint32_t i : {0u, 1u, 2u, 3u, 4u, 5u, 8u, 0xFFFFFFFFu}) { send(1u, erase(i)); }
    for (uint32_t a : {0u, 0x3FF8u, 0x20000u, E83_APP_BASE - 8u}) { send(1u, program(a, d8)); }
    send(2u, {'J'});
    CHECK(e83_boot_run() != 0u && sent() == "KFFFFFFFFFFFFK" && programs == 0u && erases == 0u);

    /* Apagar M0 invalida o app: 'J' e recusado ate a imagem voltar inteira. */
    reset();
    good_app();
    const Bytes img(flash.begin() + E83_APP_BASE, flash.begin() + E83_APP_BASE + 1000);
    send(0u, {'W'}); send(1u, erase(6u)); send(2u, {'J'});
    for (uint32_t off = 32u; off < 1000u; off += 32u) {
        const uint32_t n = 1000u - off < 32u ? 1000u - off : 32u;
        send(3u, program(E83_APP_BASE + off, Bytes(img.begin() + off, img.begin() + off + n)));
    }
    send(4u, {'J'}); send(5u, program(E83_APP_BASE, Bytes(img.begin(), img.begin() + 32))); send(6u, {'J'});
    CHECK(e83_boot_run() == E83_APP_BASE + 0x20u && erases == 1u && erased_idx == 6u && programs == 32u);
    CHECK(sent().substr(0u, 3u) == "KKF" && sent().back() == 'K');

    /* Quadros invalidos: nada e gravado e o resto deles nao vira comando. */
    reset();
    good_app();
    send(0u, {'W'});
    send(1u, erase(6u, false));
    send(100u, program(E83_APP_BASE + 0x1000u, d8, false));
    Bytes evil = {'P'}; le(evil, E83_APP_BASE); le(evil, 4000u);
    const Bytes hidden = erase(6u);
    evil.insert(evil.end(), hidden.begin(), hidden.end());
    send(200u, evil);
    Bytes half = program(E83_APP_BASE + 0x1000u, d8); half.resize(12u);
    send(300u, half);
    send(3000u, {'J'});
    CHECK(e83_boot_run() != 0u && sent() == "KFFFFK" && programs == 0u && erases == 0u);

    /* PC some depois do 'W': com app valido, salta pela ociosidade; bytes desconhecidos nao contam. */
    reset();
    good_app();
    send(0u, {'W'});
    for (uint64_t t = 1000u; t < 60000u; t += 500u) { send(t, {'x'}); }
    CHECK(e83_boot_run() != 0u && now > ms(E83_BOOT_IDLE_MS) && now < ms(E83_BOOT_IDLE_MS + 500u));
    CHECK(max_gap < ms(100u));

    /* Sem app: fica no modo de atualizacao, sem precisar do 'W', e aceita a imagem muito depois. */
    reset();
    send(100000u, {'S', 'J'});
    for (uint32_t off = 0u; off < 1000u; off += 32u) {
        const uint32_t n = 1000u - off < 32u ? 1000u - off : 32u;
        send(100001u, program(E83_APP_BASE + off, Bytes(img.begin() + off, img.begin() + off + n)));
    }
    send(100002u, {'J'});
    CHECK(e83_boot_run() == E83_APP_BASE + 0x20u && sent().substr(0u, 2u) == "KF" && max_gap < ms(100u));

    /* O salto espera o TX e para o CAN antes. */
    reset();
    try { e83_boot_jump(0x41120u); } catch (const Jumped &j) { CHECK(j.entry == 0x41120u && stopped_before_jump && idle_after == 4u); }
    CHECK(stops == 1u);

    if (argc > 1) {
        reset();
        std::FILE *f = std::fopen(argv[1], "rb");
        CHECK(f != nullptr);
        if (f != nullptr) {
            const size_t n = std::fread(&flash[E83_APP_BASE], 1u, flash.size() - E83_APP_BASE, f);
            std::fclose(f);
            CHECK(n > 100000u && e83_boot_app_valid(&e));
            std::printf("test_bootloader: imagem de %zu B, entry 0x%08x\n", n, (unsigned)e);
            flash[E83_APP_BASE + n / 2u] ^= 0x10u;
            CHECK(!e83_boot_app_valid(&e));
        }
    }
    std::printf("test_bootloader: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
