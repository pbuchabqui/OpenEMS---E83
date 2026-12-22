#pragma once
/*
 * Camada pura do adaptador eTPU <-> OpenEMS (sem registrador, sem estado): conversoes de tempo e angulo,
 * mapa de estados do CRANK e decodificacao do log do CAM. Testada no host (test_etpu_port_math.cpp);
 * a camada de cola (etpu_port.cpp) so le o eTPU, chama estas funcoes e escreve o resultado.
 *
 * Unidades:
 *   - "ticks do agendador": 62,5 MHz (16 ns). E a unidade fixa do OpenEMS (ECU_SCHED_CLOCK_HZ no
 *     engine/ecu_sched.h, que nao se edita): dwell, largura de injecao e engine_ticks() chegam nela.
 *   - TB do e200z6: f_sys = 80 MHz (E83_FSYS_HZ). 62,5 / 80 = 25 / 32, razao exata.
 *   - TCR1 do eTPU: f_sys / 2 / TCR1P = 40 MHz (25 ns). 40 / 62,5 = 16 / 25, razao exata.
 *   - TCR2 (angulo): TCR2_TICKS_PER_TOOTH por dente de 6 graus; 12000 por ciclo de 720 graus = 0,06 grau.
 *     0,1 grau (x10 do OpenEMS) = 5/3 tick.
 *   - Angulo de motor: 0 = PMS de compressao do cilindro 0 do OpenEMS = TCR2 0 (o PMS do cilindro 1 do
 *     etpu_init.c e DEG2TCR2(0)). Assim o TCR2 e o angulo de motor do OpenEMS, deslocado so pela diferenca de
 *     calibracao do gatilho desde o sincronismo (ver output_shift_x10).
 */
#include <cstdint>

#include "etpu_e83_cfg.h"

