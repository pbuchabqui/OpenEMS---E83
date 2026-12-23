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
 *   - prime pulse no estilo da MS42, e nao o tiro cego do STM32 nos 4 injetores: o pedido do OpenEMS (que
 *     decide quantidade e bloqueios) so e atendido depois da falha (meio sincronismo), nos 2 cilindros cuja
 *     admissao vem a seguir se o nivel do came disser a volta (kPrimeCamLevel), senao nos 4. Pads do injetor
 *     viram GPIO durante o pulso; o eMIOS termina o pulso e o watchdog_poll e a retaguarda. Desligado ate os
 *     pads serem confirmados na bancada (E83_INJ_PADS_VERIFIED);
 *   - teste de saidas (bancada) e no-op contado; nao reinicia o chip, porque vem de comando da UI;
 *   - corte por cilindro = generation_disable do canal (o pulso em curso termina), como o contrato pede;
 *   - multi-spark: carga entre faiscas de pelo menos 3 ms (piso da E83, acima do 2,8 ms a 12 V do OpenEMS),
 *     pausa de 1 grau e limite ATDC como no STM32, calculados por cilindro a cada commit (mspark_plan);
 *   - a janela do came (ckp_set_decoder_config) e o skip apos silencio nao tem equivalente e sao ignorados;
 *   - diagnosticos so do backend de software (fila, osciloscopio, contadores de pino) devolvem zero.
 */
#include <cstdint>

#include "drv/sensors.h"
#include "drv/ckp.h"
#include "engine/calibration.h"
#include "engine/constants.h"
#include "engine/ecu_sched.h"
#include "engine/ecu_sched_internal.h"
#include "engine/engine_config.h"
#include "engine/misfire_detect.h"
#include "hal/timer.h"

#include "etpu_port.h"
#include "etpu_port_math.h"

static_assert(e83::port::kDwellMaxCeilUs > ems::engine::kMaxDwellTimeMs * 1000u,
              "o limite do dwell no eTPU (9 ms) tem de ficar acima do maior dwell que o OpenEMS pede");

extern "C" {
#include "etpu_e83.h"
#include "intc.h"
#include "timebase.h"
}

// [BANCADA] 1 depois de conferir kInjPad (pad, PA e valor de PCR de cada injetor) na matriz de pinos. Com 0 o
// prime e um no-op contado e nenhum pad e escrito (a politica do adaptador: pads so com a matriz confirmada).
#ifndef E83_INJ_PADS_VERIFIED
#define E83_INJ_PADS_VERIFIED 0
#endif

#if defined(E83_HOST_TEST)
// Teste de host: as escritas no SIU e no eMIOS vao para o teste, que registra a ordem.
extern "C" void e83_test_pcr_write(uint16_t pcr, uint16_t value);
extern "C" void e83_test_gpdo_write(uint16_t gpio, uint8_t value);
extern "C" void e83_test_emios_write(uint32_t offset, uint32_t value);
#endif

namespace port = e83::port;
namespace si = ems::engine::sched_internal;

