/* Ver can_e83.h. */
#include "can_e83.h"

#include "clock.h"
#include "hal/can.h"

namespace {

static_assert(E83_CAN_BASE == 0xFFFC0000u || E83_CAN_BASE == 0xFFFC4000u,
              "so FlexCAN A e B (o C precisa do contorno da errata e1964)");

/* Registradores (RM Tabela 21-2). */
constexpr uint32_t kMcr = E83_CAN_BASE + 0x0000u;
constexpr uint32_t kCr = E83_CAN_BASE + 0x0004u;
constexpr uint32_t kTimer = E83_CAN_BASE + 0x0008u;
constexpr uint32_t kEsr = E83_CAN_BASE + 0x0020u;
constexpr uint32_t kImrh = E83_CAN_BASE + 0x0024u;
constexpr uint32_t kImrl = E83_CAN_BASE + 0x0028u;
constexpr uint32_t kIfrh = E83_CAN_BASE + 0x002Cu;
constexpr uint32_t kIfrl = E83_CAN_BASE + 0x0030u;
constexpr uint32_t mb_addr(uint32_t n) { return E83_CAN_BASE + 0x0080u + 16u * n; }
constexpr uint32_t rximr_addr(uint32_t n) { return E83_CAN_BASE + 0x0880u + 4u * n; }

constexpr uint32_t bit(uint32_t n) { return 1u << (31u - n); }   /* numeracao do RM: bit 0 = MSB */

/* MCR (RM Tabela 21-7). */
constexpr uint32_t kMcrMdis = bit(0), kMcrFrz = bit(1), kMcrHalt = bit(3), kMcrNotRdy = bit(4),
                   kMcrSoftRst = bit(6), kMcrFrzAck = bit(7), kMcrMdisAck = bit(11), kMcrSrxDis = bit(14),
                   kMcrMbfen = bit(15);
/* CR (RM Tabela 21-8). */
constexpr uint32_t kCrClkSrc = bit(18), kCrBoffRec = bit(25);
/* ESR (RM Tabela 21-12): FLTCONF (bits 26-27) = 1x e bus-off. */
constexpr uint32_t kEsrBusOff = bit(26), kEsrBoffInt = bit(29), kEsrErrInt = bit(30);

/* MB (RM Fig. 21-2, Tabelas 21-4 a 21-6): CODE 27:24, IDE 21, RTR 20, LENGTH 19:16, TIME STAMP 15:0. */
constexpr uint32_t kCodeShift = 24u;
constexpr uint32_t kCodeRxEmpty = 0x4u, kCodeRxOverrun = 0x6u, kCodeRxBusy = 0x1u;
constexpr uint32_t kCodeTxInactive = 0x8u, kCodeTxData = 0xCu;
constexpr uint32_t kCsIde = 1u << 21, kCsRtr = 1u << 20;

constexpr uint32_t kRxMbs = 32u;          /* MB0..31: flags em IFRL */
constexpr uint32_t kTxMb = 32u;           /* flag no bit 0 (LSB) do IFRH */
constexpr uint32_t kMbCount = kTxMb + 1u; /* MAXMB = kMbCount - 1 */

/* Bit timing (RM 21.4.5.4): CPI = clock do sistema, 16 tq = SYNC 1 + PROP 7 + PSEG1 4 + PSEG2 4, amostra em 75%,
 * RJW 4 (Tabela 21-18: TSEG1 11, TSEG2 4). */
constexpr uint32_t kBitRate = 500000u;
constexpr uint32_t kTq = 16u;
constexpr uint32_t kPresc = E83_FSYS_HZ / (kBitRate * kTq);
static_assert(E83_FSYS_HZ % (kBitRate * kTq) == 0u, "500 kbps nao sai exato deste clock de sistema");
static_assert(kPresc >= 1u && kPresc <= 256u, "PRESDIV fora da faixa");
static_assert(E83_FSYS_HZ >= 16u * kBitRate && E83_FSYS_HZ >= E83_XTAL_HZ, "restricoes do RM 21.4.5.5");
constexpr uint32_t kPropSeg = 6u, kPSeg1 = 3u, kPSeg2 = 3u, kRjw = 3u;   /* valores de registrador (n-1) */
static_assert(1u + (kPropSeg + 1u) + (kPSeg1 + 1u) + (kPSeg2 + 1u) == kTq, "soma dos segmentos");
constexpr uint32_t kCrValue = ((kPresc - 1u) << 24) | (kRjw << 22) | (kPSeg1 << 19) | (kPSeg2 << 16) | kCrClkSrc
                              | kCrBoffRec | kPropSeg;

/* SIU_PCR (RM Tabela 6-19): PA nos bits 4-5 (PA = 01 e CNTX/CNRX), SRC 12-13, WPE 14, WPS 15. */
constexpr uint32_t kSiuPcr = 0xC3F90040u;
constexpr uint16_t kPcrPaCan = 0x0400u;
constexpr uint16_t kPcrTx = kPcrPaCan | 0x000Cu;   /* slew maximo */
constexpr uint16_t kPcrRx = kPcrPaCan | 0x0003u;   /* pull-up: sem transceptor o RX fica recessivo */

/* Limite de toda espera de hardware, em leituras do registrador. O freeze so e concedido no fim do quadro em curso
 * (~270 us a 500 kbps); 200000 leituras passam disso com folga. */
constexpr uint32_t kSpin = 200000u;

#ifdef E83_HOST_TEST
inline uint32_t rd(uint32_t a) { return e83_test_can_rd(a); }
inline void wr(uint32_t a, uint32_t v) { e83_test_can_wr(a, v); }
inline void wr16(uint32_t a, uint16_t v) { e83_test_can_wr16(a, v); }
#else
inline uint32_t rd(uint32_t a) { return *reinterpret_cast<volatile uint32_t*>(a); }
inline void wr(uint32_t a, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(a) = v; }
inline void wr16(uint32_t a, uint16_t v) { *reinterpret_cast<volatile uint16_t*>(a) = v; }
#endif

bool wait_mcr(uint32_t mask, uint32_t want) {
    for (uint32_t n = 0u; n < kSpin; ++n) {
        if ((rd(kMcr) & mask) == want) { return true; }
    }
    return false;
}

bool g_clock_ok = false;
bool g_ready = false;
uint32_t g_init_faults = 0u;
uint32_t g_rx_lost = 0u;
uint32_t g_recoveries = 0u;

bool init_module() {
    /* CLK_SRC com o modulo desligado; depois habilita, soft reset e freeze (RM 21.5.1). */
    wr(kMcr, rd(kMcr) | kMcrMdis);
    if (!wait_mcr(kMcrMdisAck, kMcrMdisAck)) { return false; }
    wr(kCr, kCrValue);
    wr(kMcr, (rd(kMcr) & ~kMcrMdis) | kMcrFrz | kMcrHalt);
    if (!wait_mcr(kMcrMdisAck, 0u)) { return false; }
    wr(kMcr, rd(kMcr) | kMcrSoftRst);
    if (!wait_mcr(kMcrSoftRst, 0u)) { return false; }
    wr(kMcr, kMcrFrz | kMcrHalt | kMcrMbfen | kMcrSrxDis | (kMbCount - 1u));
    if (!wait_mcr(kMcrFrzAck, kMcrFrzAck)) { return false; }

    /* A RAM dos MBs e das mascaras nao e zerada por reset. */
    for (uint32_t i = 0u; i < kMbCount; ++i) {
        wr(mb_addr(i) + 0u, 0u);
        wr(mb_addr(i) + 4u, 0u);
        wr(mb_addr(i) + 8u, 0u);
        wr(mb_addr(i) + 12u, 0u);
        wr(rximr_addr(i), 0u);
    }
    for (uint32_t i = 0u; i < kRxMbs; ++i) { wr(mb_addr(i), kCodeRxEmpty << kCodeShift); }
    wr(mb_addr(kTxMb), kCodeTxInactive << kCodeShift);
    wr(kImrl, 0u);
    wr(kImrh, 0u);
    wr(kIfrl, 0xFFFFFFFFu);
    wr(kIfrh, 0xFFFFFFFFu);
    wr(kEsr, kEsrBoffInt | kEsrErrInt);

    /* Pads com o modulo em freeze (CNTX recessivo). */
    wr16(kSiuPcr + 2u * E83_CAN_PCR_TX, kPcrTx);
    wr16(kSiuPcr + 2u * E83_CAN_PCR_RX, kPcrRx);

    wr(kMcr, rd(kMcr) & ~kMcrHalt);
    if (!wait_mcr(kMcrFrzAck | kMcrNotRdy, 0u)) {
        wr(kMcr, rd(kMcr) | kMcrHalt);
        return false;
    }
    return true;
}

}  // namespace

