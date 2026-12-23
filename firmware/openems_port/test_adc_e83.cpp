// Teste de host do adc_e83.cpp contra um modelo do eQADC feito a partir do MPC5565 RM, cap. 18 (nao a partir do
// driver): FIFOs de 4 posicoes, leitura que retira, dois ADCs com tempo, ganho e offset proprios, ADC desligado
// que ignora conversoes e um contador de usos que o manual proibe.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>

#include "hal/adc.h"

#include "adc_e83.h"
#include "timebase.h"

using ems::hal::AdcPrimaryChannel;
using ems::hal::AdcSecondaryChannel;

namespace {

int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FALHOU %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

constexpr uint32_t kBase = 0xFFF80000u;

struct Fifo { std::deque<uint32_t> c; std::deque<uint16_t> r; uint32_t mode = 0; bool sss = false; bool rfof = false; };
struct Adc {
    uint16_t cr = 0x001F, gccr = 0x4000, occr = 0;
    double gain = 1.0, off = 0.0;          // erro do conversor, em LSB de 14 bits
    bool stuck = false, busy = false;
    uint64_t done_ns = 0;
    uint32_t cmd = 0;
};
struct Model {
    Fifo f[6];
    Adc adc[2];
    uint16_t an[40] = {};                  // entrada ideal em 12 bits
    uint64_t ns = 0, base_ms = 0, init_ns = 0;
    int violations = 0;
    uint32_t accesses = 0, conversions = 0;
    std::string why;
    void bad(const char* m) { ++violations; why = m; }