namespace e83::port {

inline constexpr uint32_t kSchedHz = 62500000u;  // ECU_SCHED_CLOCK_HZ do OpenEMS
inline constexpr uint32_t kTcr1Hz = TCR1_FREQ_HZ;
inline constexpr uint32_t kTbHz = E83_FSYS_HZ;
inline constexpr int32_t kCycleTicks = TCR2_TICKS_PER_CYCLE;  // 720 graus
inline constexpr int32_t kRevTicks = kCycleTicks / 2;         // 360 graus
inline constexpr int32_t kToothTicks = TCR2_TICKS_PER_TOOTH;  // 6 graus
inline constexpr uint32_t kTeethPerRev = TEETH_TILL_GAP + TEETH_IN_GAP;
inline constexpr uint32_t kTcr1Max = 0xFFFFFFu;  // tempos do eTPU sao de 24 bits

static_assert(kTbHz == 80000000u, "TB -> agendador assume 80 MHz (razao 25/32)");
static_assert(static_cast<uint64_t>(kTbHz) * 25u / 32u == kSchedHz, "razao TB/agendador nao e 25/32");
static_assert(kTcr1Hz == 40000000u, "TCR1 -> agendador assume 40 MHz (razao 16/25)");
static_assert(static_cast<uint64_t>(kSchedHz) * 16u / 25u == kTcr1Hz, "razao agendador/TCR1 nao e 16/25");
static_assert(kCycleTicks == 12000 && kToothTicks == 100 && kTeethPerRev == 60u,
              "conversoes de angulo assumem 60-2 com 100 ticks de TCR2 por dente (0,06 grau)");

// ---- tempo ---------------------------------------------------------------------------------------------------
// TB de 64 bits -> relogio do motor de 32 bits (da a volta como o CNT de 32 bits do TIM5).
constexpr uint32_t tb_to_sched(uint64_t tb) noexcept {
    return static_cast<uint32_t>((tb * 25u) >> 5);
}
// Ticks do agendador -> TCR1, arredondado para baixo e saturado em 24 bits.
constexpr uint32_t sched_to_tcr1(uint32_t t) noexcept {
    const uint64_t v = static_cast<uint64_t>(t) * 16u / 25u;
    return v > kTcr1Max ? kTcr1Max : static_cast<uint32_t>(v);
}
// Microssegundos -> TCR1, saturado em 24 bits.
constexpr uint32_t us_to_tcr1(uint32_t us) noexcept {
    const uint64_t v = static_cast<uint64_t>(us) * (kTcr1Hz / 1000000u);
    return v > kTcr1Max ? kTcr1Max : static_cast<uint32_t>(v);
}
// Periodo de dente em TCR1 -> ns (25 ns por tick; 24 bits * 25 cabe em 32 bits).
constexpr uint32_t tcr1_to_ns(uint32_t ticks) noexcept {
    return (ticks & kTcr1Max) * (1000000000u / kTcr1Hz);
}
// RPM x10 a partir do periodo de um dente normal (6 graus) em TCR1: rpm = 60 / (60 dentes x T).
// 1000 rpm = 1 ms por dente = 40000 ticks -> 10000. 0 sem medida.
constexpr uint32_t rpm_x10_from_tooth_tcr1(uint32_t ticks) noexcept {
    return ticks == 0u ? 0u : static_cast<uint32_t>(10ull * 60u * kTcr1Hz / kTeethPerRev / ticks);
}
// RPM x10 a partir da duracao de um ciclo de 720 graus em ticks do agendador (mesmo dente, ciclos seguidos).
// Satura em 32 bits (so um dt absurdo, abaixo de 18 ticks, passaria).
constexpr uint32_t rpm_x10_from_cycle_sched(uint32_t dt) noexcept {
    if (dt == 0u) { return 0u; }
    const uint64_t v = 10ull * 120u * kSchedHz / dt;
    return v > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(v);
}

// ---- angulo --------------------------------------------------------------------------------------------------
constexpr int32_t wrap(int32_t v, int32_t m) noexcept {
    const int32_t r = v % m;
    return r < 0 ? r + m : r;
}
// 0,1 grau -> ticks de TCR2 (com sinal, arredondado ao mais proximo).
constexpr int32_t x10_to_tcr2(int32_t x10) noexcept {
    return x10 >= 0 ? (x10 * 5 + 1) / 3 : -((-x10 * 5 + 1) / 3);
}
// ticks de TCR2 -> 0,1 grau (com sinal, arredondado ao mais proximo).
constexpr int32_t tcr2_to_x10(int32_t t) noexcept {
    return t >= 0 ? (t * 3 + 2) / 5 : -((-t * 3 + 2) / 5);
}
// Angulo de motor (0,1 grau) do dente 0, como o ecu_sched_angle.cpp: trigger_tooth0_engine_deg x 10 + fino.
constexpr int32_t tooth0_x10(uint16_t tooth0_deg, int16_t fine_x10) noexcept {
    return wrap(static_cast<int32_t>(tooth0_deg) * 10 + fine_x10, 7200);
}
// Correcao dos angulos de saida quando a calibracao do gatilho muda depois do sincronismo: o TCR2 foi
// ajustado com sync_x10; o motor real tem o dente 0 em now_x10. Um evento a E graus de motor cai em
// TCR2 = E + (sync - now); com angulo relativo ao PMS "positivo = antes", o angulo passado ao eTPU
// e o desejado + (now - sync). Reduzido a (-360, 360].
constexpr int32_t output_shift_x10(int32_t now_x10, int32_t sync_x10) noexcept {
    const int32_t d = wrap(now_x10 - sync_x10, 7200);
    return d > 3600 ? d - 7200 : d;
}
// Reduz um angulo relativo ao PMS a (-360, 360] graus de TCR2 (centelha: pode cair depois do PMS).
constexpr int32_t wrap_signed_rev(int32_t t) noexcept {
    const int32_t w = wrap(t, kCycleTicks);
    return w > kRevTicks ? w - kCycleTicks : w;
}
// Fim da centelha (relativo ao PMS, positivo = antes) em TCR2 para um cilindro, em (-360, 360].
constexpr int32_t spark_end_tcr2(int32_t advance_x10, int16_t retard_x10, int32_t shift_x10) noexcept {
    return wrap_signed_rev(x10_to_tcr2(advance_x10 - retard_x10 + shift_x10));
}
// Fim da injecao (relativo ao PMS de compressao, positivo = antes) em TCR2, em [0, 720) como no etpu_init.c
// (angle_normal_end de 380 graus). eoi_lead_deg vem do OpenEMS ja limitado a [0, 719].
constexpr int32_t fuel_end_tcr2(uint32_t eoi_lead_deg, int32_t shift_x10) noexcept {
    return wrap(x10_to_tcr2(static_cast<int32_t>(eoi_lead_deg) * 10 + shift_x10), kCycleTicks);
}
// Fase do ciclo pelo angulo atual do TCR2. No OpenEMS a volta PHASE_A sempre comeca no dente 0 em
// trigger_tooth0 e a PHASE_B em trigger_tooth0 + 360 (ecu_sched_angle.cpp); kCmpRefHalf so diz em qual das
// duas o came marca, e isso entra em decode_cam_log, nao aqui.
constexpr bool phase_a_from_tcr2(int32_t tcr2, int32_t tooth0_tcr2) noexcept {
    return wrap(tcr2 - tooth0_tcr2, kCycleTicks) < kRevTicks;
}
// Posicao no ciclo (0..11999) de um valor do TCR2 em FULL_SYNC. O TCR2 tem 24 bits, so volta a zero fora de
// FULL_SYNC, e 2^24 nao e multiplo do ciclo: o resto do TCR2 absoluto desloca 1216 ticks (73 graus) a cada
// estouro. A referencia e o eng_cycle_tcr2_start do CRANK, que avanca um ciclo por vez no mesmo contador de 24
// bits (o FUEL e o SPARK usam a mesma). A diferenca e lida com sinal: uma borda do ciclo anterior fica negativa.
constexpr int32_t tcr2_in_cycle(uint32_t tcr2, uint32_t cycle_start) noexcept {
    const uint32_t d = (tcr2 - cycle_start) & 0xFFFFFFu;
    const int32_t s = (d & 0x800000u) != 0u ? static_cast<int32_t>(d) - 0x1000000 : static_cast<int32_t>(d);
    return wrap(s, kCycleTicks);
}
// Angulo (0,1 grau, 0..3599 na volta, contado do dente 0) de uma transicao do came registrada no TCR2.
constexpr uint16_t cam_edge_x10(int32_t edge_tcr2, int32_t tooth0_tcr2) noexcept {
    return static_cast<uint16_t>(tcr2_to_x10(wrap(edge_tcr2 - tooth0_tcr2, kRevTicks)) % 3600);
}

// ---- teto do dwell ------------------------------------------------------------------------------------------
// O SPARK trata dwell_time_max como tempo-limite: passado esse tempo desde o inicio do dwell, a faisca principal
// sai antes do end_angle (AN4907, SPARK: FS_ETPU_SPARK_ERROR_MAX_DWELL_APPLIED, "the pulse ended sooner than at
// the end_angle"). Um teto fixo abaixo do dwell pedido adianta a faisca em todo ciclo: com 5 ms e os 6,3 ms do
// OpenEMS a 9 V e 500 rpm, ~1,3 ms (~4 graus). O teto acompanha o pedido, como o watchdog de dwell do OpenEMS
// (ecu_sched.cpp, TD x 1,4), com folga minima de 2 ms para desaceleracao dentro do dwell (o dwell e agendado
// por angulo com a velocidade do dente), e limite absoluto de 9 ms (decisao do projeto): bobina presa (motor
// parando no meio do dwell) nunca carrega mais que 9 ms. O teto do pedido no OpenEMS (kMaxDwellTimeMs = 8 ms)
// fica abaixo, entao o limite nunca corta um pedido valido; perto dos 8 ms a folga cai para 1 ms.
inline constexpr uint32_t kDwellMaxCeilUs = 9000u;
inline constexpr uint32_t kDwellMaxSlackUs = 2000u;
constexpr uint32_t dwell_max_tcr1(uint32_t dwell_tcr1) noexcept {
    const uint64_t prop = static_cast<uint64_t>(dwell_tcr1) * 7u / 5u;
    const uint64_t slack = static_cast<uint64_t>(dwell_tcr1) + us_to_tcr1(kDwellMaxSlackUs);
    const uint64_t want = prop > slack ? prop : slack;
    const uint64_t ceil = us_to_tcr1(kDwellMaxCeilUs);
    return static_cast<uint32_t>(want > ceil ? ceil : want);
}

// ---- multi-spark ---------------------------------------------------------------------------------------------
// Cada faisca extra do SPARK e OFF (pausa) e depois ON (carga da bobina) a partir da faisca anterior
// (etpuc_spark.c, SPARK_ScheduleMultiPulse_NoReturn: ertb = erta + off; erta = ertb + on), a mesma ordem do
// backend do STM32 (ecu_sched.cpp: pausa de 1 grau, depois inter_dwell).
//   - carga: o inter_dwell do OpenEMS, nunca abaixo de kMsparkMinChargeUs (piso da E83; o do OpenEMS e 2,8 ms
//     a 12 V e cai com a tensao);
//   - pausa: 1 grau de virabrequim no periodo de dente atual (dente = 6 graus), como no STM32;
//   - contagem: a maior ate 3 em que a ultima faisca fica antes de atdc_limit_deg depois do PMS. A janela
//     comeca na faisca principal (avanco do cilindro, ja com o retardo) e o span e arredondado para cima, como
//     no STM32 (Y1). Sem periodo de dente, nenhuma extra.
inline constexpr uint32_t kMsparkMinChargeUs = 3000u;
struct MsparkPlan {
    uint8_t count;
    uint32_t on_tcr1;
    uint32_t off_tcr1;
};
constexpr MsparkPlan mspark_plan(uint8_t count, uint32_t inter_dwell_sched, uint32_t atdc_limit_deg,
                                 int32_t spark_advance_x10, uint32_t tooth_tcr1) noexcept {
    if (count == 0u || tooth_tcr1 == 0u) { return {0u, 0u, 0u}; }
    if (count > 3u) { count = 3u; }
    uint32_t on = sched_to_tcr1(inter_dwell_sched);
    if (on < us_to_tcr1(kMsparkMinChargeUs)) { on = us_to_tcr1(kMsparkMinChargeUs); }
    uint32_t off = tooth_tcr1 / 6u;
    if (off == 0u) { off = 1u; }
    const int32_t window_x10 =
        spark_advance_x10 + static_cast<int32_t>(atdc_limit_deg == 0u ? 18u : atdc_limit_deg) * 10;
    const uint64_t step = static_cast<uint64_t>(on) + off;
    uint8_t n = 0u;
    for (uint8_t k = 1u; k <= count; ++k) {
        const uint64_t span_x10 = (step * k * 60u + tooth_tcr1 - 1u) / tooth_tcr1;
        if (static_cast<int64_t>(span_x10) >= window_x10) { break; }
        n = k;
    }
    return {n, on, off};
}

// ---- estado --------------------------------------------------------------------------------------------------
// Estado de posicao do eTPU (FS_ETPU_ENG_POS_*) -> valor de ems::drv::SyncState (0 WAIT_GAP, 1 HALF_SYNC,
// 2 FULL_SYNC, 3 LOSS_OF_SYNC, 4 PRE_FULL_SYNC). SEEK depois de um ERR_STALL ainda nao reconhecido vira
// LOSS_OF_SYNC, como no plano (LOSS_OF_SYNC -> SEEK apos ERR_STALL).
constexpr uint8_t sync_state_from_eng_pos(uint8_t eng_pos, bool stall_latched) noexcept {
    switch (eng_pos) {
    case 1u: return 1u;   // FIRST_HALF_SYNC -> HALF_SYNC
    case 2u: return 4u;   // PRE_FULL_SYNC   -> PRE_FULL_SYNC
    case 3u: return 2u;   // FULL_SYNC       -> FULL_SYNC
    default: return stall_latched ? 3u : 0u;  // SEEK
    }
}
// tooth_counter_gap do CRANK (1..TEETH_TILL_GAP) -> tooth_index do OpenEMS (0..57). 0 = fora de contagem.
constexpr uint16_t tooth_index_from_counter(uint8_t counter_gap) noexcept {
    return (counter_gap == 0u || counter_gap > TEETH_TILL_GAP) ? 0u : static_cast<uint16_t>(counter_gap - 1u);
}

// ---- came ----------------------------------------------------------------------------------------------------
// Item do log do CAM: angulo do TCR2 nos 24 bits baixos, bit 24 = 1 na borda de subida
// (FS_ETPU_CAM_LOG_TRANS_RISING).
inline constexpr uint32_t kCamLogRising = 1u << 24;
inline constexpr uint32_t kCamLogAngle = 0x00FFFFFFu;

enum class CamDecode : uint8_t { kSync, kNoEdge, kNoise };
struct CamResult {
    CamDecode kind;
    int32_t tcr2_adjustment;  // valido so com kSync: angulo de TCR2 do dente em que o log termina
};
// O log cobre teeth_per_sync = 1 volta, de uma falha a outra (CRANK em PRE_FULL_SYNC). Padrao do OpenEMS: uma
// borda de came por ciclo de 720 graus, na volta PHASE_A quando ref_half = 0.
//   - exatamente 1 borda na polaridade usada: a volta registrada e a de referencia; o dente em que o log
//     termina abre a outra volta: PHASE_B (tooth0 + 360) se ref_half = 0, PHASE_A (tooth0) se 1.
//   - 0 bordas: nao sincroniza (com came ausente a volta errada pareceria valida); o CRANK reinicia o log e a
//     volta seguinte traz a borda.
//   - mais de 1: ruido; nao sincroniza.
// [BANCADA] O padrao real do came da E83 ainda nao foi medido; se tiver mais de uma borda por ciclo, esta
// funcao muda (e so ela).
constexpr CamResult decode_cam_log(const uint32_t* log, uint32_t count, bool falling, int32_t tooth0_tcr2,
                                   uint8_t ref_half) noexcept {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        const bool rising = (log[i] & kCamLogRising) != 0u;
        if (rising != falling) { ++n; }
    }
    if (n == 0u) { return {CamDecode::kNoEdge, 0}; }
    if (n > 1u) { return {CamDecode::kNoise, 0}; }
    // Volta registrada = referencia. ref_half = 0: referencia e PHASE_A, que comeca em tooth0; o dente seguinte
    // a falha abre PHASE_B (tooth0 + 360). ref_half = 1: o contrario.
    const int32_t next = ref_half == 0u ? tooth0_tcr2 + kRevTicks : tooth0_tcr2;
    return {CamDecode::kSync, wrap(next, kCycleTicks)};
}

