// Teste de host da cola do adaptador (etpu_port.cpp) contra falsos da API eTPU AN4907, do INTC e do TB.
// Cobre o que a camada pura nao cobre: estado acumulado (erros que get_states zera), sequencia de
// sincronismo, deteccao de borda de came por ciclo, RPM por ciclo e reescrita de FUEL/SPARK so quando muda.
// Os falsos imitam o comportamento lido em etpu_crank.c/etpu_cam.c: o CRANK acumula o erro (|=) e o zera
// no eTPU; o CAM sobrescreve (=) e zera. NAO prova nada sobre o eTPU real.
#include <cstdio>
#include <cstring>

#include "drv/ckp.h"
#include "engine/calibration.h"
#include "engine/ecu_sched.h"
#include "engine/engine_config.h"
#include "hal/timer.h"

#include "etpu_port_math.h"

extern "C" {
#include "etpu_e83.h"
#include "intc.h"
#include "timebase.h"
}

namespace port = e83::port;
using ems::drv::SyncState;

// ---------------------------------------------------------------- falsos
namespace fake {
struct Crank {
    uint8_t state, eng_pos, counter_gap, counter_cycle, err;
    uint32_t period, period_norm;
} crank;
struct Cam {
    uint8_t idx, count, err;
} cam;
uint32_t cam_log[CAM_LOG_SIZE];
uint64_t tb = 0u;
int set_sync_calls = 0;
uint32_t set_sync_adj = 0u;
int clear_flag_calls = 0;
uint32_t intc_vector = 0u, intc_prio = 0u;
e83_isr_t isr = nullptr;
bool started = false;
int fuel_cfg_calls[4], fuel_upd_calls[4], spark_calls[4];
struct fuel_config_t fuel_last[4];
struct single_spark_config_t spark_ss_last[4];
uint8_t spark_gen_last[4];
uint32_t spark_multi_on_last[4];
uint32_t spark_multi_off_last[4];
bool spark_busy = false;
void clear_calls() {
    std::memset(fuel_cfg_calls, 0, sizeof fuel_cfg_calls);
    std::memset(fuel_upd_calls, 0, sizeof fuel_upd_calls);
    std::memset(spark_calls, 0, sizeof spark_calls);
}
int sum(const int* a) { return a[0] + a[1] + a[2] + a[3]; }
}  // namespace fake

static struct eTPU_struct g_etpu_regs;
static uint32_t g_dummy_cpba[64];