    uint16_t ideal14(uint32_t ch) {
        if (ch < 40u) { return static_cast<uint16_t>(an[ch] * 4u); }
        if (ch == 40u) { return 16383; }
        if (ch == 43u) { return 12288; }
        if (ch == 44u) { return 4096; }
        if (ch == 42u) { bad("canal de 50% (errata e652)"); return 8192 - 80; }
        return 0;
    }
    void finish(uint32_t a) {
        Adc& d = adc[a];
        const uint32_t cmd = d.cmd;
        const uint32_t ch = (cmd >> 8) & 0xFFu, tag = (cmd >> 20) & 0xFu, lst = (cmd >> 18) & 3u;
        double raw = d.gain * ideal14(ch) + d.off;
        int32_t v = static_cast<int32_t>(raw + 0.5);
        if (v < 0) { v = 0; }
        if (v > 16380) { v = 16380; }
        if (ch == 44u && lst < 2u) { bad("25% com menos de 64 ciclos (errata e1741)"); }
        if ((cmd & (1u << 24)) != 0u) {    // CAL_RES = GCC * RAW + OCC + 2
            int32_t occ = d.occr & 0x3FFF;
            if (occ >= 0x2000) { occ -= 0x4000; }
            v = static_cast<int32_t>((static_cast<int64_t>(d.gccr & 0x7FFF) * v) >> 14) + occ + 2;
            if (v < 0) { v = 0; }
            if (v > 0x3FFF) { v = 0x3FFF; }
        }
        push_result(tag, static_cast<uint16_t>(v));
        ++conversions;
        d.busy = false;
    }
    void push_result(uint32_t tag, uint16_t v) {
        if (tag > 5u) { bad("tag invalido"); return; }
        if (f[tag].r.size() >= 4u) { f[tag].rfof = true; return; }
        f[tag].r.push_back(v);
    }
    // Transfere do CFIFO disparado de maior prioridade cujo ADC esta livre.
    void transfer() {
        for (uint32_t i = 0; i < 6u; ++i) {
            Fifo& q = f[i];
            if (!q.sss || q.c.empty()) { continue; }
            const uint32_t cmd = q.c.front();
            const uint32_t a = (cmd >> 25) & 1u;
            Adc& d = adc[a];
            const bool config = (cmd & 0xFFu) != 0u;
            if (d.busy) { continue; }
            q.c.pop_front();
            if ((cmd >> 31) != 0u) { q.sss = false; }
            if (config) {
                const uint32_t reg = cmd & 0xFFu;
                uint16_t* p = reg == 1u ? &d.cr : reg == 4u ? &d.gccr : reg == 5u ? &d.occr : nullptr;
                if (p == nullptr) { bad("registrador do ADC desconhecido"); continue; }
                if ((cmd & (1u << 24)) != 0u) {
                    push_result((cmd >> 20) & 0xFu, *p);
                } else {
                    const uint16_t v = static_cast<uint16_t>((cmd >> 8) & 0xFFFFu);
                    if (reg == 1u && (d.cr & 0x8000u) != 0u && (v & 0x8000u) != 0u) { bad("CR reescrito com o ADC ligado"); }
                    if (reg == 1u && (v & 0x8000u) != 0u) {
                        if (2u * ((v & 0x1Fu) + 1u) < 80000000u / 12000000u) { bad("clock do ADC acima de 12 MHz"); }
                        if (ns - init_ns < 8000000u) { bad("ADC ligado antes de 8 ms"); }
                    }
                    *p = v;
                }
            } else if ((d.cr & 0x8000u) != 0u) {
                const uint32_t samples[4] = {2, 8, 64, 128};
                d.cmd = cmd;
                d.busy = true;
                d.done_ns = ns + (samples[(cmd >> 18) & 3u] + 14u) * 100u;
            }
        }
    }
    void run(uint64_t dt) {
        const uint64_t end = ns + dt;
        for (;;) {
            transfer();
            int next = -1;
            for (int a = 0; a < 2; ++a) {
                if (adc[a].busy && !adc[a].stuck && adc[a].done_ns <= end &&
                    (next < 0 || adc[a].done_ns < adc[next].done_ns)) { next = a; }
            }
            if (next < 0) { break; }
            if (adc[next].done_ns > ns) { ns = adc[next].done_ns; }
            finish(static_cast<uint32_t>(next));
        }
        ns = end;
    }
    uint32_t read(uint32_t a) {
        ++accesses;
        run(100);
        const uint32_t o = a - kBase;
        if (o >= 0x30u && o < 0x48u) {
            Fifo& q = f[(o - 0x30u) / 4u];
            if (q.r.empty()) { bad("leitura de RFIFO vazio"); return 0xBEEF; }
            const uint16_t v = q.r.front();
            q.r.pop_front();
            return v;
        }
        if (o >= 0x70u && o < 0x88u) {
            const Fifo& q = f[(o - 0x70u) / 4u];
            return (q.sss ? 1u << 26 : 0u) | (q.rfof ? 1u << 19 : 0u) | (static_cast<uint32_t>(q.c.size()) << 12) |
                   (static_cast<uint32_t>(q.r.size()) << 4);
        }
        if (o == 0xACu) {
            uint32_t s = 0;
            for (uint32_t i = 0; i < 6u; ++i) {
                const uint32_t st = f[i].mode == 0u ? 0u : f[i].sss ? 3u : 2u;
                s |= st << (30u - 2u * i);
            }
            return s;
        }
        bad("leitura de registrador inesperado");
        return 0;
    }
    void write(uint32_t a, uint32_t v) {
        ++accesses;
        run(100);
        const uint32_t o = a - kBase;
        if (o >= 0x10u && o < 0x28u) {
            const uint32_t i = (o - 0x10u) / 4u;
            if (i == 0u || i == 5u) { bad("CFIFO reservado"); }
            if (f[i].c.size() >= 4u) { bad("push em CFIFO cheio"); return; }
            f[i].c.push_back(v);
        } else if (o >= 0x70u && o < 0x88u) {
            if ((v & (1u << 19)) != 0u) { f[(o - 0x70u) / 4u].rfof = false; }
        } else {
            bad("escrita de 32 bits inesperada");
        }
    }
    void write16(uint32_t a, uint16_t v) {
        ++accesses;
        run(100);
        const uint32_t i = (a - kBase - 0x50u) / 2u;
        if (i == 0u || i >= 5u) { bad("CFCR reservado"); return; }
        Fifo& q = f[i];
        const uint32_t mode = (v >> 4) & 0xFu;
        if (mode != 0u && q.mode != 0u && mode != q.mode) { bad("troca de modo sem desabilitar"); }
        q.mode = mode;
        if (mode == 0u) { q.sss = false; }
        if ((v & 0x0200u) != 0u) {
            if (mode != 0u) { bad("CFINV com o CFIFO habilitado"); }
            q.c.clear();
        }
        if ((v & 0x0400u) != 0u && mode == 1u) {
            if (q.c.empty()) { bad("SSE sem comandos"); }
            q.sss = true;
        }
        transfer();
    }
};

Model m;

void set_inputs(uint16_t first) {
    for (uint32_t i = 0; i < 40u; ++i) { m.an[i] = static_cast<uint16_t>(first + 90u * i); }
}
[[maybe_unused]] bool near(uint16_t got, uint32_t want) { return got + 3u >= want && got <= want + 3u; }

// Cada canal logico le a sua propria entrada AN.
[[maybe_unused]] bool all_match() {
    const struct { AdcPrimaryChannel c; int an; } p[] = {
        {AdcPrimaryChannel::MAP, E83_AN_MAP}, {AdcPrimaryChannel::MAF_V, E83_AN_MAF_V},
        {AdcPrimaryChannel::TPS, E83_AN_TPS}, {AdcPrimaryChannel::KNOCK, E83_AN_KNOCK},
        {AdcPrimaryChannel::APP1, E83_AN_APP1}, {AdcPrimaryChannel::APP2, E83_AN_APP2},
        {AdcPrimaryChannel::ETB_TPS1, E83_AN_ETB_TPS1}, {AdcPrimaryChannel::ETB_TPS2, E83_AN_ETB_TPS2}};
    const struct { AdcSecondaryChannel c; int an; } s[] = {
        {AdcSecondaryChannel::CLT, E83_AN_CLT}, {AdcSecondaryChannel::IAT, E83_AN_IAT},
        {AdcSecondaryChannel::FUEL_PRESS, E83_AN_FUEL_PRESS}, {AdcSecondaryChannel::OIL_PRESS, E83_AN_OIL_PRESS},
        {AdcSecondaryChannel::VBATT, E83_AN_VBATT}};
    bool ok = true;
    for (const auto& x : p) { ok = ok && near(ems::hal::adc_primary_read(x.c), m.an[x.an]); }
    for (const auto& x : s) { ok = ok && near(ems::hal::adc_secondary_read(x.c), m.an[x.an]); }
    return ok;
}
void tooth() { ems::hal::adc_trigger_on_tooth(1000u); }
void poll(bool allow) { ems::hal::adc_idle_poll(millis(), allow); }

}  // namespace

