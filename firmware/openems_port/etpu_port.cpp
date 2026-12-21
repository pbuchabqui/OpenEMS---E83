/*
 * Adaptador eTPU da E83 para o contrato de fonte de angulo (drv/ckp.h) e de agendador de saida
 * (engine/ecu_sched.h) do OpenEMS. Substitui o backend TIM5 (ckp.cpp e ecu_sched.cpp), que fica fora do build.
 * NAO EXECUTADO: compilado e linkado (link_openems.sh); a camada pura (etpu_port_math.h) e testada no host.
 *
 * Modelo (plano do GPEC2A, "Contratos", e AN4907/AN4908): o eTPU decodifica a roda (CRANK), registra o came
 * (CAM) e gera injecao e centelha por angulo (FUEL, SPARK). A CPU:
 *   - no IRQ do CRANK (INTC 68): em PRE_FULL_SYNC, decodifica o log do came e chama fs_etpu_crank_set_sync;
 *     em FULL_SYNC (1 IRQ por ciclo), mede o ciclo de 720 graus para o RPM volta a volta;
 *   - no laco (chamadas do OpenEMS): le o estado para o CkpSnapshot e reescreve os parametros de FUEL e SPARK
 *     quando o calculo muda (commit_calibration).
 *
 * Dono unico do estado do eTPU: fs_etpu_crank_get_states e fs_etpu_cam_get_states ZERAM os flags de erro no
 * eTPU. O do CRANK os acumula (|=) na struct passada; o do CAM sobrescreve (=). Todas as leituras passam por
 * refresh(), com MSR[EE] = 0, sobre uma so struct persistente; cada consumidor limpa so o bit que tratou, e o
 * erro do CAM e tratado no proprio refresh(). Assim nenhum leitor come o ERR_STALL de outro. As escritas em FUEL/SPARK so acontecem no contexto do laco (nunca no IRQ).
 *
 * Unidades: o OpenEMS manda tempos em ticks de 62,5 MHz e angulos em 0,1 grau; o relogio do motor
 * (engine_ticks) e derivado do TB, na mesma unidade. Diagnosticos que o OpenEMS subtrai de engine_ticks()
 * (g_diag_last_*_edge_tick) recebem engine_ticks() do momento em que a CPU viu a mudanca, nunca um TCR1.
 *
 * Diferencas de comportamento em relacao ao backend TIM5 (todas no plano, Artefatos):
 *   - sem pre-sincronismo: injecao e centelha so com FULL_SYNC (o eTPU nao gera saida antes); a partida
 *     perde as voltas de wasted spark e injecao simultanea;
 *   - prime pulse e teste de saidas (bancada) sao no-op contados; nao reiniciam o chip, porque vem de comando
 *     da UI;
 *   - corte por cilindro = generation_disable do canal (o pulso em curso termina), como o contrato pede;
 *   - multi-spark: carga entre faiscas de pelo menos 3 ms (piso da E83, acima do 2,8 ms a 12 V do OpenEMS),
 *     pausa de 1 grau e limite ATDC como no STM32, calculados por cilindro a cada commit (mspark_plan);
 *   - a janela do came (ckp_set_decoder_config) e o skip apos silencio nao tem equivalente e sao ignorados;
 *   - diagnosticos so do backend de software (fila, osciloscopio, contadores de pino) devolvem zero.
 */
#include <cstdint>

#include "drv/ckp.h"
#include "engine/calibration.h"
#include "engine/ecu_sched.h"
#include "engine/ecu_sched_internal.h"
#include "engine/engine_config.h"
#include "hal/timer.h"

#include "etpu_port_math.h"

extern "C" {
#include "etpu_e83.h"
#include "intc.h"
#include "timebase.h"
}

namespace port = e83::port;
namespace si = ems::engine::sched_internal;

