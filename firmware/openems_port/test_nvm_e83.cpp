// Teste de host do contrato de NVM do OpenEMS na E83 (nvm_e83.cpp) sobre o log (nvm_log.cpp) e uma Flash falsa
// com blocos de 64 KB (programa so em doubleword apagado, apagamento em varios polls, nada de ler apagando).
// Confere a semantica do hal/stm32h562/flash.cpp que o resto do OpenEMS espera: shadows e dirty, limite de 60 s
// do flush, pedido imediato, ETB/DTC no registro adaptativo, paginas de calibracao (com leitura de prefixo), e a
// compactacao do log rodando pelo caminho de flush do main.
#include <cstdio>
#include <cstring>

#include "hal/flash.h"
#include "nvm_layout.h"
#include "nvm_log.h"

void e83_nvm_test_reboot() noexcept;
const e83::nvm::Log& e83_nvm_test_log() noexcept;

namespace {

constexpr uint32_t kN = 2u * E83_NVM_BLOCK_SIZE;
uint8_t g_mem[kN];
uint8_t g_st[kN / 8];   // 0 apagado, 1 programado
int g_erase_blk = -1, g_polls = 0;
unsigned g_viol = 0, g_erases = 0, g_etb_shutdowns = 0;
bool g_erase_enabled = true;

}  // namespace

extern "C" void etb_driver_shutdown(void) { ++g_etb_shutdowns; }

extern "C" bool e83_nvm_port_read(uint32_t off, void* dst, uint32_t len) noexcept {
    if (g_erase_blk >= 0) { ++g_viol; return false; }
    if (off % 8 || len % 8 || off + len > kN) { ++g_viol; return false; }
    std::memcpy(dst, g_mem + off, len);
    return true;
}
extern "C" bool e83_nvm_port_program(uint32_t off, const void* src, uint32_t len) noexcept {
    if (g_erase_blk >= 0 || off % 8 || len % 8 || len == 0 || len > 32 || off / 32 != (off + len - 1) / 32) {
        ++g_viol; return false;
    }
    for (uint32_t d = off / 8; d < (off + len) / 8; ++d) { if (g_st[d]) { ++g_viol; return false; } g_st[d] = 1; }
    for (uint32_t i = 0; i < len; ++i) { g_mem[off + i] &= static_cast<const uint8_t*>(src)[i]; }
    return true;
}
extern "C" bool e83_nvm_port_erase_enabled() noexcept { return g_erase_enabled; }
extern "C" bool e83_nvm_port_erase_start(uint8_t blk) noexcept {
    if (!g_erase_enabled) { return false; }
    if (g_erase_blk >= 0 || blk > 1) { ++g_viol; return false; }
    g_erase_blk = blk; g_polls = 4; ++g_erases;
    return true;
}
extern "C" int8_t e83_nvm_port_erase_poll() noexcept {
    if (g_erase_blk < 0) { return -1; }
    if (--g_polls > 0) { return 0; }
    std::memset(g_mem + g_erase_blk * E83_NVM_BLOCK_SIZE, 0xFF, E83_NVM_BLOCK_SIZE);
    std::memset(g_st + g_erase_blk * E83_NVM_BLOCK_SIZE / 8, 0, E83_NVM_BLOCK_SIZE / 8);
    g_erase_blk = -1;
    return 1;
}

namespace {

using namespace ems::hal;

int g_fail = 0, g_pass = 0;
#define CHECK(c, ...)                                                                                          \
    do {                                                                                                       \
        if (c) { ++g_pass; } else { ++g_fail; std::printf("FALHA %s:%d: ", __FILE__, __LINE__);                \
                                    std::printf(__VA_ARGS__); std::printf("\n"); }                              \
    } while (0)

// O trecho de flush do laco do main_e83.cpp (500 ms + pendente), com o motor parado ou girando.
struct MainFlush {
    bool pending = false;
    uint32_t now = 1000u;
    void tick(bool engine_still, int loops) {
        for (int i = 0; i < loops; ++i) {
            now += 1u;
            nvm_set_now_ms(now);
            if (now % 500u == 0u && engine_still && nvm_adaptive_maps_dirty()) { pending = true; }
            if (pending && (engine_still || nvm_adaptive_flush_active())) { pending = !nvm_flush_adaptive_maps(); }
        }
    }
};

void wipe() {
    std::memset(g_mem, 0xFF, sizeof g_mem);
    std::memset(g_st, 0, sizeof g_st);
    g_erase_blk = -1;
    e83_nvm_test_reboot();
}

}  // namespace

