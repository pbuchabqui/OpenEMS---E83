/* Teste de host do boot_can_stream.cpp: empacotamento/desempacotamento de bytes em quadros CAN de 8 B, filtro
 * de ID e kick do quadro parcial. NAO usa o can_e83.cpp de verdade (isso ja e testado em test_can_e83.cpp): aqui
 * entra um FALSO ems::hal::can0_* so com uma fila de quadros TX/RX em memoria, para isolar so a logica desta
 * camada (a mesma ideia de "testar uma camada de cada vez" do resto do projeto). */
#include <cstdio>
#include <cstring>
#include <vector>

#include "boot_can_stream.h"
#include "boot_proto.h"
#include "hal/can.h"
#include "timebase.h"
#include "watchdog.h"

using ems::hal::CanFrame;

static int g_pass, g_fail;
#define CHECK(c, msg) do { if (c) { ++g_pass; } else { ++g_fail; std::printf("FALHA linha %d: %s\n", __LINE__, msg); } } while (0)

namespace {
std::vector<CanFrame> g_rx_in;    /* quadros "do barramento", na ordem em que chegam */
uint32_t g_rx_i;
std::vector<CanFrame> g_tx_out;   /* quadros que o driver mandaria */
bool g_tx_busy;                   /* modela 1 unico MB de TX: recusa enquanto ocupado (can_e83.cpp real) */
bool g_bus_off;
unsigned g_recovers, g_kicks;
uint64_t g_now;

void reset_model()
{
    g_rx_in.clear();
    g_rx_i = 0u;
    g_tx_out.clear();
    g_tx_busy = g_bus_off = false;
    g_recovers = g_kicks = 0u;
}
}  // namespace

namespace ems::hal {
void can0_init() noexcept {}
bool can0_tx(const CanFrame &f) noexcept
{
    if (g_tx_busy) { return false; }
    g_tx_out.push_back(f);
    return true;
}
bool can0_rx_pop(CanFrame &out) noexcept
{
    if (g_rx_i >= g_rx_in.size()) { return false; }
    out = g_rx_in[g_rx_i++];
    return true;
}
bool can0_bus_off() noexcept { return g_bus_off; }
bool can0_recover() noexcept { ++g_recovers; return true; }
}  // namespace ems::hal
extern "C" uint64_t e83_tb_read(void) { return g_now += 800u; }   /* 10 us por leitura */
extern "C" void e83_wdt_kick(void) { ++g_kicks; }

static CanFrame frame(uint32_t id, std::initializer_list<uint8_t> data, bool extended = false)
{
    CanFrame f{};
    f.id = id;
    f.extended = extended;
    f.dlc = static_cast<uint8_t>(data.size());
    uint32_t i = 0u;
    for (uint8_t b : data) { f.data[i++] = b; }
    return f;
}

static void test_rx_um_quadro(void)
{
    reset_model();
    e83_bootcan_init();
    g_rx_in.push_back(frame(E83_BOOTCAN_CMD_ID, {1, 2, 3}));
    uint8_t b;
    CHECK(e83_bootcan_rx_pop(&b) && b == 1u, "primeiro byte do quadro");
    CHECK(e83_bootcan_rx_pop(&b) && b == 2u, "segundo byte do quadro");
    CHECK(e83_bootcan_rx_pop(&b) && b == 3u, "terceiro byte do quadro");
    CHECK(!e83_bootcan_rx_pop(&b), "sem mais quadros: nao ha byte");
}

static void test_rx_varios_quadros_em_sequencia(void)
{
    reset_model();
    e83_bootcan_init();
    g_rx_in.push_back(frame(E83_BOOTCAN_CMD_ID, {1, 2}));
    g_rx_in.push_back(frame(E83_BOOTCAN_CMD_ID, {3, 4, 5}));
    uint8_t b;
    uint8_t out[5];
    for (int i = 0; i < 5; ++i) { CHECK(e83_bootcan_rx_pop(&b), "byte esperado"); out[i] = b; }
    CHECK(std::memcmp(out, "\x01\x02\x03\x04\x05", 5) == 0, "bytes concatenados na ordem dos quadros");
}