namespace {

constexpr uint32_t kCrankIrqPriority = 12u;  // acima do resto; o DEC (base de tempo) nao passa pelo INTC
constexpr uint8_t kEngPosSeek = FS_ETPU_ENG_POS_SEEK;
constexpr uint8_t kEngPosHalf = FS_ETPU_ENG_POS_FIRST_HALF_SYNC;
constexpr uint8_t kEngPosPre = FS_ETPU_ENG_POS_PRE_FULL_SYNC;
constexpr uint8_t kEngPosFull = FS_ETPU_ENG_POS_FULL_SYNC;
// Piso de partida do contrato (ckp_crank_active): ~130 rpm = dente de 7,7 ms.
constexpr uint32_t kCrankFloorTcr1 =
    static_cast<uint32_t>(10ull * 60u * port::kTcr1Hz / port::kTeethPerRev / 1300u);  // 64 bits: 2,4e10 nao cabe
static_assert(kCrankFloorTcr1 == 307692u, "piso de partida: 130 rpm = 307692 ticks de TCR1 por dente");
// Sem mudanca no CRANK por mais que isto (ticks do agendador): virabrequim parado.
constexpr uint32_t kActivityTimeoutSched = port::kSchedHz / 10u;  // 100 ms

struct spark_instance_t* const kSpark[4] = {&spark_1_instance, &spark_2_instance, &spark_3_instance,
                                            &spark_4_instance};
struct fuel_instance_t* const kFuel[4] = {&fuel_1_instance, &fuel_2_instance, &fuel_3_instance,
                                          &fuel_4_instance};

// ---- estado do eTPU (dono unico: refresh) ----
struct crank_states_t g_crank;
struct cam_states_t g_cam;
bool s_stall_latched = false;
uint8_t s_prev_state = 0xFFu;
uint32_t s_prev_period = 0u;
uint8_t s_prev_counter = 0xFFu;
uint8_t s_prev_cam_idx = 0u;
uint8_t s_prev_cycle_counter = 0u;

// ---- sincronismo e came ----
int32_t s_sync_x10 = 0;          // angulo de motor do dente 0 usado no ultimo set_sync (0,1 grau)
bool s_cmp_falling = false;      // tim5_ic_set_capture_polarity
bool s_ckp_polarity_mismatch = false;
uint8_t s_cmp_ref_half = ems::engine::cfg::kCmpRefHalf;
uint8_t s_cmp_tooth_tol = 3u;
uint32_t s_cmp_glitch_count = 0u;
uint32_t s_cam_lost_count = 0u;
volatile uint16_t s_cam_edge_x10 = 0u;
volatile uint32_t s_cam_edge_seq = 0u;
volatile uint32_t s_cycle_tick = 0u;
volatile uint8_t s_cycle_samples = 0u;
volatile uint32_t s_instant_rpm_x10 = 0u;
ems::drv::CkpIsrDiag s_isr_diag = {0u, 0u, 0u, 0u};
int32_t s_etpu_init_err = -1;    // -1 = ECU_Hardware_Init nao rodou

// ---- saidas ----
struct Applied {
    bool valid;
    bool allowed;
    int32_t angle;
    uint32_t time;
    uint8_t multi;
    uint32_t multi_on;
    uint32_t multi_off;
};
Applied s_fuel_applied[4];
Applied s_spark_applied[4];
uint8_t s_inj_inhibit = 0u;
uint8_t s_ign_inhibit = 0u;
uint8_t s_mspark_count = 0u;           // pedido do OpenEMS (0..3)
uint32_t s_mspark_inter_dwell = 0u;    // ticks do agendador
uint32_t s_mspark_atdc_deg = 18u;
bool s_pw_lock_next = false;
bool s_pw_locked = false;
uint32_t s_hsr_busy_count = 0u;
uint32_t s_skipped_bench_pulses = 0u;

inline int32_t tooth0_now_x10() noexcept {
    return port::tooth0_x10(ems::engine::cfg::g_eng_cfg.trigger_tooth0_engine_deg, ems::engine::trigger_fine_x10);
}

// Le CRANK e CAM (acumulando erros) e atualiza os contadores de atividade. Chamar com MSR[EE] = 0.
void refresh() noexcept {
    fs_etpu_crank_get_states(&crank_instance, &g_crank);
    fs_etpu_cam_get_states(&cam_instance, &g_cam);
    if ((g_crank.error & FS_ETPU_CRANK_ERR_STALL) != 0u) { s_stall_latched = true; }
    if (g_crank.eng_pos_state != kEngPosSeek) { s_stall_latched = false; }
    const uint32_t now = ems::hal::engine_ticks();
    // Atividade: cada mudanca vista conta como (pelo menos) uma borda. Cota inferior das bordas reais: o
    // etb_autocal so precisa de ">= 3" para recusar a varredura com o motor girando.
    if (g_crank.state != s_prev_state || g_crank.last_tooth_period != s_prev_period ||
        g_crank.tooth_counter_cycle != s_prev_counter) {
        if (s_prev_state != 0xFFu) {
            ems::drv::g_diag_isr_count = ems::drv::g_diag_isr_count + 1u;
            ems::drv::g_diag_last_ckp_edge_tick = now;
        }
        s_prev_state = g_crank.state;
        s_prev_period = g_crank.last_tooth_period;
        s_prev_counter = g_crank.tooth_counter_cycle;
    }
    // Came em FULL_SYNC. O CRANK zera o log no inicio de cada ciclo (link_cam) e o eTPU copia log_idx para
    // log_count. Novo ciclo desde a ultima leitura = tooth_counter_cycle voltou ou log_idx recuou. Com uma
    // borda por ciclo, log_idx fica em 1 quase o ciclo todo: sem a volta do contador, um reset seguido de borda
    // nova entre duas leituras passaria despercebido. Num ciclo novo, primeiro o fim do ciclo anterior que
    // ainda nao foi sobrescrito ([max(prev, idx), log_count)), depois o ciclo atual ([0, idx)). Janela de
    // microssegundos entre a volta do contador e o reset do CAM: a leitura nela repete uma borda (mesmo
    // angulo), sem perder nenhuma.
    if (g_crank.eng_pos_state == kEngPosFull) {
        const uint8_t idx = g_cam.log_idx <= CAM_LOG_SIZE ? g_cam.log_idx : CAM_LOG_SIZE;
        const uint8_t cnt = g_cam.log_count <= CAM_LOG_SIZE ? g_cam.log_count : CAM_LOG_SIZE;
        const bool new_cycle = g_crank.tooth_counter_cycle < s_prev_cycle_counter || idx < s_prev_cam_idx;
        auto take = [now](uint8_t i) noexcept {
            const uint32_t item = cam_instance.cpba_log[i];
            const bool rising = (item & port::kCamLogRising) != 0u;
            if (rising != s_cmp_falling) {
                s_cam_edge_x10 = port::cam_edge_x10(static_cast<int32_t>(item & port::kCamLogAngle),
                                                    port::x10_to_tcr2(s_sync_x10));
                s_cam_edge_seq = s_cam_edge_seq + 1u;
            }
            ems::drv::g_diag_cmp_isr_count = ems::drv::g_diag_cmp_isr_count + 1u;
            ems::drv::g_diag_last_cmp_edge_tick = now;
        };
        if (new_cycle) {
            for (uint8_t i = s_prev_cam_idx > idx ? s_prev_cam_idx : idx; i < cnt; ++i) { take(i); }
            for (uint8_t i = 0u; i < idx; ++i) { take(i); }
        } else {
            for (uint8_t i = s_prev_cam_idx; i < idx; ++i) { take(i); }
        }
        s_prev_cam_idx = idx;
    } else {
        s_prev_cam_idx = g_cam.log_idx <= CAM_LOG_SIZE ? g_cam.log_idx : CAM_LOG_SIZE;
    }
    s_prev_cycle_counter = g_crank.tooth_counter_cycle;
    if ((g_cam.error & FS_ETPU_CAM_ERROR_ZERO_TRANS) != 0u) {
        if (g_crank.eng_pos_state == kEngPosFull) { ++s_cam_lost_count; }
        g_cam.error = static_cast<uint8_t>(g_cam.error & ~FS_ETPU_CAM_ERROR_ZERO_TRANS);
    }
}

// IRQ do CRANK: mudanca de estado de posicao e, em FULL_SYNC, uma vez por ciclo (AN4907).
void crank_isr() {
    const uint32_t t0 = ems::hal::engine_ticks();
    bool decode = false;
    fs_etpu_clear_chan_interrupt_flag(ETPU_CH_CRANK);
    refresh();
    switch (g_crank.eng_pos_state) {
    case kEngPosPre: {
        decode = true;
        uint32_t log[CAM_LOG_SIZE];
        const uint32_t n = g_cam.log_idx <= CAM_LOG_SIZE ? g_cam.log_idx : CAM_LOG_SIZE;
        for (uint32_t i = 0u; i < n; ++i) { log[i] = cam_instance.cpba_log[i]; }
        const int32_t t0x10 = tooth0_now_x10();
        const port::CamResult r =
            port::decode_cam_log(log, n, s_cmp_falling, port::x10_to_tcr2(t0x10), s_cmp_ref_half);
        if (r.kind == port::CamDecode::kSync) {
            s_sync_x10 = t0x10;
            fs_etpu_crank_set_sync(&crank_instance, static_cast<uint24_t>(r.tcr2_adjustment));
        } else if (r.kind == port::CamDecode::kNoise) {
            ++s_cmp_glitch_count;
        }
        // kNoEdge: sem set_sync, o CRANK reinicia o log e tenta na volta seguinte.
        s_cycle_samples = 0u;
        break;
    }
    case kEngPosFull:
        // O 1o IRQ em FULL_SYNC e o da mudanca de estado (dente qualquer); o RPM so vale entre dois IRQs
        // por ciclo seguidos (mesmo dente, 720 graus).
        if (s_cycle_samples >= 2u) { s_instant_rpm_x10 = port::rpm_x10_from_cycle_sched(t0 - s_cycle_tick); }
        if (s_cycle_samples < 2u) { s_cycle_samples = static_cast<uint8_t>(s_cycle_samples + 1u); }
        s_cycle_tick = t0;
        break;
    default:
        s_cycle_samples = 0u;
        s_instant_rpm_x10 = 0u;
        break;
    }
    const uint32_t dt = ems::hal::engine_ticks() - t0;
    s_isr_diag.tooth_last = dt;
    if (dt > s_isr_diag.tooth_max) { s_isr_diag.tooth_max = dt; }
    if (decode) {
        s_isr_diag.gap_last = dt;
        if (dt > s_isr_diag.gap_max) { s_isr_diag.gap_max = dt; }
    }
}

bool synced() noexcept { return g_crank.eng_pos_state == kEngPosFull; }

// Reescreve FUEL e SPARK de cada cilindro so quando algo mudou. HSR ocupado (FS_ETPU_ERROR_TIMING): o valor
// fica pendente e vai no proximo commit. So no contexto do laco.
void apply_outputs(bool force_off) noexcept {
    const uint32_t msr = e83_irq_save();
    refresh();
    const bool on = synced() && !force_off;
    const uint32_t tooth_tcr1 = g_crank.last_tooth_period_norm;
    e83_irq_restore(msr);
    const int32_t shift = port::output_shift_x10(tooth0_now_x10(), s_sync_x10);
    const uint32_t pw = si::g_inj_pw_main_seq != 0u ? si::g_inj_pw_ticks : si::g_inj_pw_alt_ticks;
    for (uint8_t c = 0u; c < 4u; ++c) {
        // FUEL: fim da injecao a eoi_lead_deg antes do PMS de compressao (mesmo sinal do angle_normal_end).
        struct fuel_config_t fc = fuel_config;
        fc.angle_normal_end = port::fuel_end_tcr2(si::g_eoi_lead_deg, shift);
        fc.injection_time = port::sched_to_tcr1(pw);
        const bool fuel_on = on && ((s_inj_inhibit >> c) & 1u) == 0u;
        fc.generation_disable = fuel_on ? FS_ETPU_FUEL_GENERATION_ALLOWED : FS_ETPU_FUEL_GENERATION_DISABLED;
        Applied& fa = s_fuel_applied[c];
        if (!fa.valid || fa.allowed != fuel_on || fa.angle != fc.angle_normal_end) {
            fs_etpu_fuel_config(kFuel[c], &fc);  // escreve todos os parametros, sem HSR
            fa = {true, fuel_on, fc.angle_normal_end, fc.injection_time, 0u, 0u, 0u};
        } else if (fa.time != fc.injection_time) {
            if (fs_etpu_fuel_update_injection_time(kFuel[c], &fc) == FS_ETPU_ERROR_NONE) {
                fa.time = fc.injection_time;
            } else {
                ++s_hsr_busy_count;
            }
        }
        // SPARK: fim do dwell (centelha) no avanco menos o retardo do cilindro.
        struct single_spark_config_t ss = single_spark_config[0];
        ss.end_angle = port::spark_end_tcr2(si::g_advance_x10, si::g_cyl_retard_x10[c], shift);
        ss.dwell_time = port::sched_to_tcr1(si::g_dwell_ticks);
        const port::MsparkPlan mp =
            port::mspark_plan(s_mspark_count, s_mspark_inter_dwell, s_mspark_atdc_deg,
                              si::g_advance_x10 - si::g_cyl_retard_x10[c], tooth_tcr1);
        ss.multi_pulse_count = mp.count;
        struct spark_config_t sc = spark_config;
        sc.p_single_spark_config = &ss;
        if (mp.count != 0u) {
            sc.multi_on_time = mp.on_tcr1;
            sc.multi_off_time = mp.off_tcr1;
        }
        const bool spark_on = on && ((s_ign_inhibit >> c) & 1u) == 0u;
        sc.generation_disable = spark_on ? FS_ETPU_SPARK_GENERATION_ALLOWED : FS_ETPU_SPARK_GENERATION_DISABLED;
        Applied& sa = s_spark_applied[c];
        if (!sa.valid || sa.allowed != spark_on || sa.angle != ss.end_angle || sa.time != ss.dwell_time ||
            sa.multi != mp.count || sa.multi_on != mp.on_tcr1 || sa.multi_off != mp.off_tcr1) {
            if (fs_etpu_spark_config(kSpark[c], &sc) == FS_ETPU_ERROR_NONE) {
                sa = {true, spark_on, ss.end_angle, ss.dwell_time, mp.count, mp.on_tcr1, mp.off_tcr1};
            } else {
                ++s_hsr_busy_count;
            }
        }
    }
}

}  // namespace