// ---- conferencia da fase do came em FULL_SYNC -------------------------------------------------------------------
// A fase e decidida uma vez, em PRE_FULL_SYNC. Se a borda usada ali era espuria, tudo fica 360 graus trocado.
// Em FULL_SYNC cada borda ativa tem de cair na volta de referencia. A fase e dada como errada depois de
// kPhaseBadLimit bordas na outra volta, em ciclos seguidos e na mesma posicao, sem borda certa no meio. Came
// ausente nao conta; borda a menos de 12 graus da falha nao decide (VVT ou jitter podem leva-la para o outro
// lado). [BANCADA] posicao real do came em relacao a falha: se ficar toda dentro dessa margem, nao ha conferencia.
inline constexpr int32_t kPhaseMarginTicks = 200;   // 12 graus
inline constexpr uint8_t kPhaseBadLimit = 3u;
enum class EdgeHalf : uint8_t { kGood, kBad, kAmbiguous };
// pos = posicao no ciclo (tcr2_in_cycle); tooth0_tcr2 e ref_half sao os do set_sync.
constexpr EdgeHalf phase_edge_half(int32_t pos, int32_t tooth0_tcr2, uint8_t ref_half) noexcept {
    const int32_t rel = wrap(pos - tooth0_tcr2, kCycleTicks);
    const int32_t in_rev = rel % kRevTicks;
    if (in_rev < kPhaseMarginTicks || in_rev > kRevTicks - kPhaseMarginTicks) { return EdgeHalf::kAmbiguous; }
    return (rel < kRevTicks) == (ref_half == 0u) ? EdgeHalf::kGood : EdgeHalf::kBad;
}
struct PhaseCheck {
    uint32_t last_bad;   // TCR2 (24 bits) da ultima borda errada contada
    uint8_t bad;         // bordas erradas seguidas
};
// Conta uma borda ativa; true = fase errada confirmada. tcr2 = valor cru do log.
constexpr bool phase_check_edge(PhaseCheck& s, EdgeHalf h, uint32_t tcr2) noexcept {
    if (h == EdgeHalf::kAmbiguous) { return false; }
    if (h == EdgeHalf::kGood) { s.bad = 0u; return false; }
    if (s.bad != 0u) {
        const int32_t d = static_cast<int32_t>((tcr2 - s.last_bad) & 0xFFFFFFu);
        if (d < kRevTicks) { return false; }  // mesmo ciclo, ou a mesma borda lida duas vezes
        const bool next_cycle = d >= kCycleTicks - kPhaseMarginTicks && d <= kCycleTicks + kPhaseMarginTicks;
        s.bad = next_cycle ? static_cast<uint8_t>(s.bad + 1u) : 1u;
    } else {
        s.bad = 1u;
    }
    s.last_bad = tcr2;
    return s.bad >= kPhaseBadLimit;
}