static void test_rx_ignora_id_diferente(void)
{
    reset_model();
    e83_bootcan_init();
    g_rx_in.push_back(frame(E83_BOOTCAN_CMD_ID + 1u, {9, 9}));   /* trafego de outro modulo: nao e deste protocolo */
    g_rx_in.push_back(frame(E83_BOOTCAN_CMD_ID, {7}));
    uint8_t b;
    CHECK(e83_bootcan_rx_pop(&b) && b == 7u, "pula o quadro de ID errado e entrega o certo");
}

static void test_rx_ignora_extended(void)
{
    reset_model();
    e83_bootcan_init();
    g_rx_in.push_back(frame(E83_BOOTCAN_CMD_ID, {9}, true));   /* ID estendido: can_e83.cpp real nunca entrega isto,
                                                                   mas a defesa aqui e so em profundidade */
    g_rx_in.push_back(frame(E83_BOOTCAN_CMD_ID, {5}));
    uint8_t b;
    CHECK(e83_bootcan_rx_pop(&b) && b == 5u, "pula o quadro estendido e entrega o padrao");
}

static void test_tx_junta_8_e_manda_sozinho(void)
{
    reset_model();
    e83_bootcan_init();
    for (uint8_t i = 0u; i < 8u; ++i) { e83_bootcan_tx_push(i); }
    CHECK(g_tx_out.size() == 1u, "8 bytes empilhados mandam 1 quadro sozinho, sem precisar de kick");
    CHECK(g_tx_out[0].id == E83_BOOTCAN_RSP_ID, "ID de resposta");
    CHECK(g_tx_out[0].dlc == 8u, "DLC 8");
    for (uint8_t i = 0u; i < 8u; ++i) { CHECK(g_tx_out[0].data[i] == i, "byte na posicao certa"); }
}

static void test_tx_kick_manda_parcial(void)
{
    reset_model();
    e83_bootcan_init();
    e83_bootcan_tx_push('K');
    CHECK(g_tx_out.empty(), "1 byte sozinho nao manda sem kick");
    e83_bootcan_tx_kick();
    CHECK(g_tx_out.size() == 1u && g_tx_out[0].dlc == 1u && g_tx_out[0].data[0] == 'K', "kick manda DLC=1");
    e83_bootcan_tx_kick();
    CHECK(g_tx_out.size() == 1u, "kick sem nada pendente nao manda quadro vazio");
}

static void test_tx_mb_ocupado_desiste(void)
{
    reset_model();
    e83_bootcan_init();
    g_tx_busy = true;
    const uint64_t t0 = g_now;
    for (uint8_t i = 0u; i < 8u; ++i) { e83_bootcan_tx_push(i); }
    CHECK(g_tx_out.empty() && g_kicks > 0u, "MB preso: desiste do quadro, com kick na espera");
    CHECK(g_now - t0 < 150ull * E83_TB_PER_MS, "espera limitada");
    g_tx_busy = false;
    e83_bootcan_tx_push('K');
    e83_bootcan_tx_kick();
    CHECK(g_tx_out.size() == 1u && g_tx_out[0].dlc == 1u && g_tx_out[0].data[0] == 'K', "o proximo quadro sai limpo");
}

static void test_bus_off_recupera(void)
{
    reset_model();
    e83_bootcan_init();
    e83_bootcan_service();
    CHECK(g_recovers == 0u, "barramento bom: nada a recuperar");
    g_bus_off = true;
    for (int i = 0; i < 10; ++i) { e83_bootcan_service(); }
    CHECK(g_recovers == 1u, "um pedido por vez");
    g_now += 100ull * E83_TB_PER_MS;
    e83_bootcan_service();
    CHECK(g_recovers == 2u, "tenta de novo depois de 100 ms");
    g_bus_off = false;
    e83_bootcan_service();
    g_bus_off = true;
    e83_bootcan_service();
    CHECK(g_recovers == 3u, "novo bus-off recupera na hora");
}

int main(void)
{
    test_rx_um_quadro();
    test_rx_varios_quadros_em_sequencia();
    test_rx_ignora_id_diferente();
    test_rx_ignora_extended();
    test_tx_junta_8_e_manda_sozinho();
    test_tx_kick_manda_parcial();
    test_tx_mb_ocupado_desiste();
    test_bus_off_recupera();
    if (g_fail == 0) { std::printf("test_boot_can_stream: OK\n"); return 0; }
    std::printf("test_boot_can_stream: %d falha(s)\n", g_fail);
    return 1;
}