extern "C" {
struct eTPU_struct* eTPU = &g_etpu_regs;
struct crank_instance_t crank_instance = {ETPU_CH_CRANK, 0, FS_ETPU_CRANK_FM0_USE_TRANS_FALLING, 58, 2, 120, 100,
                                          0, 0, 0, 0, 0, 0, 0, g_dummy_cpba, nullptr};
struct cam_instance_t cam_instance = {ETPU_CH_CAM, 0, CAM_LOG_SIZE, g_dummy_cpba, fake::cam_log};
struct fuel_instance_t fuel_1_instance = {ETPU_CH_FUEL_1, 0, 0, 0, g_dummy_cpba};
struct fuel_instance_t fuel_2_instance = {ETPU_CH_FUEL_2, 0, 0, 0, g_dummy_cpba};
struct fuel_instance_t fuel_3_instance = {ETPU_CH_FUEL_3, 0, 0, 0, g_dummy_cpba};
struct fuel_instance_t fuel_4_instance = {ETPU_CH_FUEL_4, 0, 0, 0, g_dummy_cpba};
struct fuel_config_t fuel_config = {};
struct spark_instance_t spark_1_instance = {ETPU_CH_SPARK_1, 0, 0, 0, g_dummy_cpba, g_dummy_cpba};
struct spark_instance_t spark_2_instance = {ETPU_CH_SPARK_2, 0, 0, 0, g_dummy_cpba, g_dummy_cpba};
struct spark_instance_t spark_3_instance = {ETPU_CH_SPARK_3, 0, 0, 0, g_dummy_cpba, g_dummy_cpba};
struct spark_instance_t spark_4_instance = {ETPU_CH_SPARK_4, 0, 0, 0, g_dummy_cpba, g_dummy_cpba};
struct single_spark_config_t single_spark_config[1] = {};
struct spark_config_t spark_config = {};
volatile uint32_t g_cycle_schedule_drop_count = 0u;

uint32_t fs_etpu_crank_get_states(struct crank_instance_t*, struct crank_states_t* s) {
    s->state = fake::crank.state;
    s->eng_pos_state = fake::crank.eng_pos;
    s->tooth_counter_gap = fake::crank.counter_gap;
    s->tooth_counter_cycle = fake::crank.counter_cycle;
    s->last_tooth_period = fake::crank.period;
    s->last_tooth_period_norm = fake::crank.period_norm;
    s->error |= fake::crank.err;
    fake::crank.err = 0u;
    return FS_ETPU_ERROR_NONE;
}
uint32_t fs_etpu_cam_get_states(struct cam_instance_t*, struct cam_states_t* s) {
    s->log_count = fake::cam.count;
    s->log_idx = fake::cam.idx;
    s->error = fake::cam.err;
    fake::cam.err = 0u;
    return FS_ETPU_ERROR_NONE;
}
uint32_t fs_etpu_crank_set_sync(struct crank_instance_t*, uint24_t adj) {
    ++fake::set_sync_calls;
    fake::set_sync_adj = adj;
    return FS_ETPU_ERROR_NONE;
}
void fs_etpu_clear_chan_interrupt_flag(uint8_t) { ++fake::clear_flag_calls; }
static int fuel_idx(struct fuel_instance_t* p) { return p->chan_num - ETPU_CH_FUEL_1; }
static int spark_idx(struct spark_instance_t* p) { return p->chan_num - ETPU_CH_SPARK_1; }
uint32_t fs_etpu_fuel_config(struct fuel_instance_t* p, struct fuel_config_t* c) {
    ++fake::fuel_cfg_calls[fuel_idx(p)];
    fake::fuel_last[fuel_idx(p)] = *c;
    return FS_ETPU_ERROR_NONE;
}
uint32_t fs_etpu_fuel_update_injection_time(struct fuel_instance_t* p, struct fuel_config_t* c) {
    ++fake::fuel_upd_calls[fuel_idx(p)];
    fake::fuel_last[fuel_idx(p)].injection_time = c->injection_time;
    return FS_ETPU_ERROR_NONE;
}
uint32_t fs_etpu_spark_config(struct spark_instance_t* p, struct spark_config_t* c) {
    ++fake::spark_calls[spark_idx(p)];
    if (fake::spark_busy) { return FS_ETPU_ERROR_TIMING; }
    fake::spark_ss_last[spark_idx(p)] = *c->p_single_spark_config;
    fake::spark_gen_last[spark_idx(p)] = c->generation_disable;
    fake::spark_multi_on_last[spark_idx(p)] = c->multi_on_time;
    fake::spark_multi_off_last[spark_idx(p)] = c->multi_off_time;
    return FS_ETPU_ERROR_NONE;
}
int32_t e83_etpu_init(void) { return 0; }
void e83_etpu_start(void) { fake::started = true; }
int32_t e83_intc_install(uint32_t v, e83_isr_t isr, uint32_t p) {
    fake::intc_vector = v;
    fake::isr = isr;
    fake::intc_prio = p;
    return E83_INTC_OK;
}
uint64_t e83_tb_read(void) { return fake::tb; }
}  // extern "C"

// Definidos no OpenEMS (engine_config.cpp, calibration.cpp), que este teste nao linka.
namespace ems::engine::cfg { EngineConfigRam g_eng_cfg{}; }
namespace ems::engine { int16_t trigger_fine_x10 = 0; }