uint32_t e83_test_adc_rd(uint32_t a) { return m.read(a); }
void e83_test_adc_wr(uint32_t a, uint32_t v) { m.write(a, v); }
void e83_test_adc_wr16(uint32_t a, uint16_t v) { m.write16(a, v); }
extern "C" uint32_t millis(void) noexcept { return static_cast<uint32_t>(m.base_ms + m.ns / 1000000u); }
extern "C" void e83_delay_us(uint32_t us) { m.run(static_cast<uint64_t>(us) * 1000u); }

int main() {
    using namespace ems::hal;
    // Dois conversores com erros diferentes; o do ADC0 reproduz o exemplo do RM 18.5.6.2 (3798 e 11592).
    m.adc[0].gain = 7794.0 / 8192.0;
    m.adc[0].off = 3798.0 - m.adc[0].gain * 4096.0;
    m.adc[1].gain = 1.04;
    m.adc[1].off = 120.0;
    set_inputs(100);
    m.base_ms = 0xFFFFFFFFu - 40u;   // millis() da a volta no meio do teste

#if E83_ADC_PINS_VERIFIED == 0
    adc_init();
    for (int i = 0; i < 50; ++i) { m.run(1000000); tooth(); poll(true); }
    CHECK(m.accesses == 0u);
    CHECK(adc_recovery_failed());
    CHECK(adc_primary_read(AdcPrimaryChannel::MAP) == 0u);
#else
    // Comandos sobrando de um reset quente.
    m.f[1].r.push_back(1234);
    m.init_ns = m.ns;
    adc_init();
    CHECK(!adc_recovery_failed() && !adc_is_recovering());
    CHECK(m.adc[0].gccr == 0x4344u && (m.adc[0].occr & 0x3FFFu) == 0x0066u);
    CHECK(all_match());                       // ja ha leitura ao sair do init
    CHECK(m.violations == 0);

    // Dentes: a leitura e sempre a da varredura anterior.
    set_inputs(200);
    tooth(); m.run(125000); tooth(); m.run(125000);
    CHECK(all_match());

    // Dentes mais rapidos que a varredura: nada e empilhado por cima.
    set_inputs(300);
    for (int i = 0; i < 40; ++i) { tooth(); m.run(5000); }
    CHECK(m.violations == 0 && adc_get_timeout_count() == 0u);
    m.run(200000); tooth();
    CHECK(all_match());

    // Sem dentes: o poll varre a cada 10 ms (e millis() da a volta aqui).
    m.run(200000); poll(false);
    set_inputs(400);
    for (int i = 0; i < 100; ++i) { m.run(1000000); poll(false); }
    CHECK(all_match());
    CHECK(millis() < 1000u);
    const uint32_t c0 = m.conversions;
    for (int i = 0; i < 100; ++i) { m.run(1000000); poll(false); }
    CHECK(m.conversions - c0 >= 9u * 13u && m.conversions - c0 <= 11u * 13u);

    // Resultado sobrando num RFIFO: tudo e descartado, nenhum canal troca de lugar.
    m.run(200000); poll(false);
    set_inputs(500);
    m.f[1].r.push_back(16000);
    for (int i = 0; i < 10; ++i) { m.run(1000000); tooth(); CHECK(adc_primary_read(AdcPrimaryChannel::MAP) < 1000u); }
    CHECK(adc_get_timeout_count() == 1u);
    CHECK(!adc_is_recovering() && !adc_recovery_failed());
    CHECK(all_match());

    // Sobra num grupo de menos de 4 canais: nao ha overflow, so um resultado a mais.
    m.run(200000); tooth(); m.run(200000);
    m.f[3].r.push_back(16000);
    tooth();
    CHECK(adc_get_timeout_count() == 2u && adc_is_recovering());
    for (int i = 0; i < 10; ++i) { m.run(1000000); tooth(); }
    CHECK(!adc_is_recovering() && all_match());

    // ADC travado por pouco tempo, com os dentes chegando: avisa, depois volta sozinho.
    m.adc[1].stuck = true;
    bool saw = false;
    for (int i = 0; i < 40; ++i) { m.run(250000); tooth(); saw = saw || adc_is_recovering(); }
    CHECK(saw && !adc_recovery_failed());
    m.adc[1].stuck = false;
    for (int i = 0; i < 40; ++i) { m.run(500000); tooth(); }
    CHECK(!adc_is_recovering() && !adc_recovery_failed());
    CHECK(all_match());

    // ADC travado de vez: falha, leituras em 0, sem retry com o motor girando.
    m.adc[0].stuck = true;
    for (int i = 0; i < 1200; ++i) { m.run(1000000); tooth(); poll(false); }
    CHECK(adc_recovery_failed());
    CHECK(adc_primary_read(AdcPrimaryChannel::MAP) == 0u && adc_secondary_read(AdcSecondaryChannel::CLT) == 0u);
    CHECK(adc_get_recovery_retries() == 0u);
    // Motor parado e conversor de volta: o retry recalibra.
    m.adc[0].stuck = false;
    m.adc[0].busy = false;
    for (int i = 0; i < 700; ++i) { m.run(1000000); if (i == 0) { m.init_ns = 0; } poll(true); }
    CHECK(!adc_recovery_failed() && !adc_is_recovering());
    CHECK(adc_get_recovery_retries() >= 1u);
    set_inputs(600);
    for (int i = 0; i < 30; ++i) { m.run(1000000); poll(false); }
    CHECK(all_match());
    CHECK(m.violations == 0);

    // Referencia fora do limite (conversor defeituoso): o init recusa.
    m.adc[1].gain = 0.6;
    m.adc[0].stuck = true;
    for (int i = 0; i < 200; ++i) { m.run(1000000); tooth(); }
    m.adc[0].stuck = false;
    m.adc[0].busy = false;
    for (int i = 0; i < 1200; ++i) { m.run(1000000); poll(true); }
    CHECK(adc_recovery_failed());
    CHECK(adc_primary_read(AdcPrimaryChannel::MAP) == 0u);
    m.adc[1].gain = 1.04;
    for (int i = 0; i < 700; ++i) { m.run(1000000); poll(true); }
    CHECK(!adc_recovery_failed());

    // Cada limite da calibracao sozinho: {ganho, offset} fora so do ganho, e fora so da referencia.
    const double bad_adc[2][2] = {{1.13, -600.0}, {1.0, 1300.0}};
    for (const auto& b : bad_adc) {
        m.adc[1].gain = b[0];
        m.adc[1].off = b[1];
        m.adc[0].stuck = true;
        for (int i = 0; i < 200; ++i) { m.run(1000000); tooth(); }
        m.adc[0].stuck = false;
        m.adc[0].busy = false;
        for (int i = 0; i < 1200; ++i) { m.run(1000000); poll(true); }
        CHECK(adc_recovery_failed());
        m.adc[1].gain = 1.04;
        m.adc[1].off = 120.0;
        for (int i = 0; i < 700; ++i) { m.run(1000000); poll(true); }
        CHECK(!adc_recovery_failed());
    }
#endif
    if (m.violations != 0) { std::printf("ultima violacao: %s\n", m.why.c_str()); }
    CHECK(m.violations == 0);
    std::printf("adc_e83 (portao %d): %s\n", E83_ADC_PINS_VERIFIED, g_fail == 0 ? "OK" : "FALHOU");
    return g_fail == 0 ? 0 : 1;
}