extern "C" void e83_can_clock_ok(int ok) noexcept { g_clock_ok = ok != 0; }

namespace ems::hal {

void can0_init() noexcept {
    g_ready = false;
    if (E83_CAN_PADS_VERIFIED == 0 || !g_clock_ok || !init_module()) {
        ++g_init_faults;
        return;
    }
    g_ready = true;
}

uint32_t can0_get_init_faults() noexcept { return g_init_faults; }
uint32_t can0_get_rx_lost() noexcept { return g_rx_lost; }
uint32_t can0_get_recoveries() noexcept { return g_recoveries; }

bool can0_bus_off() noexcept {
    if (!g_ready) { return false; }
    if ((rd(kEsr) & kEsrBusOff) != 0u) { return true; }
    /* Fora de bus-off, rearma a recuperacao manual que o can0_recover liberou. */
    const uint32_t cr = rd(kCr);
    if ((cr & kCrBoffRec) == 0u) { wr(kCr, cr | kCrBoffRec); }
    return false;
}

bool can0_recover() noexcept {
    if (!can0_bus_off()) { return false; }
    wr(kCr, rd(kCr) & ~kCrBoffRec);   /* o controlador volta depois de 128 x 11 bits recessivos */
    ++g_recoveries;
    return true;
}

bool can0_tx(const CanFrame& frame) noexcept {
    if (!g_ready || (rd(kEsr) & kEsrBusOff) != 0u) { return false; }
    const uint32_t mb = mb_addr(kTxMb);
    if (((rd(mb) >> kCodeShift) & 0xFu) == kCodeTxData) { return false; }   /* anterior pendente */

    const uint32_t dlc = frame.dlc > 8u ? 8u : frame.dlc;
    uint32_t d[2] = {0u, 0u};
    for (uint32_t i = 0u; i < dlc; ++i) { d[i / 4u] |= static_cast<uint32_t>(frame.data[i]) << (24u - 8u * (i % 4u)); }

    wr(kIfrh, 1u << (kTxMb - 32u));
    wr(mb, kCodeTxInactive << kCodeShift);   /* RM 21.4.2: inativo, ID, dados, e so entao o codigo */
    wr(mb + 4u, (frame.id & 0x7FFu) << 18);
    wr(mb + 8u, d[0]);
    wr(mb + 12u, d[1]);
    wr(mb, (kCodeTxData << kCodeShift) | (dlc << 16));
    return true;
}

bool can0_rx_pop(CanFrame& out) noexcept {
    if (!g_ready) { return false; }
    const uint32_t flags = rd(kIfrl);
    if (flags == 0u) { return false; }

    /* O MB mais antigo: le os time stamps de todos os cheios e so depois o TIMER, para nenhuma idade ficar
     * "no futuro". Vale ate 65536 tempos de bit (131 ms) sem drenar. */
    uint16_t stamp[kRxMbs];
    uint32_t full = 0u;
    for (uint32_t i = 0u; i < kRxMbs; ++i) {
        if ((flags & (1u << i)) == 0u) { continue; }
        const uint32_t cs = rd(mb_addr(i));
        if (((cs >> kCodeShift) & kCodeRxBusy) != 0u) { continue; }   /* sendo escrito: fica para a proxima */
        stamp[i] = static_cast<uint16_t>(cs);
        full |= 1u << i;
    }
    const uint16_t now = static_cast<uint16_t>(rd(kTimer));   /* tambem destrava */
    if (full == 0u) { return false; }
    uint32_t best = 0u, best_age = 0u;
    bool found = false;
    for (uint32_t i = 0u; i < kRxMbs; ++i) {
        if ((full & (1u << i)) == 0u) { continue; }
        const uint32_t age = static_cast<uint16_t>(now - stamp[i]);
        if (!found || age > best_age) { best = i; best_age = age; found = true; }
    }

    const uint32_t mb = mb_addr(best);
    uint32_t cs = rd(mb);   /* trava o MB */
    for (uint32_t n = 0u; n < kSpin && ((cs >> kCodeShift) & kCodeRxBusy) != 0u; ++n) { cs = rd(mb); }
    if (((cs >> kCodeShift) & kCodeRxBusy) != 0u) { (void)rd(kTimer); return false; }
    const uint32_t idw = rd(mb + 4u);
    const uint32_t d0 = rd(mb + 8u);
    const uint32_t d1 = rd(mb + 12u);
    /* Flag limpa antes de destravar: um quadro que chegue depois liga a flag de novo. */
    wr(kIfrl, 1u << best);
    (void)rd(kTimer);
    if (((cs >> kCodeShift) & 0xFu) == kCodeRxOverrun) { ++g_rx_lost; }

    const bool ide = (cs & kCsIde) != 0u;
    out.extended = ide || (cs & kCsRtr) != 0u;   /* remoto sai como o do STM32: descartado pelos consumidores */
    out.id = ide ? (idw & 0x1FFFFFFFu) : ((idw >> 18) & 0x7FFu);
    const uint32_t dlc = (cs >> 16) & 0xFu;
    out.dlc = static_cast<uint8_t>(dlc > 8u ? 8u : dlc);
    for (uint32_t i = 0u; i < 4u; ++i) {
        out.data[i] = static_cast<uint8_t>(d0 >> (24u - 8u * i));
        out.data[4u + i] = static_cast<uint8_t>(d1 >> (24u - 8u * i));
    }
    return true;
}

}  // namespace ems::hal