// ---------------------------------------------------------------- teste
static int g_fail = 0, g_pass = 0;
#define EXPECT_EQ(a, b)                                                                                     \
    do {                                                                                                    \
        const long long va = static_cast<long long>(a), vb = static_cast<long long>(b);                     \
        if (va == vb) { ++g_pass; } else { ++g_fail; std::printf("FALHA %s:%d: %s = %lld, esperado %lld\n", \
                                                                 __FILE__, __LINE__, #a, va, vb); }         \
    } while (0)

static void commit(int32_t adv, uint32_t dwell, uint32_t pw) {
    ecu_sched_commit_calibration_pair_x10(adv, dwell, pw, 380u, 0u, 1u);
}

int main() {
    ems::engine::cfg::g_eng_cfg.trigger_tooth0_engine_deg = 636u;   // dente 0 a 636 graus = TCR2 10600

    // Partida do hardware: IRQ do CRANK na fonte 68.
    ECU_Hardware_Init();
    EXPECT_EQ(fake::intc_vector, 68u);
    EXPECT_EQ(fake::intc_prio, 12u);
    EXPECT_EQ(fake::isr != nullptr, true);
    EXPECT_EQ(fake::started, true);

    // SEEK.
    ems::drv::CkpSnapshot s = ems::drv::ckp_snapshot();
    EXPECT_EQ(static_cast<int>(s.state), static_cast<int>(SyncState::WAIT_GAP));
    EXPECT_EQ(s.rpm_x10, 0u);
    EXPECT_EQ(ecu_sched_is_sequential(), 0u);

    // FIRST_HALF_SYNC a 1000 rpm, dente 5 depois da falha.
    fake::crank = {7u, FS_ETPU_ENG_POS_FIRST_HALF_SYNC, 5u, 5u, 0u, 40000u, 40000u};
    const uint32_t edges0 = ems::drv::g_diag_isr_count;
    s = ems::drv::ckp_snapshot();
    EXPECT_EQ(static_cast<int>(s.state), static_cast<int>(SyncState::HALF_SYNC));
    EXPECT_EQ(s.rpm_x10, 10000u);
    EXPECT_EQ(s.tooth_index, 4u);
    EXPECT_EQ(s.tooth_period_ns, 1000000u);
    EXPECT_EQ(s.cmp_confirms, 0u);
    EXPECT_EQ(ems::drv::g_diag_isr_count - edges0, 1u);

    // PRE_FULL_SYNC com duas subidas no log: ruido, sem set_sync.
    fake::crank.eng_pos = FS_ETPU_ENG_POS_PRE_FULL_SYNC;
    fake::cam_log[0] = port::kCamLogRising | 1000u;
    fake::cam_log[1] = port::kCamLogRising | 4000u;
    fake::cam = {2u, 0u, 0u};
    fake::isr();
    EXPECT_EQ(fake::set_sync_calls, 0);
    EXPECT_EQ(ems::drv::ckp_get_cmp_glitch_count(), 1u);
    EXPECT_EQ(fake::clear_flag_calls, 1);
    s = ems::drv::ckp_snapshot();
    EXPECT_EQ(static_cast<int>(s.state), static_cast<int>(SyncState::PRE_FULL_SYNC));

    // So desce (polaridade errada para subida): sem set_sync.
    fake::cam_log[0] = 1000u;
    fake::cam = {1u, 0u, 0u};
    fake::isr();
    EXPECT_EQ(fake::set_sync_calls, 0);

    // Uma subida: volta registrada = PHASE_A; o log fecha no dente 0 da PHASE_B = 10600 + 6000 - 12000.
    fake::cam_log[0] = port::kCamLogRising | 1000u;
    fake::isr();
    EXPECT_EQ(fake::set_sync_calls, 1);
    EXPECT_EQ(fake::set_sync_adj, 4600u);

    // FULL_SYNC: fase pelo TCR2.
    fake::crank.eng_pos = FS_ETPU_ENG_POS_FULL_SYNC;
    fake::crank.counter_cycle = 10u;
    fake::cam = {0u, 1u, 0u};
    g_etpu_regs.TB2R_A.R = 10700u;
    s = ems::drv::ckp_snapshot();
    EXPECT_EQ(static_cast<int>(s.state), static_cast<int>(SyncState::FULL_SYNC));
    EXPECT_EQ(s.phase_A, true);
    EXPECT_EQ(s.cmp_confirms, 2u);
    g_etpu_regs.TB2R_A.R = 4600u;
    s = ems::drv::ckp_snapshot();
    EXPECT_EQ(s.phase_A, false);
    EXPECT_EQ(ecu_sched_is_sequential(), 1u);

    // Commit: 10 graus, dwell 1 ms, pulso 2 ms -> 4 SPARK e 4 FUEL configurados e liberados.
    fake::clear_calls();
    commit(100, 62500u, 125000u);
    EXPECT_EQ(fake::sum(fake::spark_calls), 4);
    EXPECT_EQ(fake::sum(fake::fuel_cfg_calls), 4);
    EXPECT_EQ(fake::spark_ss_last[2].end_angle, 167);
    EXPECT_EQ(fake::spark_ss_last[2].dwell_time, 40000u);
    EXPECT_EQ(fake::spark_gen_last[2], FS_ETPU_SPARK_GENERATION_ALLOWED);
    EXPECT_EQ(fake::fuel_last[0].angle_normal_end, 6333);
    EXPECT_EQ(fake::fuel_last[0].injection_time, 80000u);
    EXPECT_EQ(fake::fuel_last[0].generation_disable, FS_ETPU_FUEL_GENERATION_ALLOWED);

    // Mesmo commit: nada reescrito. So o pulso muda: update_injection_time, sem fuel_config.
    fake::clear_calls();
    commit(100, 62500u, 125000u);
    EXPECT_EQ(fake::sum(fake::spark_calls) + fake::sum(fake::fuel_cfg_calls) + fake::sum(fake::fuel_upd_calls), 0);
    commit(100, 62500u, 156250u);
    EXPECT_EQ(fake::sum(fake::fuel_upd_calls), 4);
    EXPECT_EQ(fake::sum(fake::fuel_cfg_calls), 0);
    EXPECT_EQ(fake::fuel_last[3].injection_time, 100000u);

    // Corte de injecao do cilindro 1: so o FUEL_2 (canal do cilindro 1) muda, com geracao desligada.
    fake::clear_calls();
    ecu_sched_set_inj_inhibit_mask(0x02u);
    commit(100, 62500u, 156250u);
    EXPECT_EQ(fake::sum(fake::fuel_cfg_calls), 1);
    EXPECT_EQ(fake::fuel_cfg_calls[1], 1);
    EXPECT_EQ(fake::fuel_last[1].generation_disable, FS_ETPU_FUEL_GENERATION_DISABLED);

    // HSR ocupado no SPARK: valor fica pendente e vai no commit seguinte.
    fake::clear_calls();
    fake::spark_busy = true;
    commit(120, 62500u, 156250u);
    EXPECT_EQ(fake::sum(fake::spark_calls), 4);
    fake::spark_busy = false;
    fake::clear_calls();
    commit(120, 62500u, 156250u);
    EXPECT_EQ(fake::sum(fake::spark_calls), 4);
    EXPECT_EQ(fake::spark_ss_last[0].end_angle, 200);

    // Retardo de knock so no cilindro 1.
    fake::clear_calls();
    const uint16_t retard[4] = {0u, 50u, 0u, 0u};
    ecu_sched_set_cyl_retard_x10(retard);
    commit(120, 62500u, 156250u);
    EXPECT_EQ(fake::sum(fake::spark_calls), 1);
    EXPECT_EQ(fake::spark_ss_last[1].end_angle, 117);

    // Multi-spark a 1000 rpm, 12 graus, 2 extras com 0,5 ms pedidos: a carga sobe para 3 ms, a pausa e 1 grau
    // (6667 ticks) e so 1 extra cabe antes de 18 graus ATDC (a 2a cairia em 38 graus da principal).
    fake::clear_calls();
    ecu_sched_set_mspark(2u, 31250u, 18u);
    commit(120, 62500u, 156250u);
    EXPECT_EQ(fake::sum(fake::spark_calls), 4);
    EXPECT_EQ(fake::spark_ss_last[0].multi_pulse_count, 1u);
    EXPECT_EQ(fake::spark_multi_on_last[0], 120000u);
    EXPECT_EQ(fake::spark_multi_off_last[0], 6666u);
    EXPECT_EQ(fake::spark_ss_last[1].multi_pulse_count, 1u);     // cilindro 1 com 5 graus de retardo: janela 25
    // A 600 rpm cabem 2.
    fake::clear_calls();
    fake::crank.period_norm = 66667u;
    commit(120, 62500u, 156250u);
    EXPECT_EQ(fake::spark_ss_last[0].multi_pulse_count, 2u);
    EXPECT_EQ(fake::spark_multi_off_last[0], 11111u);
    fake::crank.period_norm = 40000u;
    ecu_sched_set_mspark(0u, 0u, 18u);
    commit(120, 62500u, 156250u);
    EXPECT_EQ(fake::spark_ss_last[0].multi_pulse_count, 0u);

    // Came em FULL_SYNC: borda nova no ciclo atual.
    uint16_t ang = 0u;
    fake::cam_log[0] = port::kCamLogRising | 1100u;
    fake::cam = {1u, 0u, 0u};
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(ems::drv::ckp_get_cam_edge(&ang), 1u);
    EXPECT_EQ(ang, 1500u);                       // (1100 - 10600) mod 6000 = 2500 ticks = 150 graus
    EXPECT_EQ(ems::drv::ckp_get_cmp_ref_tooth(), 25u);
    fake::crank.counter_cycle = 100u;            // mesmo ciclo, nada novo
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(ems::drv::ckp_get_cam_edge(&ang), 1u);
    // Reset do log e borda nova entre duas leituras: log_idx continua 1, o contador de dentes voltou.
    fake::crank.counter_cycle = 3u;
    fake::cam_log[0] = port::kCamLogRising | 1200u;
    fake::cam = {1u, 1u, 0u};
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(ems::drv::ckp_get_cam_edge(&ang), 2u);
    EXPECT_EQ(ang, 1560u);
    // Mesmo ciclo, nada novo.
    fake::crank.counter_cycle = 60u;
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(ems::drv::ckp_get_cam_edge(&ang), 2u);
    // Ciclo novo lido logo depois do reset, ainda sem borda (log_idx 0, log_count 1 = a borda ja contada).
    fake::crank.counter_cycle = 5u;
    fake::cam = {0u, 1u, 0u};
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(ems::drv::ckp_get_cam_edge(&ang), 2u);
    // A borda chega no fim do ciclo e o ciclo vira (reset) antes da leitura seguinte: ela so existe como
    // sobra do ciclo anterior (item 0, log_count 1, log_idx 0).
    fake::cam_log[0] = port::kCamLogRising | 1300u;
    fake::crank.counter_cycle = 2u;
    fake::cam = {0u, 1u, 0u};
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(ems::drv::ckp_get_cam_edge(&ang), 3u);
    EXPECT_EQ(ang, 1620u);                       // (1300 - 10600) mod 6000 = 2700 ticks

    // RPM por ciclo: o 1o intervalo depois de entrar em FULL_SYNC e descartado.
    fake::tb = 1000000u;
    fake::isr();
    fake::tb += 9600000u;                        // 7,5e6 ticks do agendador = 120 ms = 720 graus a 1000 rpm
    fake::isr();
    EXPECT_EQ(ems::drv::ckp_instant_rpm_x10(), 0u);
    fake::tb += 9600000u;
    fake::isr();
    EXPECT_EQ(ems::drv::ckp_instant_rpm_x10(), 10000u);

    // Estol: o snapshot le primeiro, mas o ERR_STALL continua para o ckp_stall_poll (dono unico, erro acumulado).
    fake::crank.eng_pos = FS_ETPU_ENG_POS_SEEK;
    fake::crank.err = FS_ETPU_CRANK_ERR_STALL;
    s = ems::drv::ckp_snapshot();
    EXPECT_EQ(static_cast<int>(s.state), static_cast<int>(SyncState::LOSS_OF_SYNC));
    EXPECT_EQ(ems::drv::ckp_stall_poll(ems::hal::engine_ticks()), true);
    EXPECT_EQ(ems::drv::ckp_stall_poll(ems::hal::engine_ticks()), false);
    EXPECT_EQ(ems::drv::ckp_instant_rpm_x10(), 0u);
    fake::clear_calls();
    ecu_sched_on_stall();
    EXPECT_EQ(fake::spark_gen_last[0], FS_ETPU_SPARK_GENERATION_DISABLED);
    EXPECT_EQ(fake::fuel_last[0].generation_disable, FS_ETPU_FUEL_GENERATION_DISABLED);
    EXPECT_EQ(ecu_sched_is_sequential(), 0u);
    fake::crank.eng_pos = FS_ETPU_ENG_POS_FIRST_HALF_SYNC;
    s = ems::drv::ckp_snapshot();
    EXPECT_EQ(static_cast<int>(s.state), static_cast<int>(SyncState::HALF_SYNC));
    fake::crank.eng_pos = FS_ETPU_ENG_POS_SEEK;
    s = ems::drv::ckp_snapshot();
    EXPECT_EQ(static_cast<int>(s.state), static_cast<int>(SyncState::WAIT_GAP));  // sem estol novo

    // Virabrequim ativo sem sincronismo: bordas recentes acima do piso de partida (~130 rpm).
    fake::crank.period = 200000u;                // 5 ms por dente = 200 rpm
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(ems::drv::ckp_crank_active(ems::hal::engine_ticks()), true);
    EXPECT_EQ(ems::drv::ckp_engine_still(ems::hal::engine_ticks()), false);
    fake::tb += 80000000u;                       // 1 s sem mudanca
    EXPECT_EQ(ems::drv::ckp_crank_active(ems::hal::engine_ticks()), false);
    fake::crank.period = 400000u;                // 10 ms por dente = 100 rpm, abaixo do piso
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(ems::drv::ckp_crank_active(ems::hal::engine_ticks()), false);

    // Polaridade do came: com descida, a mesma decodificacao aceita o item sem o bit de subida.
    ems::hal::tim5_ic_set_capture_polarity(true, true);
    fake::crank.eng_pos = FS_ETPU_ENG_POS_PRE_FULL_SYNC;
    fake::cam_log[0] = 2000u;
    fake::cam = {1u, 0u, 0u};
    const int before = fake::set_sync_calls;
    fake::isr();
    EXPECT_EQ(fake::set_sync_calls, before + 1);

    std::printf("test_etpu_port_glue: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