// ---- prime (primeira injecao no estilo da MS42) ----------------------------------------------------------------
// Funktionsrahmen da MS42 (cap. 2, 2.2.1.1.1): a primeira injecao sai no evento de sincronismo do virabrequim,
// em grupo, e o nivel do came naquele instante escolhe o grupo. Aqui: depois da falha (CRANK fora de SEEK), o
// angulo de motor e conhecido a menos de 360 graus; o nivel do came resolve a volta se o came for de nivel
// (meia lua). Sem essa garantia ([BANCADA]), os 4 injetores.
// PMS de compressao por cilindro do adaptador (cilindro c = FUEL_{c+1} do etpu_init.c), em graus.
inline constexpr int32_t kCylTdcDeg[4] = {TDC1_DEG, TDC2_DEG, TDC3_DEG, TDC4_DEG};
enum class PrimeCamLevel : uint8_t {
    kUnknown = 0,       // nivel do came nao diz a volta (came estreito, ou ainda nao medido): os 4
    kHighIsPhaseA = 1,  // nivel alto na falha = volta PHASE_A (dente 0 em tooth0)
    kHighIsPhaseB = 2,  // nivel alto na falha = volta PHASE_B (dente 0 em tooth0 + 360)
};
// Angulo de motor (0,1 grau, [0, 7200)) do dente de indice tooth_idx (0..57 a partir da falha) na volta dada.
constexpr int32_t crank_angle_x10(int32_t tooth0x10, uint16_t tooth_idx, bool phase_a) noexcept {
    return wrap(tooth0x10 + static_cast<int32_t>(tooth_idx) * 60 + (phase_a ? 0 : 3600), 7200);
}
// Cilindros cuja admissao (PMS de compressao - 360) comeca em (angulo, angulo + 360]: sempre dois, porque as
// admissoes estao a 180 graus uma da outra. Sao os que aspiram primeiro o combustivel posto agora na valvula
// fechada; o que ja esta em admissao fica de fora e recebe a primeira injecao sequencial.
constexpr uint8_t prime_group_mask(int32_t angle_x10) noexcept {
    uint8_t m = 0u;
    for (uint8_t c = 0u; c < 4u; ++c) {
        const int32_t intake = wrap(kCylTdcDeg[c] * 10 - 3600, 7200);
        const int32_t ahead = wrap(intake - angle_x10, 7200);
        if (ahead > 0 && ahead <= 3600) { m = static_cast<uint8_t>(m | (1u << c)); }
    }
    return m;
}
constexpr uint8_t prime_mask(PrimeCamLevel cfg, bool cam_high, int32_t tooth0x10, uint16_t tooth_idx) noexcept {
    if (cfg == PrimeCamLevel::kUnknown) { return 0x0Fu; }
    const bool phase_a = cam_high == (cfg == PrimeCamLevel::kHighIsPhaseA);
    return prime_group_mask(crank_angle_x10(tooth0x10, tooth_idx, phase_a));
}

