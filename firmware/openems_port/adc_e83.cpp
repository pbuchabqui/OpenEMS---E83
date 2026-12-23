// Ver adc_e83.h.
#include "hal/adc.h"
#include "hal/critical_section.h"

#include "adc_e83.h"
#include "clock.h"
#include "timebase.h"

namespace {

constexpr uint32_t kBase = 0xFFF80000u;
constexpr uint32_t cfpr(uint32_t n) { return kBase + 0x10u + 4u * n; }
constexpr uint32_t rfpr(uint32_t n) { return kBase + 0x30u + 4u * n; }
constexpr uint32_t cfcr(uint32_t n) { return kBase + 0x50u + 2u * n; }   // 16 bits
constexpr uint32_t fisr(uint32_t n) { return kBase + 0x70u + 4u * n; }
constexpr uint32_t kCfsr = kBase + 0xACu;

constexpr uint16_t kCfcrSse = 0x0400u, kCfcrInv = 0x0200u, kCfcrSwSingle = 0x0010u;
constexpr uint32_t kFisrEoqf = 1u << 28, kFisrRfof = 1u << 19;
constexpr uint32_t rfctr(uint32_t f) { return (f >> 4) & 0xFu; }

// Comandos (RM 18.4.1.2). bit n do manual = 1 << (31 - n).
constexpr uint32_t kEoq = 1u << 31, kBn = 1u << 25, kCal = 1u << 24, kRead = 1u << 24;
constexpr uint32_t kLst64 = 2u << 18;
constexpr uint32_t conv(uint32_t adc, uint32_t tag, uint32_t ch) {
    return (adc != 0u ? kBn : 0u) | (tag << 20) | kLst64 | (ch << 8);
}
constexpr uint32_t reg_write(uint32_t adc, uint32_t reg, uint32_t value) {
    return (adc != 0u ? kBn : 0u) | ((value & 0xFFFFu) << 8) | reg;
}
constexpr uint32_t reg_read(uint32_t adc, uint32_t tag, uint32_t reg) {
    return (adc != 0u ? kBn : 0u) | kRead | (tag << 20) | reg;
}
constexpr uint32_t kRegCr = 1u, kRegGccr = 4u, kRegOccr = 5u;

// Clock do ADC = sistema / 8 (RM Tabela 18-28: CLK_PS = 3), no maximo 12 MHz.
constexpr uint32_t kCrPs = 3u, kCrDiv = 8u;
constexpr uint16_t kCrOff = kCrPs, kCrOn = 0x8000u | kCrPs;
static_assert(E83_FSYS_HZ / kCrDiv <= 12000000u, "clock do ADC acima de 12 MHz");

// Calibracao (RM 18.5.6): so os canais de 25% e 75% (errata e652), com 64 ciclos de amostra (errata e1741).
constexpr uint32_t kCh75 = 43u, kCh25 = 44u;
constexpr int32_t kIdeal25 = 4096, kIdeal75 = 12288;       // escala de 14 bits do RFIFO
constexpr int32_t kRawTol = 1200;                          // limite do projeto para a referencia crua
constexpr uint32_t kGccMin = 14746u, kGccMax = 18022u;     // ganho 0,9 a 1,1 (1.0 = 0x4000)

constexpr uint32_t kSpin = 20000u;          // leituras de registrador; a transacao mais longa leva ~35 us
constexpr uint32_t kVrefWaitUs = 8000u;     // RM 18.4.5.1: 8 ms de VDDA antes de habilitar o ADC
constexpr uint32_t kScanTimeoutMs = 3u;     // a varredura leva ~55 us
constexpr uint32_t kAbortSettleMs = 2u;     // comandos ja transferidos terminam
constexpr uint32_t kAbortLimitMs = 10u;
constexpr uint32_t kMaxFails = 5u;
constexpr uint32_t kIdlePeriodMs = 10u;
constexpr uint32_t kRetryMs = 500u;

struct Slot { bool secondary; uint8_t idx; uint8_t an; };
struct Group { uint32_t adc; uint32_t n; Slot slot[4]; };

using P = ems::hal::AdcPrimaryChannel;
using S = ems::hal::AdcSecondaryChannel;
constexpr Slot pri(P c, uint32_t an) { return {false, static_cast<uint8_t>(c), static_cast<uint8_t>(an)}; }
constexpr Slot sec(S c, uint32_t an) { return {true, static_cast<uint8_t>(c), static_cast<uint8_t>(an)}; }

// Grupo g usa CFIFO/RFIFO g + 1. Os sensores redundantes (APP1/APP2, TPS1/TPS2) ficam em ADCs diferentes.
constexpr uint32_t kGroups = 4u;
constexpr Group kScan[kGroups] = {
    {0u, 4u, {pri(P::MAP, E83_AN_MAP), pri(P::APP1, E83_AN_APP1), pri(P::ETB_TPS1, E83_AN_ETB_TPS1),
              pri(P::TPS, E83_AN_TPS)}},
    {1u, 4u, {pri(P::APP2, E83_AN_APP2), pri(P::ETB_TPS2, E83_AN_ETB_TPS2), pri(P::MAF_V, E83_AN_MAF_V),
              pri(P::KNOCK, E83_AN_KNOCK)}},
    {0u, 3u, {sec(S::CLT, E83_AN_CLT), sec(S::IAT, E83_AN_IAT), sec(S::VBATT, E83_AN_VBATT), {}}},
    {1u, 2u, {sec(S::FUEL_PRESS, E83_AN_FUEL_PRESS), sec(S::OIL_PRESS, E83_AN_OIL_PRESS), {}, {}}},
};

// AN12 a AN15 dividem o pino com funcao digital (PCR e VDDEH9, errata e1773): recusados ate haver tratamento.
constexpr bool channels_ok() {
    uint64_t used = 0u;
    for (const Group& g : kScan) {
        for (uint32_t i = 0u; i < g.n; ++i) {
            const uint32_t an = g.slot[i].an;
            if (an >= 40u || (an >= 12u && an <= 15u) || ((used >> an) & 1u) != 0u) { return false; }
            used |= 1ull << an;
        }
    }
    return true;
}
static_assert(channels_ok(), "canal AN repetido, fora de 0..39 ou em AN12..AN15");

#ifdef E83_HOST_TEST
inline uint32_t rd(uint32_t a) { return e83_test_adc_rd(a); }
inline void wr(uint32_t a, uint32_t v) { e83_test_adc_wr(a, v); }
inline void wr16(uint32_t a, uint16_t v) { e83_test_adc_wr16(a, v); }
#else
inline uint32_t rd(uint32_t a) { return *reinterpret_cast<volatile uint32_t*>(a); }
inline void wr(uint32_t a, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(a) = v; }
inline void wr16(uint32_t a, uint16_t v) { *reinterpret_cast<volatile uint16_t*>(a) = v; }
#endif

enum class State : uint8_t { Down, Ready, Pending, Aborting };

volatile State g_state = State::Down;   // Down: antes do init ou durante ele; o dente nao mexe
volatile bool g_failed = false;
volatile bool g_recovering = false;
bool g_inited = false;
uint32_t g_t0 = 0u;                     // inicio da varredura ou do aborto
uint32_t g_last_start_ms = 0u;
uint32_t g_last_retry_ms = 0u;
uint32_t g_fails = 0u;
uint32_t g_timeouts = 0u;
uint32_t g_retries = 0u;
uint16_t g_primary[8];
uint16_t g_secondary[5];

bool all_idle() {
    const uint32_t s = rd(kCfsr);
    for (uint32_t f = 1u; f <= kGroups; ++f) {
        if (((s >> (30u - 2u * f)) & 3u) != 0u) { return false; }
    }
    return true;
}

// Com os quatro CFIFOs parados e IDLE: joga fora comandos e resultados e volta ao modo de disparo por software.
void flush_and_arm() {
    for (uint32_t f = 1u; f <= kGroups; ++f) {
        wr16(cfcr(f), kCfcrInv);
        for (uint32_t i = 0u; i < 4u && rfctr(rd(fisr(f))) != 0u; ++i) { static_cast<void>(rd(rfpr(f))); }
        wr(fisr(f), kFisrRfof | kFisrEoqf);
        wr16(cfcr(f), kCfcrSwSingle);
    }
}

void disable_all() {
    for (uint32_t f = 1u; f <= kGroups; ++f) { wr16(cfcr(f), 0u); }
}

// Empilha n comandos (o ultimo com EOQ) no CFIFO f, dispara e espera k resultados no RFIFO f.
bool transaction(uint32_t f, const uint32_t* cmd, uint32_t n, uint16_t* out, uint32_t k) {
    for (uint32_t i = 0u; i < n; ++i) { wr(cfpr(f), cmd[i] | (i + 1u == n ? kEoq : 0u)); }
    wr16(cfcr(f), kCfcrSse | kCfcrSwSingle);
    for (uint32_t s = 0u; s < kSpin; ++s) {
        if (rfctr(rd(fisr(f))) == k) {
            for (uint32_t i = 0u; i < k; ++i) { out[i] = static_cast<uint16_t>(rd(rfpr(f))); }
            return true;
        }
    }
    return false;
}

bool init_one_adc(uint32_t adc) {
    const uint32_t f = 1u + adc;
    uint16_t r[4];

    // Desliga antes de configurar (pode vir ligado de um reset sem perda de energia), liga e confere.
    const uint32_t on[3] = {reg_write(adc, kRegCr, kCrOff), reg_write(adc, kRegCr, kCrOn), reg_read(adc, f, kRegCr)};
    if (!transaction(f, on, 3u, r, 1u) || r[0] != kCrOn) { return false; }

    const uint32_t ref[4] = {conv(adc, f, kCh25), conv(adc, f, kCh25), conv(adc, f, kCh75), conv(adc, f, kCh75)};
    if (!transaction(f, ref, 4u, r, 4u)) { return false; }
    const int32_t r25 = (static_cast<int32_t>(r[0]) + r[1]) / 2;
    const int32_t r75 = (static_cast<int32_t>(r[2]) + r[3]) / 2;
    if (r25 < kIdeal25 - kRawTol || r25 > kIdeal25 + kRawTol || r75 < kIdeal75 - kRawTol ||
        r75 > kIdeal75 + kRawTol || r75 <= r25) {
        return false;
    }
    const uint32_t gcc = static_cast<uint32_t>(((kIdeal75 - kIdeal25) << 14) / (r75 - r25));
    if (gcc < kGccMin || gcc > kGccMax) { return false; }
    const int32_t occ = ((kIdeal75 << 14) - static_cast<int32_t>(gcc) * r75) / 16384 - 2;

    const uint32_t occ14 = static_cast<uint32_t>(occ) & 0x3FFFu;
    const uint32_t cal[4] = {reg_write(adc, kRegGccr, gcc), reg_write(adc, kRegOccr, occ14),
                             reg_read(adc, f, kRegGccr), reg_read(adc, f, kRegOccr)};
    return transaction(f, cal, 4u, r, 2u) && (r[0] & 0x7FFFu) == gcc && (r[1] & 0x3FFFu) == occ14;
}

void start_scan() {
    for (uint32_t g = 0u; g < kGroups; ++g) {
        const Group& grp = kScan[g];
        const uint32_t f = g + 1u;
        for (uint32_t i = 0u; i < grp.n; ++i) {
            wr(cfpr(f), conv(grp.adc, f, grp.slot[i].an) | kCal | (i + 1u == grp.n ? kEoq : 0u));
        }
        wr16(cfcr(f), kCfcrSse | kCfcrSwSingle);
    }
    g_t0 = g_last_start_ms = millis();
}

// 1 = colhida, 0 = ainda convertendo, -1 = sobrou resultado (os canais trocariam de lugar).
int collect() {
    for (uint32_t g = 0u; g < kGroups; ++g) {
        const uint32_t s = rd(fisr(g + 1u));
        if ((s & kFisrRfof) != 0u || rfctr(s) > kScan[g].n) { return -1; }
        if (rfctr(s) < kScan[g].n) { return 0; }
    }
    for (uint32_t g = 0u; g < kGroups; ++g) {
        for (uint32_t i = 0u; i < kScan[g].n; ++i) {
            const Slot& s = kScan[g].slot[i];
            const uint16_t v = static_cast<uint16_t>((rd(rfpr(g + 1u)) & 0x3FFFu) >> 2);
            (s.secondary ? g_secondary : g_primary)[s.idx] = v;
        }
    }
    return 1;
}

// Chamada com as interrupcoes mascaradas. Nunca espera.
void service() {
    const uint32_t now = millis();
    if (g_state == State::Pending) {
        const int c = collect();
        if (c > 0) {
            g_state = State::Ready;
            g_recovering = false;
            g_fails = 0u;
        } else if (c < 0 || now - g_t0 >= kScanTimeoutMs) {
            ++g_timeouts;
            g_recovering = true;
            if (++g_fails >= kMaxFails) { g_failed = true; }
            disable_all();
            g_t0 = now;
            g_state = State::Aborting;
        }
    } else if (g_state == State::Aborting && now - g_t0 >= kAbortSettleMs) {
        if (all_idle()) {
            flush_and_arm();
            g_state = State::Ready;
        } else if (now - g_t0 >= kAbortLimitMs) {
            g_failed = true;
        }
    }
}

bool bring_up() {
    e83_delay_us(kVrefWaitUs);
    disable_all();
    bool idle = false;
    for (uint32_t s = 0u; s < kSpin && !idle; ++s) { idle = all_idle(); }
    if (!idle) { return false; }
    flush_and_arm();
    if (!init_one_adc(0u) || !init_one_adc(1u)) { return false; }
    // Primeira varredura ja aqui: o main le os sensores poucos ms depois. g_state fica Down ate o fim: um dente
    // durante o init nao mexe nos FIFOs.
    start_scan();
    for (uint32_t s = 0u; s < kSpin; ++s) {
        if (collect() > 0) { return true; }
    }
    return false;
}

}  // namespace