int main() {
    // 1. Flash virgem: mapas zerados e sujos; o flush grava; religar devolve os valores.
    wipe();
    CHECK(nvm_load_adaptive_maps(), "carrega na Flash virgem");
    CHECK(nvm_adaptive_maps_dirty(), "virgem: sujo para regravar");
    CHECK(nvm_write_ltft(3, 4, -7) && nvm_write_knock(1, 2, 15) && nvm_write_ltft_add(5, 6, 9), "escreve shadows");
    CHECK(!nvm_write_ltft(kNvmLtftDim, 0, 1) && nvm_read_ltft(kNvmLtftDim, 0) == 0, "indice fora");
    MainFlush mf;
    mf.tick(true, 1200);
    CHECK(!nvm_adaptive_maps_dirty() && !mf.pending, "flush com o motor parado limpa o sujo");
    e83_nvm_test_reboot();
    CHECK(nvm_load_adaptive_maps() && !nvm_adaptive_maps_dirty(), "religado: registro valido");
    CHECK(nvm_read_ltft(3, 4) == -7 && nvm_read_knock(1, 2) == 15 && nvm_read_ltft_add(5, 6) == 9, "valores voltam");

    // 2. Motor girando: nada e gravado; limite de 60 s e pedido imediato.
    MainFlush m2;
    m2.now = 100000u;
    nvm_write_ltft(0, 0, 1);
    m2.tick(false, 3000);
    CHECK(nvm_adaptive_maps_dirty(), "girando: continua sujo");
    m2.tick(true, 1000);
    CHECK(!nvm_adaptive_maps_dirty(), "parado: grava");
    nvm_write_ltft(0, 0, 2);
    m2.tick(true, 5000);
    CHECK(nvm_adaptive_maps_dirty(), "dentro de 60 s: adia");
    nvm_request_adaptive_flush_now();
    m2.tick(true, 1000);
    CHECK(!nvm_adaptive_maps_dirty(), "pedido imediato grava antes dos 60 s");
    nvm_write_ltft(0, 0, 3);
    m2.tick(true, 60000);
    CHECK(!nvm_adaptive_maps_dirty(), "depois de 60 s grava");

    // 3. ETB e DTC: shadow, registro adaptativo, religar.
    EtbCalRecord ec{};
    ec.tps1_min = 100; ec.tps1_max = 900; ec.tps2_min = 110; ec.tps2_max = 910;
    CHECK(nvm_save_etb_cal(&ec), "salva ETB");
    NvmDtcRecord dt{};
    dt.count = 2; dt.code[0] = 0x0101; dt.code[1] = 0x0335;
    CHECK(nvm_save_dtc(&dt), "salva DTC");
    dt.count = kNvmDtcMaxCodes + 1;
    CHECK(!nvm_save_dtc(&dt), "DTC com count invalido");
    m2.tick(true, 1000);   // ETB pede flush imediato
    CHECK(!nvm_adaptive_maps_dirty(), "ETB/DTC gravados");
    e83_nvm_test_reboot();
    CHECK(nvm_load_adaptive_maps(), "religa");
    EtbCalRecord eo{};
    NvmDtcRecord dto{};
    CHECK(nvm_load_etb_cal(&eo) && eo.tps1_max == 900 && eo.tps2_min == 110, "ETB volta");
    CHECK(nvm_load_dtc(&dto) && dto.count == 2 && dto.code[1] == 0x0335, "DTC volta");
    CHECK(nvm_read_ltft(0, 0) == 3, "LTFT do ultimo flush");

    // 4. Paginas de calibracao: tamanhos do OpenEMS, prefixo da pagina 0, pagina ausente.
    static const uint16_t sizes[11] = {512, 400, 400, 800, 256, 116, 32, 80, 112, 80, 544};
    uint8_t buf[800], back[800];
    for (uint8_t p = 0; p < 11; ++p) {
        std::memset(buf, 0x30 + p, sizes[p]);
        CHECK(nvm_save_calibration(p, buf, sizes[p]), "salva pagina %u", p);
    }
    CHECK(g_etb_shutdowns == 11u, "ETB desligado em cada gravacao (%u)", g_etb_shutdowns);
    CHECK(!nvm_save_calibration(11, buf, 8) && !nvm_save_calibration(0, nullptr, 8), "argumentos ruins");
    e83_nvm_test_reboot();
    for (uint8_t p = 0; p < 11; ++p) {
        std::memset(buf, 0x30 + p, sizes[p]);
        CHECK(nvm_load_calibration(p, back, sizes[p]) && std::memcmp(back, buf, sizes[p]) == 0, "le pagina %u", p);
    }
    CHECK(nvm_load_calibration(0, back, 17) && back[16] == 0x30, "prefixo da pagina 0");
    CHECK(!nvm_load_calibration(6, back, 33), "pedir mais que o gravado falha");
    wipe();
    CHECK(!nvm_load_calibration(3, back, 800), "pagina nunca gravada falha");

    // 5. Muitas gravacoes de calibracao com o motor girando: a reserva segura; a compactacao espera o motor parar,
    //    roda pelo flush do main e nao perde nada.
    wipe();
    nvm_load_adaptive_maps();
    MainFlush m5;
    m5.tick(true, 1000);
    const unsigned erases0 = g_erases;
    int saved = 0;
    for (int n = 0; n < 200; ++n) {
        const uint8_t p = static_cast<uint8_t>(n % 11);
        std::memset(buf, n, sizes[p]);
        if (!nvm_save_calibration(p, buf, sizes[p])) { break; }
        ++saved;
        m5.tick(false, 10);
    }
    CHECK(saved >= 70, "girando: %d gravacoes antes de faltar espaco", saved);
    CHECK(g_erases == erases0, "girando: nenhum apagamento");
    CHECK(nvm_adaptive_maps_dirty(), "log pede servico pelo sujo");
    m5.tick(true, 2000);
    CHECK(g_erases == erases0 + 1u && !e83_nvm_test_log().needs_service(), "parado: compacta (%u apagamentos)",
          g_erases - erases0);
    CHECK(!nvm_adaptive_flush_active(), "compactacao terminou");
    for (uint8_t p = 0; p < 11; ++p) {
        int last = -1;
        for (int n = 0; n < saved; ++n) { if (n % 11 == p) { last = n; } }
        std::memset(buf, last, sizes[p]);
        CHECK(nvm_load_calibration(p, back, sizes[p]) && std::memcmp(back, buf, sizes[p]) == 0,
              "pagina %u depois da compactacao", p);
    }

    // 6. Compactacao comecada com o motor parado termina mesmo se o motor girar; gravar no meio falha.
    for (int n = 0; n < 200 && !e83_nvm_test_log().needs_service(); ++n) {
        std::memset(buf, 0x77, 800);
        buf[0] = static_cast<uint8_t>(n);
        nvm_save_calibration(3, buf, 800);
    }
    CHECK(e83_nvm_test_log().needs_service(), "abaixo da reserva");
    MainFlush m6;
    m6.now = 499u;
    m6.tick(true, 2);      // 500 ms com o motor parado: pendente, comeca a apagar
    CHECK(nvm_adaptive_flush_active(), "apagando");
    const unsigned sd = g_etb_shutdowns;
    CHECK(!nvm_save_calibration(1, buf, 400), "gravar durante a compactacao falha");
    CHECK(g_etb_shutdowns == sd, "falha sem desligar o ETB a toa");
    m6.tick(false, 50);    // motor pegou: a compactacao termina
    CHECK(!nvm_adaptive_flush_active() && !e83_nvm_test_log().needs_service(), "termina com o motor girando");
    CHECK(nvm_save_calibration(1, buf, 400), "grava depois");

    // 6b. L4/L5 com conteudo estranho (dados da GM) e apagamento desligado (portao): defaults, nada gravado, e o
    //     sujo deixa de ser anunciado depois de uma tentativa (o rele do pos-funcionamento nao fica preso).
    std::memset(g_mem, 0x5C, sizeof g_mem);
    std::memset(g_st, 1, sizeof g_st);
    g_erase_blk = -1;
    g_erase_enabled = false;
    e83_nvm_test_reboot();
    const unsigned e6 = g_erases;
    CHECK(!nvm_load_calibration(0, back, 512), "sem registro: pagina 0 nao carrega");
    CHECK(nvm_load_adaptive_maps() && nvm_read_ltft(0, 0) == 0, "mapas zerados");
    CHECK(nvm_adaptive_maps_dirty(), "sujo antes de tentar");
    MainFlush m7;
    m7.tick(true, 1100);
    CHECK(!nvm_adaptive_maps_dirty() && !m7.pending, "sem como gravar: desiste e para de anunciar");
    CHECK(!nvm_save_calibration(2, buf, 400), "gravar calibracao falha");
    CHECK(g_erases == e6, "portao desligado: nenhum apagamento");
    nvm_write_ltft(1, 1, 5);
    CHECK(nvm_adaptive_maps_dirty(), "mudanca nova volta a anunciar");
    m7.tick(true, 1000);
    CHECK(!nvm_adaptive_maps_dirty(), "e desiste de novo");
    // Portao ligado (outro build, depois da bancada): formata pela compactacao e grava.
    g_erase_enabled = true;
    nvm_write_ltft(1, 1, 6);
    m7.tick(true, 3000);
    CHECK(g_erases == e6 + 1u && !nvm_adaptive_maps_dirty(), "com o portao: compacta e grava");
    e83_nvm_test_reboot();
    CHECK(nvm_load_adaptive_maps() && nvm_read_ltft(1, 1) == 6, "valor volta depois de religar");

    // 7. Operacao sacrificial do STM32 nao roda.
    nvm_boot_first_op(true);
    CHECK(nvm_boot_first_op_diag().ran == 0u, "nvm_boot_first_op nao roda");

    CHECK(g_viol == 0, "violacoes da Flash falsa: %u", g_viol);
    std::printf("test_nvm_e83: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
