/* Teste de host do can_e83.cpp contra um modelo do FlexCAN2 (RM cap. 21): modos, fila de RX por MBs com trava,
 * OVERRUN, transmissao, bus-off. O modelo vem da mesma leitura do RM que o driver: um erro de leitura passaria
 * pelos dois. Com -DE83_CAN_PADS_VERIFIED=0 confere so o portao. */
#include <cstdio>
#include <cstring>

#include "can_e83.h"
#include "hal/can.h"

using ems::hal::CanFrame;

static int g_pass, g_fail;
#define CHECK(c) do { if (c) { ++g_pass; } else { ++g_fail; std::printf("FAIL linha %d: %s\n", __LINE__, #c); } } while (0)

namespace {
constexpr uint32_t B = E83_CAN_BASE;
uint32_t mcr, cr, esr, timer, ifrl, ifrh, imrl, imrh, mbs[64][4], rximr[64];
uint16_t pcr[256];
int locked = -1;
unsigned accesses, pcr_writes, violations;
bool stuck_freeze_exit;   /* o FRZACK nunca cai (barramento/clock mortos) */
bool cs_read[64];         /* C/S lido desde o ultimo quadro: destravado, o MB esta livre (RM 21.4.3.2, nota 1) */
int freeze_delay;         /* leituras do MCR ate o FRZACK: o freeze so vem no fim do quadro em curso */
int inject_on_mb = -1;    /* um quadro chega enquanto o driver le o C/S deste MB */
uint32_t inject_id;

void reset_model() {
    mcr = 0x5980000Fu;   /* reset: FRZ, HALT, NOTRDY, FRZACK */
    cr = esr = timer = ifrh = imrl = imrh = 0u;
    ifrl = 0u;
    std::memset(mbs, 0xA5, sizeof mbs);      /* RAM nao zerada */
    std::memset(rximr, 0xA5, sizeof rximr);
    std::memset(pcr, 0, sizeof pcr);
    locked = -1;
    accesses = pcr_writes = violations = 0u;
    stuck_freeze_exit = false;
    std::memset(cs_read, 0, sizeof cs_read);
    freeze_delay = 0;
    inject_on_mb = -1;
}
constexpr uint32_t MDIS = 1u << 31, FRZ = 1u << 30, HALT = 1u << 28, NOTRDY = 1u << 27, SOFTRST = 1u << 25,
                   FRZACK = 1u << 24, MDISACK = 1u << 20, MBFEN = 1u << 16;
bool frozen() { return (mcr & FRZACK) != 0u; }
void settle() {
    const bool was = (mcr & FRZACK) != 0u;
    mcr &= ~(FRZACK | NOTRDY | MDISACK);
    if (mcr & MDIS) { mcr |= MDISACK | NOTRDY; return; }
    if (((mcr & FRZ) && (mcr & HALT)) || stuck_freeze_exit) {
        if (was) { mcr |= FRZACK | NOTRDY; } else { freeze_delay = 3; }
    }
}
uint32_t code(int i) { return (mbs[i][0] >> 24) & 0xFu; }

/* Um quadro chega no barramento: fila do RM 21.4.3.2 (primeiro MB livre; sem livre, sobrescreve o ultimo). */
[[maybe_unused]] void bus_rx(uint32_t id, uint8_t dlc, const uint8_t* data, bool ide = false, bool rtr = false) {
    if (ide || rtr) { timer += 100u; return; }   /* IDE sempre comparado; remoto nao e guardado */
    timer = (timer + 100u) & 0xFFFFu;
    if (mcr & (NOTRDY | MDIS)) { return; }
    int dst = -1, last = -1;
    for (int i = 0; i < 64 && i <= static_cast<int>(mcr & 0x3Fu); ++i) {
        const uint32_t c = code(i);
        if (c != 0x4u && c != 0x2u && c != 0x6u) { continue; }
        if (rximr[i] != 0u) { ++violations; }
        last = i;
        const bool free_mb = i != locked && (c == 0x4u || cs_read[i]);
        if (free_mb) { dst = i; break; }
    }
    uint32_t newcode = 0x2u;
    if (dst < 0) {
        if (last < 0 || last == locked) { return; }
        dst = last;
        newcode = 0x6u;
    }
    cs_read[dst] = false;
    mbs[dst][0] = (newcode << 24) | (uint32_t(dlc) << 16) | timer;
    mbs[dst][1] = id << 18;
    uint32_t w[2] = {0, 0};
    for (int i = 0; i < 8; ++i) { w[i / 4] |= uint32_t(data[i]) << (24 - 8 * (i % 4)); }
    mbs[dst][2] = w[0];
    mbs[dst][3] = w[1];
    ifrl |= 1u << dst;
}
[[maybe_unused]] bool tx_pending() { return code(32) == 0xCu; }
[[maybe_unused]] void tx_done() { mbs[32][0] = (mbs[32][0] & ~0x0F000000u) | 0x08000000u; ifrh |= 1u; }
}  // namespace