// ===================================================================== hal/timer.h
namespace ems::hal {
uint32_t engine_ticks() noexcept { return port::tb_to_sched(e83_tb_read()); }

// A polaridade do CRANK e fixa no etpu_init.c (crank_instance e const; trocar exige reiniciar o canal e
// realocar a SDM): so se registra a divergencia. A do came vale na decodificacao (o CAM registra as duas).
void tim5_ic_set_capture_polarity(bool ckp_falling, bool cmp_falling) noexcept {
    s_cmp_falling = cmp_falling;
    s_ckp_polarity_mismatch =
        ckp_falling != (crank_instance.polarity == FS_ETPU_CRANK_FM0_USE_TRANS_FALLING);
}
}  // namespace ems::hal

// ===================================================================== drv/ckp.h
namespace ems::drv {

volatile uint32_t g_diag_isr_count;
volatile uint32_t g_diag_cmp_isr_count;
volatile uint32_t g_diag_last_ckp_edge_tick;
volatile uint32_t g_diag_last_cmp_edge_tick;
// So do decodificador por software: ficam em zero (slots do protocolo mantidos).
volatile uint32_t g_dbg_tc_gap;
volatile uint32_t g_dbg_tc_spike;
volatile uint32_t g_dbg_tc_normal;
volatile uint32_t g_dbg_gap_accepted;
volatile uint32_t g_dbg_gap_premature;
volatile uint32_t g_dbg_gap_last_tc;
volatile uint32_t g_dbg_loss_missing_gap;
volatile uint32_t g_dbg_loss_stall;  // este conta: ERR_STALL do CRANK visto por ckp_stall_poll
volatile uint32_t g_dbg_loss_avg;
volatile uint32_t g_dbg_loss_delta;
volatile uint32_t g_dbg_loss_histogram;
volatile uint32_t g_dbg_loss_wrap;
volatile uint32_t g_dbg_loss_hist_mn;
volatile uint32_t g_dbg_loss_hist_mx;
volatile uint32_t g_dbg_skip_after_silence;
volatile uint32_t g_scope_ckp_ts[64];
volatile uint8_t g_scope_ckp_idx;
volatile uint32_t g_scope_cmp_ts[8];
volatile uint8_t g_scope_cmp_idx;

CkpSnapshot ckp_snapshot() noexcept {
    const uint32_t msr = e83_irq_save();
    refresh();
    CkpSnapshot s{};
    const uint8_t pos = g_crank.eng_pos_state;
    s.state = static_cast<SyncState>(port::sync_state_from_eng_pos(pos, s_stall_latched));
    if (pos != kEngPosSeek) {
        // Periodo normalizado: no dente da falha o eTPU ja divide pelo numero de dentes do vao.
        s.tooth_period_ns = port::tcr1_to_ns(g_crank.last_tooth_period_norm);
        s.rpm_x10 = port::rpm_x10_from_tooth_tcr1(g_crank.last_tooth_period_norm);
        s.tooth_index = port::tooth_index_from_counter(g_crank.tooth_counter_gap);
    }
    if (pos == kEngPosFull) {
        const int32_t tcr2 = static_cast<int32_t>(eTPU->TB2R_A.R & 0xFFFFFFu);
        s.phase_A = port::phase_a_from_tcr2(tcr2, port::x10_to_tcr2(s_sync_x10));
        s.cmp_confirms = 2u;  // FULL_SYNC do eTPU so vem com o came decodificado
    }
    e83_irq_restore(msr);
    return s;
}

CkpIsrDiag ckp_isr_diag() noexcept { return s_isr_diag; }
void ckp_isr_diag_reset() noexcept {
    s_isr_diag.tooth_max = 0u;
    s_isr_diag.gap_max = 0u;
}
uint32_t ckp_get_cmp_glitch_count() noexcept { return s_cmp_glitch_count; }
uint32_t ckp_get_cam_lost_count() noexcept { return s_cam_lost_count; }
void ckp_set_cmp_tooth_tol(uint8_t teeth) noexcept { s_cmp_tooth_tol = teeth == 0u ? 3u : teeth; }
uint8_t ckp_get_cmp_tooth_tol() noexcept { return s_cmp_tooth_tol; }
uint32_t ckp_get_cam_edge(uint16_t* angle_x10) noexcept {
    const uint32_t msr = e83_irq_save();
    if (angle_x10 != nullptr) { *angle_x10 = s_cam_edge_x10; }
    const uint32_t seq = s_cam_edge_seq;
    e83_irq_restore(msr);
    return seq;
}
uint8_t ckp_get_cmp_ref_tooth() noexcept {
    return s_cam_edge_seq == 0u ? 0xFFu : static_cast<uint8_t>(s_cam_edge_x10 / 60u);
}
uint32_t ckp_instant_rpm_x10() noexcept { return s_instant_rpm_x10; }

bool ckp_stall_poll(uint32_t) noexcept {
    const uint32_t msr = e83_irq_save();
    refresh();
    const bool stall = (g_crank.error & FS_ETPU_CRANK_ERR_STALL) != 0u;
    if (stall) {
        g_crank.error = static_cast<uint8_t>(g_crank.error & ~FS_ETPU_CRANK_ERR_STALL);
        g_dbg_loss_stall = g_dbg_loss_stall + 1u;
        s_instant_rpm_x10 = 0u;
    }
    e83_irq_restore(msr);
    return stall;
}

// Sincronizado (meio ou pleno) ou dentes chegando acima do piso de partida, com atividade recente.
bool ckp_crank_active(uint32_t now_ticks) noexcept {
    const uint32_t msr = e83_irq_save();
    refresh();
    const bool any_sync = g_crank.eng_pos_state != kEngPosSeek;
    const bool recent = g_diag_last_ckp_edge_tick != 0u &&
                        (now_ticks - g_diag_last_ckp_edge_tick) < kActivityTimeoutSched;
    const bool fast = g_crank.last_tooth_period != 0u && g_crank.last_tooth_period <= kCrankFloorTcr1;
    e83_irq_restore(msr);
    return any_sync || (recent && fast);
}
bool ckp_engine_still(uint32_t now_ticks) noexcept {
    return ckp_snapshot().rpm_x10 == 0u && !ckp_crank_active(now_ticks);
}

// skip_pulses_after_gap e janela do came: sem equivalente no eTPU (a AN4907 tem update_cam_window, que esta
// biblioteca nao traz). Ignorados; ver o cabecalho.
void ckp_set_decoder_config(uint8_t, uint8_t, uint8_t) noexcept {}
void ckp_set_cmp_ref_half(uint8_t ref_half) noexcept { s_cmp_ref_half = ref_half != 0u ? 1u : 0u; }

}  // namespace ems::drv