namespace ems::hal {

void adc_init() noexcept {
    if (E83_ADC_PINS_VERIFIED == 0) { return; }
    if (adc_init_skip_repeat(g_inited, g_recovering, g_failed)) { return; }
    g_state = State::Down;
    const bool ok = bring_up();
    if (!ok) {
        disable_all();
        g_state = State::Down;
    }
    g_failed = !ok;
    g_recovering = false;
    g_fails = 0u;
    g_inited = true;
    if (ok) { g_state = State::Ready; }
}

void adc_trigger_on_tooth(uint32_t tooth_period_ticks) noexcept {
    if (E83_ADC_PINS_VERIFIED == 0 || tooth_period_ticks == 0u) { return; }
    CriticalSectionGuard guard;
    service();
    if (g_state == State::Ready && !g_failed) {
        start_scan();
        g_state = State::Pending;
    }
}

void adc_idle_poll(uint32_t now_ms, bool allow_recovery_retry) noexcept {
    if (E83_ADC_PINS_VERIFIED == 0) { return; }
    // O retry recalibra e bloqueia o laco por mais de 8 ms: so com o motor parado (quem chama decide).
    if (allow_recovery_retry && g_failed && now_ms - g_last_retry_ms >= kRetryMs) {
        g_last_retry_ms = now_ms;
        ++g_retries;
        adc_init();
    }
    CriticalSectionGuard guard;
    service();
    if (g_state == State::Ready && !g_failed && millis() - g_last_start_ms >= kIdlePeriodMs) {
        start_scan();
        g_state = State::Pending;
    }
}

// Com o ADC em falha a leitura vira 0: fora de faixa no OpenEMS, em vez de um valor velho com cara de valido.
uint16_t adc_primary_read(AdcPrimaryChannel ch) noexcept {
    const uint8_t i = static_cast<uint8_t>(ch);
    return (i < 8u && !g_failed) ? g_primary[i] : 0u;
}

uint16_t adc_secondary_read(AdcSecondaryChannel ch) noexcept {
    const uint8_t i = static_cast<uint8_t>(ch);
    return (i < 5u && !g_failed) ? g_secondary[i] : 0u;
}

bool adc_is_recovering() noexcept { return g_recovering; }
bool adc_recovery_failed() noexcept { return E83_ADC_PINS_VERIFIED == 0 || g_failed; }
uint32_t adc_get_timeout_count() noexcept { return g_timeouts; }
uint32_t adc_get_recovery_retries() noexcept { return g_retries; }
uint32_t adc_get_dma_fault_count() noexcept { return 0u; }   // nao ha DMA
AdcRegDiag adc_reg_diag() noexcept { return AdcRegDiag{}; }   // campos sao registradores do STM32

}  // namespace ems::hal