uint32_t e83_test_can_rd(uint32_t a) {
    ++accesses;
    if (a == B + 0x00u) {
        if (freeze_delay > 0 && --freeze_delay == 0) { mcr |= FRZACK | NOTRDY; }
        return mcr;
    }
    if (a == B + 0x04u) { return cr; }
    if (a == B + 0x08u) { locked = -1; return timer; }
    if (a == B + 0x20u) { return esr; }
    if (a == B + 0x30u) { return ifrl; }
    if (a >= B + 0x80u && a < B + 0x480u) {
        const uint32_t i = (a - B - 0x80u) / 16u, w = (a % 16u) / 4u;
        if (w == 0u && code(int(i)) != 0u && code(int(i)) < 0x8u) {
            locked = int(i);
            cs_read[i] = true;
            if (inject_on_mb == int(i)) {
                const uint8_t z[8] = {0};
                inject_on_mb = -1;
                bus_rx(inject_id, 1u, z);
            }
        }
        return mbs[i][w];
    }
    ++violations;
    return 0u;
}

void e83_test_can_wr(uint32_t a, uint32_t v) {
    ++accesses;
    if (a == B + 0x00u) {
        if (v & SOFTRST) {
            if (!frozen()) { ++violations; }
            mcr = (mcr & MDIS) | 0x5980000Fu;
            ifrl = ifrh = 0u;
        } else {
            if (((v ^ mcr) & (MBFEN | 0x3Fu)) && !frozen()) { ++violations; }
            const uint32_t ro = FRZACK | NOTRDY | MDISACK;
            mcr = (v & ~ro) | (mcr & ro);
        }
        settle();
    } else if (a == B + 0x04u) {
        const uint32_t clk = 1u << 13;
        if (((v ^ cr) & clk) && !(frozen() && (mcr & HALT))) { ++violations; }   /* errata e2424 */
        cr = v;
    } else if (a == B + 0x20u) { esr &= ~(v & 0x6u); }
    else if (a == B + 0x24u) { imrh = v; }
    else if (a == B + 0x28u) { imrl = v; }
    else if (a == B + 0x2Cu) { ifrh &= ~v; }
    else if (a == B + 0x30u) { ifrl &= ~v; }
    else if (a >= B + 0x80u && a < B + 0x480u) {
        if (mcr & MDIS) { ++violations; }
        mbs[(a - B - 0x80u) / 16u][(a % 16u) / 4u] = v;
    } else if (a >= B + 0x880u && a < B + 0x980u) {
        if (!frozen() || !(mcr & MBFEN)) { ++violations; return; }
        rximr[(a - B - 0x880u) / 4u] = v;
    } else { ++violations; }
}

void e83_test_can_wr16(uint32_t a, uint16_t v) {
    ++accesses;
    ++pcr_writes;
    if (!frozen()) { ++violations; }
    pcr[(a - 0xC3F90040u) / 2u] = v;
}