// ===================================================================== engine/ecu_sched_internal.h
namespace ems::engine::sched_internal {
volatile int32_t g_advance_x10;
volatile int16_t g_cyl_retard_x10[4];
volatile uint32_t g_dwell_ticks;
volatile uint32_t g_inj_pw_ticks;
volatile uint32_t g_inj_pw_alt_ticks;
volatile uint8_t g_inj_pw_main_seq = 1u;
volatile uint32_t g_eoi_lead_deg = ems::engine::cfg::kDefaultEoiLeadDeg;
volatile uint8_t g_presync_inj_mode;
volatile uint8_t g_knock_sequential;
}  // namespace ems::engine::sched_internal

// ===================================================================== engine/ecu_sched.h
extern "C" {

// Sobe o eTPU e liga o IRQ do CRANK. CAM e KNOCK tem CIE ligado no etpu_init.c, mas a fonte no INTC fica com
// prioridade 0 (nao interrompe): o adaptador le o CAM por estado, e o KNOCK ainda nao tem consumidor.
// [BANCADA] os pads (SIU_PCR) de CRANK/CAM/FUEL/SPARK ainda nao sao configurados: depende da matriz de pinos.
void ECU_Hardware_Init(void) {
    s_etpu_init_err = e83_etpu_init();
    if (s_etpu_init_err != 0) { return; }
    if (e83_intc_install(ETPU_A_INTC_SOURCE(ETPU_CH_CRANK), crank_isr, kCrankIrqPriority) != E83_INTC_OK) {
        s_etpu_init_err = -2;
        return;
    }
    e83_etpu_start();
}

// [BANCADA] no STM32 forca os pinos em LOW; aqui os pads ainda nao estao configurados (ver ECU_Hardware_Init).
void ecu_sched_outputs_safe_early(void) {}
void ecu_sched_on_stall(void) { apply_outputs(true); }
// O eTPU limita o dwell (dwell_time_max) e termina a injecao sozinho: nao ha retaguarda por software.
void ecu_sched_watchdog_poll(void) {}

void ecu_sched_commit_calibration_pair_x10(int32_t advance_x10, uint32_t dwell_ticks, uint32_t inj_pw_ticks,
                                           uint32_t eoi_lead_deg, uint32_t alt_pw_ticks,
                                           uint8_t main_is_sequential) {
    si::g_advance_x10 = advance_x10 < -200 ? -200 : (advance_x10 > 600 ? 600 : advance_x10);
    si::g_dwell_ticks = dwell_ticks;
    si::g_eoi_lead_deg = eoi_lead_deg > 719u ? 719u : eoi_lead_deg;
    if (!s_pw_locked) {
        si::g_inj_pw_ticks = inj_pw_ticks;
        si::g_inj_pw_alt_ticks = alt_pw_ticks;
        si::g_inj_pw_main_seq = main_is_sequential;
        if (s_pw_lock_next) {
            s_pw_lock_next = false;
            s_pw_locked = true;
        }
    }
    apply_outputs(false);
}
void ecu_sched_commit_calibration_x10(int32_t advance_x10, uint32_t dwell_ticks, uint32_t inj_pw_ticks,
                                      uint32_t eoi_lead_deg) {
    ecu_sched_commit_calibration_pair_x10(advance_x10, dwell_ticks, inj_pw_ticks, eoi_lead_deg,
                                          si::g_inj_pw_alt_ticks, si::g_inj_pw_main_seq);
}
void ecu_sched_set_cyl_retard_x10(const uint16_t retard_x10[4]) {
    for (uint8_t i = 0u; i < 4u; ++i) {
        si::g_cyl_retard_x10[i] = retard_x10[i] > 300u ? 300 : static_cast<int16_t>(retard_x10[i]);
    }
}
// Pedido do OpenEMS; a contagem, a carga (>= 3 ms) e a pausa (1 grau) efetivas saem de mspark_plan a cada
// commit, com o periodo de dente e o avanco do cilindro (o SPARK nao tem parametro de limite ATDC).
void ecu_sched_set_mspark(uint8_t count, uint32_t inter_dwell_ticks, uint32_t atdc_limit_deg) {
    s_mspark_count = count > 3u ? 3u : count;
    s_mspark_inter_dwell = inter_dwell_ticks;
    s_mspark_atdc_deg = atdc_limit_deg == 0u ? 18u : atdc_limit_deg;
}
void ecu_sched_set_inj_inhibit_mask(uint8_t mask) { s_inj_inhibit = static_cast<uint8_t>(mask & 0x0Fu); }
uint8_t ecu_sched_get_inj_inhibit_mask(void) { return s_inj_inhibit; }
void ecu_sched_set_ign_inhibit_mask(uint8_t mask) { s_ign_inhibit = static_cast<uint8_t>(mask & 0x0Fu); }
uint8_t ecu_sched_get_ign_inhibit_mask(void) { return s_ign_inhibit; }
void ecu_sched_set_presync_inj_mode(uint8_t mode) { si::g_presync_inj_mode = mode; }
uint8_t ecu_sched_presync_inj_mode(void) { return si::g_presync_inj_mode; }
// Sequencial = FULL_SYNC do eTPU (nao ha modo pre-sincronismo).
uint8_t ecu_sched_is_sequential(void) {
    const uint32_t msr = e83_irq_save();
    refresh();
    const bool s = synced();
    e83_irq_restore(msr);
    return s ? 1u : 0u;
}

void ecu_sched_bench_pw_lock_next_commit(void) { s_pw_lock_next = true; }
void ecu_sched_bench_pw_lock_clear(void) {
    s_pw_lock_next = false;
    s_pw_locked = false;
}
uint8_t ecu_sched_bench_pw_override_state(void) { return s_pw_locked ? 1u : 0u; }

// Bancada: sem caminho de pulso unico no eTPU ainda. No-op contado (vem de comando da UI: nao reinicia).
void ecu_sched_fire_prime_pulse(uint32_t) { ++s_skipped_bench_pulses; }
void ecu_sched_test_pulse_inj(uint8_t, uint32_t) { ++s_skipped_bench_pulses; }
void ecu_sched_test_pulse_ign(uint8_t, uint32_t) { ++s_skipped_bench_pulses; }
void ecu_sched_test_all_outputs_safe(void) { apply_outputs(true); }

// Diagnosticos do backend de software: zero (o OpenEMS os le em operacao normal; nao podem reiniciar).
void ecu_sched_gap_diag(uint32_t out[4]) {
    for (uint8_t i = 0u; i < 4u; ++i) { out[i] = 0u; }
}
void ecu_sched_gap_diag_reset(void) {}
void ecu_sched_oc_diag(EcuSchedOcDiag* out) {
    if (out != nullptr) { *out = EcuSchedOcDiag{}; }
}
void ecu_sched_oc_diag_reset(void) {}
void ecu_sched_get_angle_trace(uint32_t* gap_ts, uint8_t* ring_idx, EcuSchedTsSample out_last8[8]) {
    if (gap_ts != nullptr) { *gap_ts = 0u; }
    if (ring_idx != nullptr) { *ring_idx = 0u; }
    for (uint8_t i = 0u; i < 8u; ++i) { out_last8[i] = EcuSchedTsSample{}; }
}
void ecu_sched_get_pin_counts_u32x24(uint32_t out[24]) {
    for (uint8_t i = 0u; i < 24u; ++i) { out[i] = 0u; }
}
void ecu_sched_get_diag_snapshot(EcuSchedDiagSnapshot* out) {
    if (out == nullptr) { return; }
    *out = EcuSchedDiagSnapshot{};
    out->cycle_schedule_drop_count = g_cycle_schedule_drop_count;
}

}  // extern "C"