namespace {

// ---- prime: pads, nivel do came e eMIOS ----
constexpr bool kInjPadsVerified = E83_INJ_PADS_VERIFIED != 0;
struct InjPad {
    uint16_t pcr;      // n do SIU_PCR = n do GPIO
    uint8_t pa_etpu;   // PA que liga o pad ao canal FUEL
};
// [BANCADA] provisorio: ETPUA[2..5] nos pads proprios (PCR116..119, PA = 01). Alternativa: pads do eMIOS 2..5
// (PCR181..184, PA = 10). Os static_assert so garantem que o pad leva o canal FUEL certo.
constexpr InjPad kInjPad[4] = {{116u, 1u}, {117u, 1u}, {118u, 1u}, {119u, 1u}};
static_assert(port::pad_routes_etpua(kInjPad[0].pcr, kInjPad[0].pa_etpu, ETPU_CH_FUEL_1), "pad do injetor 1");
static_assert(port::pad_routes_etpua(kInjPad[1].pcr, kInjPad[1].pa_etpu, ETPU_CH_FUEL_2), "pad do injetor 2");
static_assert(port::pad_routes_etpua(kInjPad[2].pcr, kInjPad[2].pa_etpu, ETPU_CH_FUEL_3), "pad do injetor 3");
static_assert(port::pad_routes_etpua(kInjPad[3].pcr, kInjPad[3].pa_etpu, ETPU_CH_FUEL_4), "pad do injetor 4");
// Saida, sem pull, slew minimo (SRC = 00). [BANCADA] SRC/ODE conforme o driver do injetor.
constexpr uint16_t pcr_etpu(uint8_t c) noexcept { return port::pcr_pa(kInjPad[c].pa_etpu) | port::kPcrObe; }
constexpr uint16_t kPcrGpioOut = port::pcr_pa(0u) | port::kPcrObe;
// O cilindro c do adaptador tem de ser o cilindro c do OpenEMS (mesmo PMS).
static_assert(port::kCylTdcDeg[0] == ems::engine::cfg::cyl_tdc_deg(0) &&
                  port::kCylTdcDeg[1] == ems::engine::cfg::cyl_tdc_deg(1) &&
                  port::kCylTdcDeg[2] == ems::engine::cfg::cyl_tdc_deg(2) &&
                  port::kCylTdcDeg[3] == ems::engine::cfg::cyl_tdc_deg(3),
              "PMS dos FUEL do etpu_init.c diferente do cyl_tdc_deg do OpenEMS");
// [BANCADA] so muda de kUnknown com o came medido: um came estreito tem o mesmo nivel na falha das duas voltas
// e escolheria sempre o mesmo grupo. O nivel e o IPS do canal CAM (pino filtrado, depois do condicionador).
constexpr port::PrimeCamLevel kPrimeCamLevel = port::PrimeCamLevel::kUnknown;
// Canal do eMIOS que mede o pulso: modo MC, sem saida (o PCR dele nao e tocado). Fonte do INTC 51 + n so vale
// ate o canal 15 (RM tabela 10-9). [BANCADA] conferir que a matriz de pinos nao usa o eMIOS 15.
constexpr uint8_t kEmiosPrimeCh = 15u;
static_assert(kEmiosPrimeCh <= 15u, "fonte do INTC do eMIOS: 51 + n so ate o canal 15");
constexpr uint32_t kEmiosPrimeIntcSource = 51u + kEmiosPrimeCh;
constexpr uint32_t kEmiosIrqPriority = 13u;  // acima do CRANK: o fim do pulso nao espera
constexpr uint32_t kPrimeMaxUs = 30000u;     // mesmo teto do STM32
constexpr uint32_t kPrimeBackstopMarginSched = port::kSchedHz / 1000u;  // 1 ms alem do fim previsto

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
uint8_t s_prev_gap_counter = 0xFFu;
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
// Conferencia da fase em FULL_SYNC (etpu_port_math.h). Referencia e polaridade sao as do ultimo set_sync: mudar
// a calibracao com o motor girando nao vira erro de fase.
uint8_t s_locked_ref_half = 0u;
bool s_locked_falling = false;
port::PhaseCheck s_phase_check = {0u, 0u};
bool s_phase_armed = false;      // so depois da 1a virada de ciclo: o log ainda tem bordas de antes do set_sync
bool s_phase_fault = false;      // saidas cortadas ate o CRANK sair de FULL_SYNC (stall)
volatile uint16_t s_cam_edge_x10 = 0u;
volatile uint32_t s_cam_edge_seq = 0u;
volatile uint32_t s_cycle_tick = 0u;
volatile uint8_t s_cycle_samples = 0u;
volatile uint32_t s_instant_rpm_x10 = 0u;
ems::drv::CkpIsrDiag s_isr_diag = {0u, 0u, 0u, 0u};
int32_t s_etpu_init_err = -1;    // -1 = ECU_Hardware_Init nao rodou
// eTPU com microcodigo e parametros alocados (e83_etpu_init OK). Sem isso os cpba das instancias sao 0: o
// get_states (que zera flags na RAM de parametros) escreveria perto do endereco 0 e o fuel/spark_config mandaria
// HSR a um eTPU vazio. O main pula o ECU_Hardware_Init sem clock, e o laco continua chamando o adaptador.
// Depois de -2/-3 o eTPU vale (parado ou sem IRQ), e ler e seguro.
bool s_etpu_ready = false;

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
uint8_t s_presync_inj_auto = 0u;       // guardado: o eTPU nao tem modo pre-sincronismo
uint8_t s_mspark_count = 0u;           // pedido do OpenEMS (0..3)
uint32_t s_mspark_inter_dwell = 0u;    // ticks do agendador
uint32_t s_mspark_atdc_deg = 18u;
bool s_pw_lock_next = false;
bool s_pw_locked = false;
uint32_t s_hsr_busy_count = 0u;
uint32_t s_skipped_bench_pulses = 0u;

// ---- prime ----
volatile uint8_t s_prime_active = 0u;   // cilindros com o pad em GPIO e o injetor aberto
uint8_t s_prime_last_mask = 0u;
uint32_t s_prime_deadline = 0u;         // engine_ticks da retaguarda
uint32_t s_prime_fired = 0u;
uint32_t s_prime_refused = 0u;
uint32_t s_prime_backstop = 0u;
uint8_t s_prime_prev_gap = 0u;          // tooth_counter_gap da ultima mudanca (0 = SEEK)
// Dentes para os sensores (e83_sensor_teeth_tick): contagem propria, separada da do prime.
bool s_sensor_on = false;               // so depois do sensors_init (e83_sensor_teeth_enable)
uint8_t s_sensor_prev_gap = 0u;
uint8_t s_sensor_state = 0u;
uint8_t s_sensor_counter = 0u;
uint32_t s_sensor_period = 0u;
// Periodos para o misfire_on_tooth, lidos do registro por dente do CRANK (posicao = tooth_counter_cycle - 1).
bool s_mf_run = false;
uint8_t s_mf_next = 0u;             // proxima posicao a consumir (0..119)
bool s_mf_pos0_phase_a = true;      // fase da posicao 0 (60..119 sao a outra), fixada no set_sync
port::PrimeCamLevel s_prime_cam_level = kPrimeCamLevel;
bool s_cam_high_at_gap = false;         // IPS do CAM no ultimo IRQ de falha (FIRST_HALF_SYNC / PRE_FULL_SYNC)

inline int32_t tooth0_now_x10() noexcept {
    return port::tooth0_x10(ems::engine::cfg::g_eng_cfg.trigger_tooth0_engine_deg, ems::engine::trigger_fine_x10);
}

// ---- acesso ao SIU e ao eMIOS ----
inline void pcr_write(uint16_t n, uint16_t v) noexcept {
#if defined(E83_HOST_TEST)
    e83_test_pcr_write(n, v);
#else
    *reinterpret_cast<volatile uint16_t*>(port::kSiuBase + port::siu_pcr_offset(n)) = v;
#endif
}
inline void gpdo_write(uint16_t n, uint8_t v) noexcept {
#if defined(E83_HOST_TEST)
    e83_test_gpdo_write(n, v);
#else
    *reinterpret_cast<volatile uint8_t*>(port::kSiuBase + port::siu_gpdo_offset(n)) = v;
#endif
}
inline void emios_write(uint32_t off, uint32_t v) noexcept {
#if defined(E83_HOST_TEST)
    e83_test_emios_write(off, v);
#else
    *reinterpret_cast<volatile uint32_t*>(port::kEmiosBase + off) = v;
#endif
}

// Posicao no ciclo de um valor do TCR2 (so em FULL_SYNC; ver tcr2_in_cycle).
inline int32_t cycle_pos(uint32_t tcr2) noexcept {
    return port::tcr2_in_cycle(tcr2, fs_etpu_get_global_24(FS_ETPU_OFFSET_ENG_CYCLE_TCR2_START));
}

// Snapshot do estado ja lido por refresh() (sem trava; quem chama esta com MSR[EE] = 0).
ems::drv::CkpSnapshot make_snapshot() noexcept {
    ems::drv::CkpSnapshot s{};
    const uint8_t pos = g_crank.eng_pos_state;
    s.state = static_cast<ems::drv::SyncState>(port::sync_state_from_eng_pos(pos, s_stall_latched));
    if (s_phase_fault) { s.state = static_cast<ems::drv::SyncState>(3u); }  // LOSS_OF_SYNC
    if (pos != kEngPosSeek) {
        // Periodo normalizado: no dente da falha o eTPU ja divide pelo numero de dentes do vao.
        s.tooth_period_ns = port::tcr1_to_ns(g_crank.last_tooth_period_norm);
        s.rpm_x10 = port::rpm_x10_from_tooth_tcr1(g_crank.last_tooth_period_norm);
        s.tooth_index = port::tooth_index_from_counter(g_crank.tooth_counter_gap);
    }
    if (pos == kEngPosFull && !s_phase_fault) {
        const int32_t tcr2 = cycle_pos(eTPU->TB2R_A.R);
        s.phase_A = port::phase_a_from_tcr2(tcr2, port::x10_to_tcr2(s_sync_x10));
        s.cmp_confirms = 2u;  // FULL_SYNC do eTPU so vem com o came decodificado
    }
    return s;
}

// Hook de dente do OpenEMS (quick_crank conta os dentes da partida e pede o prime). Um prime_on_tooth por dente
// novo desde a ultima leitura: fora de SEEK pela diferenca do tooth_counter_gap (exato), em SEEK uma chamada
// por mudanca vista, com periodo 0 (o OpenEMS so marca atividade e nao conta: o prime fica para depois da
// falha, como na MS42).
void prime_teeth() noexcept {
    uint32_t teeth = 1u;
    const uint8_t gap = g_crank.eng_pos_state != kEngPosSeek ? g_crank.tooth_counter_gap : 0u;
    if (gap != 0u && s_prime_prev_gap != 0u) {
        teeth = (static_cast<uint32_t>(gap) + TEETH_TILL_GAP - s_prime_prev_gap) % TEETH_TILL_GAP;
    }
    s_prime_prev_gap = gap;
    const ems::drv::CkpSnapshot snap = make_snapshot();
    for (uint32_t i = 0u; i < teeth; ++i) { ems::drv::prime_on_tooth(snap); }
}

// Fecha os injetores do prime: GPDO = 0 antes de devolver o pad ao eTPU (o GPDO nao vale com o pad no eTPU;
// na ordem inversa o pad pegaria o estado do FUEL com o injetor ainda aberto). Para o eMIOS. Qualquer contexto.
void prime_end() noexcept {
    const uint32_t msr = e83_irq_save();
    const uint8_t m = s_prime_active;
    for (uint8_t c = 0u; c < 4u; ++c) {
        if (((m >> c) & 1u) == 0u) { continue; }
        gpdo_write(kInjPad[c].pcr, 0u);
        pcr_write(kInjPad[c].pcr, pcr_etpu(c));
    }
    if (m != 0u) {
        emios_write(port::emios_uc_offset(kEmiosPrimeCh, port::kEmiosCcr), 0u);
        emios_write(port::emios_uc_offset(kEmiosPrimeCh, port::kEmiosCsr), port::kEmiosCsrClear);
    }
    s_prime_active = 0u;
    e83_irq_restore(msr);
}

// IRQ do eMIOS: fim do pulso do prime. Para o canal e limpa o FLAG mesmo sem prime ativo (sem IRQ em laco).
void emios_prime_isr() {
    emios_write(port::emios_uc_offset(kEmiosPrimeCh, port::kEmiosCcr), 0u);
    emios_write(port::emios_uc_offset(kEmiosPrimeCh, port::kEmiosCsr), port::kEmiosCsrClear);
    prime_end();
}

// Le CRANK e CAM (acumulando erros) e atualiza os contadores de atividade. Chamar com MSR[EE] = 0.
void refresh() noexcept {
    if (!s_etpu_ready) { return; }  // g_crank fica zerado = SEEK
    fs_etpu_crank_get_states(&crank_instance, &g_crank);
    fs_etpu_cam_get_states(&cam_instance, &g_cam);
    if ((g_crank.error & FS_ETPU_CRANK_ERR_STALL) != 0u) { s_stall_latched = true; }
    if (g_crank.eng_pos_state != kEngPosSeek) { s_stall_latched = false; }
    const uint32_t now = ems::hal::engine_ticks();
    // Atividade: cada mudanca vista conta como (pelo menos) uma borda. Cota inferior das bordas reais: o
    // etb_autocal so precisa de ">= 3" para recusar a varredura com o motor girando.
    if (g_crank.state != s_prev_state || g_crank.last_tooth_period != s_prev_period ||
        g_crank.tooth_counter_cycle != s_prev_counter || g_crank.tooth_counter_gap != s_prev_gap_counter) {
        if (s_prev_state != 0xFFu) {
            ems::drv::g_diag_isr_count = ems::drv::g_diag_isr_count + 1u;
            ems::drv::g_diag_last_ckp_edge_tick = now;
            prime_teeth();
        }
        s_prev_state = g_crank.state;
        s_prev_period = g_crank.last_tooth_period;
        s_prev_counter = g_crank.tooth_counter_cycle;
        s_prev_gap_counter = g_crank.tooth_counter_gap;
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
                s_cam_edge_x10 = port::cam_edge_x10(cycle_pos(item & port::kCamLogAngle),
                                                    port::x10_to_tcr2(s_sync_x10));
                s_cam_edge_seq = s_cam_edge_seq + 1u;
            }
            if (s_phase_armed && !s_phase_fault && rising != s_locked_falling) {
                const uint32_t raw = item & port::kCamLogAngle;
                const port::EdgeHalf h =
                    port::phase_edge_half(cycle_pos(raw), port::x10_to_tcr2(s_sync_x10), s_locked_ref_half);
                if (port::phase_check_edge(s_phase_check, h, raw)) {
                    // Sem segundo set_sync: saltar o TCR2 360 graus com FUEL e SPARK agendados nao e seguro. Com a
                    // fase trocada o motor nao queima; corta ate o stall e o sincronismo recomeca do zero.
                    s_phase_fault = true;
                    ++s_cmp_glitch_count;
                    ++s_cam_lost_count;   // vira CMP_SIGNAL_FAULT no dtc_monitor
                }
            }
            ems::drv::g_diag_cmp_isr_count = ems::drv::g_diag_cmp_isr_count + 1u;
            ems::drv::g_diag_last_cmp_edge_tick = now;
        };
        if (new_cycle) {
            for (uint8_t i = s_prev_cam_idx > idx ? s_prev_cam_idx : idx; i < cnt; ++i) { take(i); }
            s_phase_armed = true;
            for (uint8_t i = 0u; i < idx; ++i) { take(i); }
        } else {
            for (uint8_t i = s_prev_cam_idx; i < idx; ++i) { take(i); }
        }
        s_prev_cam_idx = idx;
    } else {
        s_prev_cam_idx = g_cam.log_idx <= CAM_LOG_SIZE ? g_cam.log_idx : CAM_LOG_SIZE;
        s_phase_armed = false;
        s_phase_fault = false;
        s_phase_check = {0u, 0u};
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
    // Nivel do came na falha, como a MS42 (o prime sai dentes depois, e uma borda de meia lua no meio
    // inverteria o nivel). Os IRQs de FIRST_HALF_SYNC e de PRE_FULL_SYNC (a cada volta ate o set_sync) sao no
    // dente da falha.
    if (g_crank.eng_pos_state == kEngPosHalf || g_crank.eng_pos_state == kEngPosPre) {
        s_cam_high_at_gap = eTPU->CHAN[ETPU_CH_CAM].SCR.B.IPS != 0u;
    }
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
            s_locked_ref_half = s_cmp_ref_half;
            s_locked_falling = s_cmp_falling;
            fs_etpu_crank_set_sync(&crank_instance, static_cast<uint24_t>(r.tcr2_adjustment));
            // O tooth_counter_cycle nao muda no set_sync: a posicao 0 do registro e o dente em TCR2 = ajuste.
            s_mf_pos0_phase_a = port::phase_a_from_tcr2(r.tcr2_adjustment, port::x10_to_tcr2(t0x10));
            s_mf_run = false;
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

bool synced() noexcept { return g_crank.eng_pos_state == kEngPosFull && !s_phase_fault; }

// Reescreve FUEL e SPARK de cada cilindro so quando algo mudou. HSR ocupado (FS_ETPU_ERROR_TIMING): o valor
// fica pendente e vai no proximo commit. So no contexto do laco.
void apply_outputs(bool force_off) noexcept {
    if (!s_etpu_ready) { return; }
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
        // Cilindro no prime: o pad esta em GPIO; o FUEL so volta quando o pad volta (commit seguinte ao fim).
        const bool fuel_on = on && ((s_inj_inhibit >> c) & 1u) == 0u && ((s_prime_active >> c) & 1u) == 0u;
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
        sc.dwell_time_max = port::dwell_max_tcr1(ss.dwell_time);   // segue o pedido (sa.time reaplica)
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
    const CkpSnapshot s = make_snapshot();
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

// ===================================================================== periodos por dente (falha de ignicao)
namespace {
constexpr uint32_t kLogTeeth = TEETH_PER_CYCLE;          // 120 posicoes, falhas incluidas
constexpr uint32_t kLogMaxBacklog = kLogTeeth / 2u;      // mais que isso entre dois ticks: recomeca

// Entrega ao misfire_on_tooth os dentes gravados desde o ultimo tick, cada um com indice, fase e periodo. So ate a
// posicao anterior a atual: o eTPU incrementa o contador antes de gravar. Quem chama esta com MSR[EE] = 0.
void feed_misfire() noexcept {
    ems::drv::CkpSwSnapshot sn{};                        // fora de FULL_SYNC: o detector zera a sequencia
    if (g_crank.eng_pos_state != kEngPosFull || s_phase_fault) {
        if (s_mf_run) { ems::drv::misfire_on_tooth(sn); }
        s_mf_run = false;
        return;
    }
    const uint32_t counter = g_crank.tooth_counter_cycle;
    if (counter == 0u || counter > kLogTeeth) { return; }  // na volta do ciclo pode passar de 120 por um instante
    const uint32_t now = counter - 1u;
    if (!s_mf_run || (now + kLogTeeth - s_mf_next) % kLogTeeth > kLogMaxBacklog) {
        ems::drv::misfire_on_tooth(sn);
        s_mf_next = static_cast<uint8_t>(now);           // o que ja estava gravado nao e consumido
        s_mf_run = true;
        return;
    }
    static_cast<ems::drv::CkpSnapshot&>(sn) = make_snapshot();
    for (uint32_t pos = s_mf_next; pos != now; pos = (pos + 1u) % kLogTeeth) {
        const uint32_t in_rev = pos % (kLogTeeth / 2u);
        if (in_rev >= TEETH_TILL_GAP) { continue; }      // dentes da falha
        sn.tooth_index = static_cast<uint16_t>(in_rev);
        sn.phase_A = (pos < kLogTeeth / 2u) == s_mf_pos0_phase_a;
        sn.tooth_period_ns = port::tcr1_to_ns(crank_instance.cpba_tooth_period_log[pos] & 0xFFFFFFu);
        ems::drv::misfire_on_tooth(sn);
    }
    s_mf_next = static_cast<uint8_t>(now);
}
}  // namespace

// ===================================================================== sensores por dente
// O CRANK do eTPU1 so interrompe em mudanca de estado e uma vez por ciclo: os dentes que o sensors_on_tooth do
// OpenEMS espera (MAP e TPS sao publicados por ele) sao contados aqui, no tick de 1 ms, pelo tooth_counter_gap.
// Uma chamada por dente novo mantem a cadencia da funcao. Acima de ~1000 rpm saem varias no mesmo tick, todas com
// o snapshot atual: a janela angular do MAP (map_window) nao e atendida por este caminho.
extern "C" void e83_sensor_teeth_enable(void) {
    const uint32_t msr = e83_irq_save();
    refresh();
    s_sensor_state = g_crank.state;
    s_sensor_period = g_crank.last_tooth_period;
    s_sensor_counter = g_crank.tooth_counter_cycle;
    s_sensor_prev_gap = g_crank.eng_pos_state != kEngPosSeek ? g_crank.tooth_counter_gap : 0u;
    s_sensor_on = true;
    e83_irq_restore(msr);
}

extern "C" void e83_sensor_teeth_tick(void) {
    if (!s_sensor_on || !s_etpu_ready) { return; }
    const uint32_t msr = e83_irq_save();
    refresh();
    const uint8_t gap = g_crank.eng_pos_state != kEngPosSeek ? g_crank.tooth_counter_gap : 0u;
    uint32_t teeth = 0u;
    if (gap != 0u && s_sensor_prev_gap != 0u) {
        teeth = (static_cast<uint32_t>(gap) + TEETH_TILL_GAP - s_sensor_prev_gap) % TEETH_TILL_GAP;
    } else if (g_crank.state != s_sensor_state || g_crank.last_tooth_period != s_sensor_period ||
               g_crank.tooth_counter_cycle != s_sensor_counter || gap != s_sensor_prev_gap) {
        teeth = 1u;   // sem contagem (SEEK, ou a saida dele): uma chamada por mudanca vista
    }
    s_sensor_state = g_crank.state;
    s_sensor_period = g_crank.last_tooth_period;
    s_sensor_counter = g_crank.tooth_counter_cycle;
    s_sensor_prev_gap = gap;
    if (teeth != 0u) {
        const ems::drv::CkpSnapshot snap = make_snapshot();
        for (uint32_t i = 0u; i < teeth; ++i) { ems::drv::sensors_on_tooth(snap); }
    }
    feed_misfire();
    e83_irq_restore(msr);
}

// ===================================================================== engine/ecu_sched.h
extern "C" {

// Sobe o eTPU e liga o IRQ do CRANK. CAM e KNOCK tem CIE ligado no etpu_init.c, mas a fonte no INTC fica com
// prioridade 0 (nao interrompe): o adaptador le o CAM por estado, e o KNOCK ainda nao tem consumidor.
// [BANCADA] os pads (SIU_PCR) de CRANK/CAM/FUEL/SPARK ainda nao sao configurados: depende da matriz de pinos. A
// excecao sao os pads dos injetores (e o eMIOS do prime), e so com E83_INJ_PADS_VERIFIED.
void ECU_Hardware_Init(void) {
    s_etpu_init_err = e83_etpu_init();
    if (s_etpu_init_err != 0) { return; }
    s_etpu_ready = true;
    if (e83_intc_install(ETPU_A_INTC_SOURCE(ETPU_CH_CRANK), crank_isr, kCrankIrqPriority) != E83_INTC_OK) {
        s_etpu_init_err = -2;
        return;
    }
    if (kInjPadsVerified) {
        // Pads dos injetores no eTPU (GPDO = 0 antes, para o prime achar o nivel desligado) e eMIOS a 1 us por
        // tick. O GPRE e global: os drivers futuros do eMIOS tem de manter 1 us (ou o prime muda de escala).
        for (uint8_t c = 0u; c < 4u; ++c) {
            gpdo_write(kInjPad[c].pcr, 0u);
            pcr_write(kInjPad[c].pcr, pcr_etpu(c));
        }
        // O contador so anda com GTBE: o do eTPU, que e83_etpu_start liga, tambem liga o eMIOS (RM 17, ETPU_MCR
        // [GTBE], nota 1). Sem o GTBE proprio aqui, para nao dar partida nas bases do eTPU antes da hora.
        emios_write(0u, port::kEmiosMcrGpren | port::emios_mcr_gpre(port::kEmiosDiv1us));
        if (e83_intc_install(kEmiosPrimeIntcSource, emios_prime_isr, kEmiosIrqPriority) != E83_INTC_OK) {
            s_etpu_init_err = -3;
            return;
        }
    }
    e83_etpu_start();
}

// [BANCADA] no STM32 forca os pinos em LOW; aqui os pads ainda nao estao configurados (ver ECU_Hardware_Init).
void ecu_sched_outputs_safe_early(void) {}
void ecu_sched_on_stall(void) {
    prime_end();
    apply_outputs(true);
}
// O eTPU limita o dwell (dwell_time_max) e termina a injecao sozinho. So o prime segura um injetor por software:
// se o IRQ do eMIOS nao vier, fecha aqui 1 ms depois do previsto. O port do main chama isto do tick de 1 ms
// (e83_tick_hook), como o STM32 do SysTick.
// Dois chamadores (tick de 1 ms e laco de 2 ms): checagem, fechamento e contagem numa so secao critica, e so
// conta se havia prime aberto (o IRQ do eMIOS pode ter fechado entre a checagem e o prime_end).
void ecu_sched_watchdog_poll(void) {
    if (s_prime_active == 0u) { return; }
    const uint32_t msr = e83_irq_save();
    if (s_prime_active != 0u && static_cast<int32_t>(ems::hal::engine_ticks() - s_prime_deadline) >= 0) {
        prime_end();
        ++s_prime_backstop;
    }
    e83_irq_restore(msr);
}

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
// So o main usa (boot: pulso 0 antes de qualquer commit). Vale no proximo apply_outputs, como o commit.
void ecu_sched_set_inj_pw_ticks(uint32_t pw_ticks) {
    if (!s_pw_locked) { si::g_inj_pw_ticks = pw_ticks; }
}
void ecu_sched_set_presync_inj_auto(uint8_t on) { s_presync_inj_auto = on != 0u ? 1u : 0u; }
// Retaguardas do laco de 2 ms do main. O dwell e limitado no proprio eTPU (dwell_time_max); o unico injetor
// segurado por software e o do prime.
void ecu_sched_dwell_watchdog(void) {}
void ecu_sched_inj_watchdog(void) { ecu_sched_watchdog_poll(); }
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

// Prime no estilo da MS42. O OpenEMS ja decidiu a largura (curva de partida + tempo morto, teto de calibracao) e
// os bloqueios (flood clear, protecoes, limitador, teste de saidas); aqui so o quando e o onde:
//   - so com meio sincronismo (FIRST_HALF_SYNC ou PRE_FULL_SYNC). Em FULL_SYNC o FUEL ja injeta e trocar o pad
//     cortaria um pulso agendado; em SEEK nao ha posicao;
//   - grupo pelo nivel do came travado no IRQ da falha (prime_mask), menos a mascara de corte; a largura e por
//     injetor e nao muda com o numero de cilindros;
//   - pads em GPIO: PCR primeiro (o pad passa a mostrar o GPDO, que esta em 0) e depois GPDO = 1. So com
//     injetor ativo em nivel alto (o mesmo FS_ETPU_FUEL_FM0_ACTIVE_HIGH do etpu_init.c): ativo em baixo poria o
//     injetor aberto na troca do pad;
//   - eMIOS em modo MC conta a largura em us e o IRQ fecha; watchdog_poll e a retaguarda.
uint8_t ecu_sched_fire_prime_pulse(uint32_t pw_us) {
    if (pw_us == 0u) { return 0u; }
    if (!kInjPadsVerified) {
        ++s_skipped_bench_pulses;
        return 0u;
    }
    if (!s_etpu_ready) {
        ++s_prime_refused;
        return 0u;
    }
    if (pw_us > kPrimeMaxUs) { pw_us = kPrimeMaxUs; }
    const uint32_t msr = e83_irq_save();
    refresh();
    const uint8_t pos = g_crank.eng_pos_state;
    bool polarity_ok = true;
    for (uint8_t c = 0u; c < 4u; ++c) {
        if (kFuel[c]->polarity != FS_ETPU_FUEL_FM0_ACTIVE_HIGH) { polarity_ok = false; }
    }
    uint8_t mask = 0u;
    if ((pos == kEngPosHalf || pos == kEngPosPre) && s_prime_active == 0u && polarity_ok) {
        mask = port::prime_mask(s_prime_cam_level, s_cam_high_at_gap, tooth0_now_x10(),
                                port::tooth_index_from_counter(g_crank.tooth_counter_gap));
        mask = static_cast<uint8_t>(mask & ~s_inj_inhibit & 0x0Fu);
    }
    if (mask == 0u) {
        ++s_prime_refused;
        e83_irq_restore(msr);
        return 0u;
    }
    s_prime_active = mask;
    s_prime_last_mask = mask;
    for (uint8_t c = 0u; c < 4u; ++c) {
        if (((mask >> c) & 1u) == 0u) { continue; }
        pcr_write(kInjPad[c].pcr, kPcrGpioOut);
        gpdo_write(kInjPad[c].pcr, 1u);
    }
    // MC: o contador zera na troca de modo; o A e escrito em modo GPIO (vai para A1 e A2 juntos).
    emios_write(port::emios_uc_offset(kEmiosPrimeCh, port::kEmiosCcr), 0u);
    emios_write(port::emios_uc_offset(kEmiosPrimeCh, port::kEmiosCadr), pw_us);
    emios_write(port::emios_uc_offset(kEmiosPrimeCh, port::kEmiosCsr), port::kEmiosCsrClear);
    emios_write(port::emios_uc_offset(kEmiosPrimeCh, port::kEmiosCcr),
                port::kEmiosCcrUcpren | port::kEmiosCcrFen | port::kEmiosCcrBslInternal |
                    port::kEmiosModeMcUpInternal);
    s_prime_deadline = ems::hal::engine_ticks() + pw_us * 125u / 2u + kPrimeBackstopMarginSched;
    ++s_prime_fired;
    e83_irq_restore(msr);
    return 1u;
}
// O FUEL do eTPU so gera com FULL_SYNC (synced) e so chega ao injetor com os pads confirmados: em meio sincronismo
// o laco pede injecao de partida e nada sai, e essa tentativa nao conta como abastecida.
uint8_t ecu_sched_fuel_accepted(void) {
    if (!kInjPadsVerified || !s_etpu_ready) { return 0u; }
    const uint32_t msr = e83_irq_save();
    refresh();
    const bool accepted = synced() && (s_inj_inhibit & 0x0Fu) != 0x0Fu;
    e83_irq_restore(msr);
    return accepted ? 1u : 0u;
}
// Bancada: teste de saidas sem caminho no eTPU ainda. No-op contado (vem de comando da UI: nao reinicia).
void ecu_sched_test_pulse_inj(uint8_t, uint32_t) { ++s_skipped_bench_pulses; }
void ecu_sched_test_pulse_ign(uint8_t, uint32_t) { ++s_skipped_bench_pulses; }
void ecu_sched_test_all_outputs_safe(void) {
    prime_end();
    apply_outputs(true);
}

void e83_prime_set_cam_level(uint8_t level) {
    s_prime_cam_level = level <= 2u ? static_cast<port::PrimeCamLevel>(level) : port::PrimeCamLevel::kUnknown;
}

void e83_prime_diag(E83PrimeDiag* out) {
    if (out == nullptr) { return; }
    out->fired = s_prime_fired;
    out->refused = s_prime_refused;
    out->backstop = s_prime_backstop;
    out->skipped = s_skipped_bench_pulses;
    out->last_mask = s_prime_last_mask;
    out->active_mask = s_prime_active;
}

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
// Contadores do agendador por software (ecu_sched.cpp, fora do build): no eTPU nao ha fila, evento atrasado nem
// clamp; ficam em zero (o main os mostra na UI).
volatile uint32_t g_late_event_count;
volatile uint32_t g_calibration_clamp_count;
volatile uint32_t g_cycle_schedule_drop_count;

void ecu_sched_get_diag_snapshot(EcuSchedDiagSnapshot* out) {
    if (out == nullptr) { return; }
    *out = EcuSchedDiagSnapshot{};
    out->cycle_schedule_drop_count = g_cycle_schedule_drop_count;
}

}  // extern "C"