int main() {
    using namespace ems::hal;
    const uint8_t d[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CanFrame f = {};
    f.id = 0x708u;
    f.dlc = 8u;
    std::memcpy(f.data, d, 8);
    CanFrame r = {};

#if !E83_CAN_PADS_VERIFIED
    reset_model();
    e83_can_clock_ok(1);
    can0_init();
    CHECK(can0_get_init_faults() == 1u);
    CHECK(!can0_tx(f));
    CHECK(!can0_rx_pop(r));
    CHECK(!can0_bus_off());
    CHECK(!can0_recover());
    CHECK(accesses == 0u);
#else
    /* Sem clock: nada e tocado. */
    reset_model();
    e83_can_clock_ok(0);
    can0_init();
    CHECK(can0_get_init_faults() == 1u && accesses == 0u && !can0_tx(f));

    /* Barramento que nao sai de freeze: init falha em tempo finito. */
    reset_model();
    stuck_freeze_exit = true;
    e83_can_clock_ok(1);
    can0_init();
    CHECK(can0_get_init_faults() == 2u);
    CHECK(!can0_tx(f) && !can0_rx_pop(r));
    CHECK((mcr & HALT) != 0u);

    reset_model();
    can0_init();
    CHECK(can0_get_init_faults() == 2u);
    CHECK(violations == 0u);
    CHECK((mcr & (MDIS | HALT | NOTRDY | FRZACK)) == 0u);
    CHECK((mcr & MBFEN) && (mcr & (1u << 17)) && (mcr & 0x3Fu) == 32u);
    /* 80 MHz / (9+1) / 16 = 500 kbps; RJW 3, PSEG1 3, PSEG2 3, CLK_SRC, BOFFREC, PROPSEG 6. */
    CHECK(cr == ((9u << 24) | (3u << 22) | (3u << 19) | (3u << 16) | 0x2000u | 0x40u | 6u));
    CHECK(pcr[83] == 0x040Cu && pcr[84] == 0x0503u && pcr_writes == 2u);
    for (int i = 0; i < 32; ++i) { CHECK(code(i) == 0x4u && rximr[i] == 0u); }
    CHECK(code(32) == 0x8u);
    CHECK(!can0_rx_pop(r));

    /* TX: um por vez, dados big-endian no MB. */
    CHECK(can0_tx(f));
    CHECK(tx_pending() && mbs[32][1] == (0x708u << 18) && mbs[32][2] == 0x01020304u && mbs[32][3] == 0x05060708u);
    CHECK(((mbs[32][0] >> 16) & 0x3Fu) == 8u);   /* DLC 8, sem SRR/IDE/RTR */
    CHECK(!can0_tx(f));
    tx_done();
    f.dlc = 3u;
    CHECK(can0_tx(f) && mbs[32][2] == 0x01020300u && mbs[32][3] == 0u && ((mbs[32][0] >> 16) & 0xFu) == 3u);
    tx_done();

    /* RX: decodificacao. */
    bus_rx(0x180u, 3u, d);
    CHECK(can0_rx_pop(r) && r.id == 0x180u && r.dlc == 3u && !r.extended && std::memcmp(r.data, d, 8) == 0);
    CHECK(!can0_rx_pop(r) && locked == -1);
    bus_rx(0x18DAF110u, 8u, d, true);
    bus_rx(0x700u, 8u, d, false, true);
    CHECK(!can0_rx_pop(r));

    /* Ordem de chegada com MBs reaproveitados (o numero do MB deixa de indicar a ordem). */
    bus_rx(1u, 1u, d);
    bus_rx(2u, 1u, d);
    bus_rx(3u, 1u, d);
    CHECK(can0_rx_pop(r) && r.id == 1u);
    bus_rx(4u, 1u, d);   /* cai no MB0: o lote ja foi lido */
    CHECK(can0_rx_pop(r) && r.id == 2u);
    bus_rx(5u, 1u, d);
    CHECK(can0_rx_pop(r) && r.id == 3u);
    CHECK(can0_rx_pop(r) && r.id == 4u);
    CHECK(can0_rx_pop(r) && r.id == 5u);

    /* Um quadro chega enquanto o lote e lido: nada se perde e a ordem se mantem. */
    for (uint32_t id = 20u; id < 23u; ++id) { bus_rx(id, 1u, d); }
    inject_on_mb = 2;
    inject_id = 23u;
    for (uint32_t id = 20u; id < 24u; ++id) { CHECK(can0_rx_pop(r) && r.id == id); }
    CHECK(!can0_rx_pop(r) && can0_get_rx_lost() == 0u);

    /* Volta do TIMER de 16 bits. */
    timer = 0xFFFFu - 250u;
    for (uint32_t id = 10u; id < 15u; ++id) { bus_rx(id, 1u, d); }
    for (uint32_t id = 10u; id < 15u; ++id) { CHECK(can0_rx_pop(r) && r.id == id); }

    /* Fila cheia: 32 guardados; o 33o sobrescreve o ultimo MB e conta uma perda. */
    CHECK(can0_get_rx_lost() == 0u);
    for (uint32_t id = 100u; id < 133u; ++id) { bus_rx(id, 1u, d); }
    unsigned n = 0u;
    uint32_t last = 0u;
    while (can0_rx_pop(r)) { last = r.id; ++n; }
    CHECK(n == 32u && last == 132u && can0_get_rx_lost() == 1u);
    bus_rx(200u, 1u, d);
    CHECK(can0_rx_pop(r) && r.id == 200u && can0_get_rx_lost() == 1u);

    /* Bus-off: nao recupera sozinho; recover libera BOFFREC e o bus_off() rearma na volta. */
    CHECK(!can0_bus_off() && !can0_recover() && can0_get_recoveries() == 0u);
    esr = 0x20u;
    CHECK(can0_bus_off() && !can0_tx(f) && (cr & 0x40u));
    CHECK(can0_recover() && !(cr & 0x40u) && can0_get_recoveries() == 1u);
    CHECK(can0_bus_off() && !(cr & 0x40u));
    esr = 0x10u;   /* error passive nao e bus-off */
    CHECK(!can0_bus_off() && (cr & 0x40u));
    CHECK(can0_tx(f));
    mbs[32][0] |= 1u << 24;   /* pendente lido como 0xD (BUSY num MB de TX) */
    CHECK(!can0_tx(f));
    tx_done();

    /* Init de novo com o modulo rodando e um lote pela metade (o boot chama duas vezes). */
    bus_rx(300u, 1u, d);
    bus_rx(301u, 1u, d);
    CHECK(can0_rx_pop(r) && r.id == 300u);
    can0_init();
    CHECK(!can0_rx_pop(r) && can0_get_init_faults() == 2u);
    bus_rx(302u, 1u, d);
    CHECK(can0_rx_pop(r) && r.id == 302u);

    /* Parada antes do salto do bootloader: congela, nao toca mais no modulo, e o init religa. */
    CHECK(e83_can_tx_idle() && can0_tx(f) && !e83_can_tx_idle());
    tx_done();
    CHECK(e83_can_tx_idle() && e83_can_stop());
    CHECK(frozen() && (mcr & HALT));
    CHECK(!can0_tx(f) && !can0_rx_pop(r) && e83_can_tx_idle());
    const unsigned before = accesses;
    CHECK(e83_can_stop() && accesses == before);
    can0_init();
    CHECK(can0_get_init_faults() == 2u && !frozen() && can0_tx(f));
    CHECK(violations == 0u);
#endif
    std::printf("test_can_e83%s: %d PASS, %d FAIL\n", E83_CAN_PADS_VERIFIED ? "" : " (portao desligado)", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