// ---- pads do SIU e eMIOS (MPC5565 RM, cap. 6 e 16) -------------------------------------------------------------
// Saida do canal ch do eTPU A no pad SIU_PCR[pcr] com PA = pa (tabelas 6-69 a 6-86; so os pads do eTPU A).
constexpr bool pad_routes_etpua(uint16_t pcr, uint8_t pa, uint8_t ch) noexcept {
    if (pcr >= 114u && pcr <= 117u) {
        if (pa == 1u || pa == 3u) { return ch == pcr - 114u; }
        return pa == 2u && ch == pcr - 114u + 12u;
    }
    if (pcr >= 118u && pcr <= 125u) {
        if (pa == 1u) { return ch == pcr - 114u; }
        return pa == 2u && ch == pcr - 114u + 12u;
    }
    if (pcr >= 126u && pcr <= 145u) { return pa == 1u && ch == pcr - 114u; }
    if (pcr >= 179u && pcr <= 188u) { return pa == 2u && ch == pcr - 179u; }
    return false;
}
inline constexpr uint32_t kSiuBase = 0xC3F90000u;
inline constexpr uint32_t kEmiosBase = 0xC3FA0000u;
// SIU_PCRn (16 bits): PA nos bits 3..5 (0 = MSB), OBE bit 6, IBE bit 7.
inline constexpr uint16_t kPcrObe = 0x0200u;
inline constexpr uint16_t kPcrIbe = 0x0100u;
constexpr uint16_t pcr_pa(uint8_t pa) noexcept { return static_cast<uint16_t>((pa & 7u) << 10); }
constexpr uint32_t siu_pcr_offset(uint16_t n) noexcept { return 0x40u + 2u * n; }   // PCR114 = 0x124
constexpr uint32_t siu_gpdo_offset(uint16_t n) noexcept { return 0x600u + n; }
// eMIOS: MCR, canal n em 0x20 + 0x20 n; dentro do canal CADR 0x0, CCR 0xC, CSR 0x10.
constexpr uint32_t emios_uc_offset(uint8_t n, uint32_t reg) noexcept { return 0x20u + 0x20u * n + reg; }
inline constexpr uint32_t kEmiosCadr = 0x0u;
inline constexpr uint32_t kEmiosCcr = 0xCu;
inline constexpr uint32_t kEmiosCsr = 0x10u;
inline constexpr uint32_t kEmiosMcrGpren = 1u << 26;                                     // bit 5
constexpr uint32_t emios_mcr_gpre(uint32_t div) noexcept { return ((div - 1u) & 0xFFu) << 8; }  // bits 16..23
inline constexpr uint32_t kEmiosCcrUcpren = 1u << 25;   // bit 6, UCPRE = 00 (/1)
inline constexpr uint32_t kEmiosCcrFen = 1u << 17;      // bit 14
inline constexpr uint32_t kEmiosCcrBslInternal = 3u << 9;  // bits 21..22 = 11
inline constexpr uint32_t kEmiosModeMcUpInternal = 0x10u;  // 0b0010000 (tabela 16-23)
inline constexpr uint32_t kEmiosCsrClear = 0x80008001u;    // OVR, OVFL, FLAG (w1c)
// Divisor do prescaler global para 1 us por tick do eMIOS (contador de 24 bits: 16 s, folga para 30 ms).
inline constexpr uint32_t kEmiosDiv1us = kTbHz / 1000000u;
static_assert(kEmiosDiv1us >= 1u && kEmiosDiv1us <= 256u, "GPRE tem 8 bits");

}  // namespace e83::port
