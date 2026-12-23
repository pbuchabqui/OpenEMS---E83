// Teste de host da cola do adaptador (etpu_port.cpp) contra falsos da API eTPU AN4907, do INTC e do TB.
// Cobre o que a camada pura nao cobre: estado acumulado (erros que get_states zera), sequencia de
// sincronismo, deteccao de borda de came por ciclo, RPM por ciclo e reescrita de FUEL/SPARK so quando muda.
// Os falsos imitam o comportamento lido em etpu_crank.c/etpu_cam.c: o CRANK acumula o erro (|=) e o zera
// no eTPU; o CAM sobrescreve (=) e zera. NAO prova nada sobre o eTPU real.
#include <cstdio>
#include <cstring>
#include <vector>

#include "drv/sensors.h"
#include "hal/adc.h"
#include "drv/ckp.h"
#include "engine/calibration.h"
#include "engine/ecu_sched.h"
#include "engine/engine_config.h"
#include "hal/timer.h"

#include "etpu_port.h"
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
uint32_t cycle_start = 0u;   // eng_cycle_tcr2_start do CRANK
int clear_flag_calls = 0;
int get_states_calls = 0;
e83_isr_t isr_by_src[256];
uint32_t prio_by_src[256];
e83_isr_t isr = nullptr;  // CRANK (fonte 68)
// Escritas no SIU/eMIOS, em ordem: 'P' = PCR, 'G' = GPDO, 'E' = eMIOS (a = n do pad ou offset, b = valor).
struct Ev {
    char kind;
    uint32_t a, b;
    bool operator==(const Ev& o) const { return kind == o.kind && a == o.a && b == o.b; }
};
std::vector<Ev> ev;
int prime_calls = 0;
ems::drv::CkpSnapshot prime_snap{};
int sensor_calls = 0;
std::vector<ems::drv::CkpSwSnapshot> mf;   // chamadas de misfire_on_tooth
ems::drv::CkpSnapshot sensor_snap{};
bool started = false;
int fuel_cfg_calls[4], fuel_upd_calls[4], spark_calls[4];
struct fuel_config_t fuel_last[4];
struct single_spark_config_t spark_ss_last[4];
uint8_t spark_gen_last[4];
uint32_t spark_multi_on_last[4];
uint32_t spark_max_last[4];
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
static uint32_t g_period_log[120];   // tooth_period_log do CRANK

extern "C" {
struct eTPU_struct* eTPU = &g_etpu_regs;
struct crank_instance_t crank_instance = {ETPU_CH_CRANK, 0, FS_ETPU_CRANK_FM0_USE_TRANS_FALLING, 58, 2, 120, 100,
                                          0, 0, 0, 0, 0, 0, 0, g_dummy_cpba, g_period_log};
struct cam_instance_t cam_instance = {ETPU_CH_CAM, 0, CAM_LOG_SIZE, g_dummy_cpba, fake::cam_log};
struct fuel_instance_t fuel_1_instance = {ETPU_CH_FUEL_1, 0, FS_ETPU_FUEL_FM0_ACTIVE_HIGH, 0, g_dummy_cpba};
struct fuel_instance_t fuel_2_instance = {ETPU_CH_FUEL_2, 0, FS_ETPU_FUEL_FM0_ACTIVE_HIGH, 0, g_dummy_cpba};
struct fuel_instance_t fuel_3_instance = {ETPU_CH_FUEL_3, 0, FS_ETPU_FUEL_FM0_ACTIVE_HIGH, 0, g_dummy_cpba};
struct fuel_instance_t fuel_4_instance = {ETPU_CH_FUEL_4, 0, FS_ETPU_FUEL_FM0_ACTIVE_HIGH, 0, g_dummy_cpba};
struct fuel_config_t fuel_config = {};
struct spark_instance_t spark_1_instance = {ETPU_CH_SPARK_1, 0, 0, 0, g_dummy_cpba, g_dummy_cpba};
struct spark_instance_t spark_2_instance = {ETPU_CH_SPARK_2, 0, 0, 0, g_dummy_cpba, g_dummy_cpba};
struct spark_instance_t spark_3_instance = {ETPU_CH_SPARK_3, 0, 0, 0, g_dummy_cpba, g_dummy_cpba};
struct spark_instance_t spark_4_instance = {ETPU_CH_SPARK_4, 0, 0, 0, g_dummy_cpba, g_dummy_cpba};
struct single_spark_config_t single_spark_config[1] = {};
struct spark_config_t spark_config = {};

uint32_t fs_etpu_crank_get_states(struct crank_instance_t*, struct crank_states_t* s) {
    ++fake::get_states_calls;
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
    ++fake::get_states_calls;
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
uint24_t fs_etpu_get_global_24(uint32_t) { return fake::cycle_start; }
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
    fake::spark_max_last[spark_idx(p)] = c->dwell_time_max;
    fake::spark_multi_off_last[spark_idx(p)] = c->multi_off_time;
    return FS_ETPU_ERROR_NONE;
}
int32_t e83_etpu_init(void) { return 0; }
void e83_etpu_start(void) { fake::started = true; }
int32_t e83_intc_install(uint32_t v, e83_isr_t isr, uint32_t p) {
    fake::isr_by_src[v & 0xFFu] = isr;
    fake::prio_by_src[v & 0xFFu] = p;
    if (v == 68u) { fake::isr = isr; }
    return E83_INTC_OK;
}
uint64_t e83_tb_read(void) { return fake::tb; }
void e83_test_pcr_write(uint16_t pcr, uint16_t v) { fake::ev.push_back({'P', pcr, v}); }
void e83_test_gpdo_write(uint16_t gpio, uint8_t v) { fake::ev.push_back({'G', gpio, v}); }
void e83_test_emios_write(uint32_t off, uint32_t v) { fake::ev.push_back({'E', off, v}); }
}  // extern "C"

// Hook de dente do OpenEMS (quick_crank.cpp, nao linkado aqui).
namespace ems::drv {
void prime_on_tooth(const CkpSnapshot& snap) noexcept {
    ++fake::prime_calls;
    fake::prime_snap = snap;
}
void misfire_on_tooth(const CkpSwSnapshot& snap) noexcept { fake::mf.push_back(snap); }
#ifndef E83_SENSOR_INTEGRA
void sensors_on_tooth(const CkpSnapshot& snap) noexcept {
    ++fake::sensor_calls;
    fake::sensor_snap = snap;
}
#endif
}  // namespace ems::drv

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
static E83PrimeDiag prime_diag() {
    E83PrimeDiag d{};
    e83_prime_diag(&d);
    return d;
}
static bool ev_is(const std::vector<fake::Ev>& want) {
    if (fake::ev == want) { return true; }
    std::printf("  escritas (%zu):", fake::ev.size());
    for (const auto& e : fake::ev) { std::printf(" %c%x=%x", e.kind, e.a, e.b); }
    std::printf("\n");
    return false;
}
constexpr uint32_t kCcr15 = 0x20Cu, kCadr15 = 0x200u, kCsr15 = 0x210u;
constexpr uint32_t kCcrMc = 0x02020610u;   // UCPREN, FEN, BSL = 11, MC para cima com clock interno
// Escritas de um prime nos cilindros de mask com largura pw.
static std::vector<fake::Ev> ev_prime_on(uint8_t mask, uint32_t pw) {
    std::vector<fake::Ev> v;
    for (uint32_t c = 0u; c < 4u; ++c) {
        if (((mask >> c) & 1u) == 0u) { continue; }
        v.push_back({'P', 116u + c, 0x0200u});   // pad em GPIO de saida (mostra o GPDO, em 0)
        v.push_back({'G', 116u + c, 1u});        // injetor aberto
    }
    v.push_back({'E', kCcr15, 0u});
    v.push_back({'E', kCadr15, pw});
    v.push_back({'E', kCsr15, 0x80008001u});
    v.push_back({'E', kCcr15, kCcrMc});
    return v;
}
static std::vector<fake::Ev> ev_prime_off(uint8_t mask) {
    std::vector<fake::Ev> v;
    for (uint32_t c = 0u; c < 4u; ++c) {
        if (((mask >> c) & 1u) == 0u) { continue; }
        v.push_back({'G', 116u + c, 0u});        // fecha antes de devolver o pad ao eTPU
        v.push_back({'P', 116u + c, 0x0600u});
    }
    v.push_back({'E', kCcr15, 0u});
    v.push_back({'E', kCsr15, 0x80008001u});
    return v;
}

int main() {
    ems::engine::cfg::g_eng_cfg.trigger_tooth0_engine_deg = 636u;   // dente 0 a 636 graus = TCR2 10600

    // Antes do ECU_Hardware_Init (o main pula ele sem clock e o laco segue): nada toca o eTPU nem os pads.
    {
        fake::crank = {7u, FS_ETPU_ENG_POS_FULL_SYNC, 5u, 5u, FS_ETPU_CRANK_ERR_STALL, 40000u, 40000u};
        const ems::drv::CkpSnapshot s0 = ems::drv::ckp_snapshot();
        EXPECT_EQ(static_cast<int>(s0.state), static_cast<int>(SyncState::WAIT_GAP));
        commit(100, 62500u, 125000u);
        EXPECT_EQ(ems::drv::ckp_stall_poll(0u), false);
        EXPECT_EQ(ems::drv::ckp_crank_active(0u), false);
        ecu_sched_on_stall();
        EXPECT_EQ(ecu_sched_fire_prime_pulse(4000u), 0u);
        EXPECT_EQ(ecu_sched_fuel_accepted(), 0u);
        EXPECT_EQ(fake::get_states_calls, 0);
        EXPECT_EQ(fake::sum(fake::fuel_cfg_calls) + fake::sum(fake::spark_calls), 0);
        EXPECT_EQ(fake::ev.size(), 0u);
        EXPECT_EQ(prime_diag().refused, 1u);
        fake::crank = {};
    }

    // Partida do hardware: IRQ do CRANK na fonte 68; pads dos injetores no eTPU (GPDO = 0 antes do PCR), eMIOS a
    // 1 us por tick (GPREN, GPRE = 79) e IRQ do eMIOS 15 na fonte 66, acima do CRANK.
    ECU_Hardware_Init();
    EXPECT_EQ(fake::isr != nullptr, true);
    EXPECT_EQ(fake::prio_by_src[68], 12u);
    EXPECT_EQ(fake::isr_by_src[66] != nullptr, true);
    EXPECT_EQ(fake::prio_by_src[66], 13u);
    EXPECT_EQ(fake::started, true);
    const bool init_ok = ev_is({{'G', 116u, 0u}, {'P', 116u, 0x0600u}, {'G', 117u, 0u}, {'P', 117u, 0x0600u},
                                {'G', 118u, 0u}, {'P', 118u, 0x0600u}, {'G', 119u, 0u}, {'P', 119u, 0x0600u},
                                {'E', 0u, 0x04004F00u}});
    EXPECT_EQ(init_ok, true);
    const e83_isr_t emios_isr = fake::isr_by_src[66];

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

    // Prime: um prime_on_tooth por dente novo. A 1a mudanca (vinda do SEEK) conta 1; depois a diferenca do
    // tooth_counter_gap, com a volta em 58.
    EXPECT_EQ(fake::prime_calls, 1);
    EXPECT_EQ(fake::prime_snap.tooth_period_ns, 1000000u);
    EXPECT_EQ(static_cast<int>(fake::prime_snap.state), static_cast<int>(SyncState::HALF_SYNC));
    fake::crank.counter_gap = 8u;
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(fake::prime_calls, 4);
    (void)ems::drv::ckp_snapshot();                 // nada mudou
    EXPECT_EQ(fake::prime_calls, 4);
    fake::crank.counter_gap = 57u;
    (void)ems::drv::ckp_snapshot();
    fake::crank.counter_gap = 2u;                   // 57 -> 58 -> (falha) 1 -> 2
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(fake::prime_calls, 4 + 49 + 3);

    // Pedido do OpenEMS em meio sincronismo: came de nivel nao confirmado (kUnknown) -> os 4. Ordem: PCR para
    // GPIO e depois GPDO = 1 em cada pad; eMIOS com o A escrito em modo GPIO e MC por ultimo.
    fake::ev.clear();
    EXPECT_EQ(ecu_sched_fuel_accepted(), 0u);       // meio sincronismo: o FUEL nao gera
    EXPECT_EQ(ecu_sched_fire_prime_pulse(12000u), 1u);
    EXPECT_EQ(ev_is(ev_prime_on(0x0Fu, 12000u)), true);
    EXPECT_EQ(prime_diag().fired, 1u);
    EXPECT_EQ(prime_diag().active_mask, 0x0Fu);
    // Outro pedido com o prime ativo: recusado, nada escrito.
    fake::ev.clear();
    EXPECT_EQ(ecu_sched_fire_prime_pulse(12000u), 0u);
    EXPECT_EQ(fake::ev.size(), 0u);
    EXPECT_EQ(prime_diag().refused, 2u);
    // IRQ do eMIOS: para o canal, e por pad GPDO = 0 antes de devolver ao eTPU.
    fake::ev.clear();
    emios_isr();
    std::vector<fake::Ev> want = {{'E', kCcr15, 0u}, {'E', kCsr15, 0x80008001u}};
    for (const auto& e : ev_prime_off(0x0Fu)) { want.push_back(e); }
    EXPECT_EQ(ev_is(want), true);
    EXPECT_EQ(prime_diag().active_mask, 0u);
    // Teto de 30 ms, como o STM32.
    fake::ev.clear();
    ecu_sched_fire_prime_pulse(90000u);
    EXPECT_EQ(fake::ev.size() > 9u && fake::ev[9].b == 30000u, true);
    emios_isr();
    // Retaguarda: sem IRQ do eMIOS, o watchdog_poll fecha 1 ms depois do fim previsto (5 ms + 1 ms).
    ecu_sched_fire_prime_pulse(5000u);
    fake::tb += 5u * 80000u + 40000u;               // 5,5 ms
    fake::ev.clear();
    ecu_sched_watchdog_poll();
    EXPECT_EQ(fake::ev.size(), 0u);
    EXPECT_EQ(prime_diag().active_mask, 0x0Fu);
    fake::tb += 80000u;                             // 6,5 ms
    ecu_sched_watchdog_poll();
    EXPECT_EQ(ev_is(ev_prime_off(0x0Fu)), true);
    EXPECT_EQ(prime_diag().backstop, 1u);
    // Mascara de corte: os cilindros cortados ficam de fora; tudo cortado = recusado.
    ecu_sched_set_inj_inhibit_mask(0x05u);
    fake::ev.clear();
    ecu_sched_fire_prime_pulse(4000u);
    EXPECT_EQ(ev_is(ev_prime_on(0x0Au, 4000u)), true);
    EXPECT_EQ(prime_diag().last_mask, 0x0Au);
    fake::ev.clear();
    ecu_sched_on_stall();                           // estol com prime ativo: fecha
    const bool off_first = fake::ev.size() >= 4u && fake::ev[0] == fake::Ev{'G', 117u, 0u} &&
                           fake::ev[1] == fake::Ev{'P', 117u, 0x0600u};
    EXPECT_EQ(off_first, true);
    EXPECT_EQ(prime_diag().active_mask, 0u);
    ecu_sched_set_inj_inhibit_mask(0x0Fu);
    const uint32_t refused0 = prime_diag().refused;
    EXPECT_EQ(ecu_sched_fire_prime_pulse(4000u), 0u);
    EXPECT_EQ(prime_diag().refused, refused0 + 1u);
    ecu_sched_set_inj_inhibit_mask(0u);
    // Grupo pelo nivel do came travado no IRQ da falha, nao no disparo. Came alto = PHASE_A; no IRQ (dente da
    // falha) alto, no disparo ja baixo. Dente 1 da PHASE_A = 642 graus: admissoes do 3 e do 1 a seguir.
    e83_prime_set_cam_level(1u);
    g_etpu_regs.CHAN[ETPU_CH_CAM].SCR.B.IPS = 1u;
    fake::isr();                                    // IRQ em FIRST_HALF_SYNC
    g_etpu_regs.CHAN[ETPU_CH_CAM].SCR.B.IPS = 0u;
    fake::ev.clear();
    ecu_sched_fire_prime_pulse(4000u);
    EXPECT_EQ(ev_is(ev_prime_on(0x0Au, 4000u)), true);
    emios_isr();
    // O IRQ seguinte com o came baixo: PHASE_B (282 graus), cilindros 0 e 2.
    fake::isr();
    fake::ev.clear();
    ecu_sched_fire_prime_pulse(4000u);
    EXPECT_EQ(ev_is(ev_prime_on(0x05u, 4000u)), true);
    emios_isr();
    e83_prime_set_cam_level(0u);
    // Sem pedido (pw 0) nada acontece; teste de saidas fecha um prime ativo.
    fake::ev.clear();
    EXPECT_EQ(ecu_sched_fire_prime_pulse(0u), 0u);
    EXPECT_EQ(fake::ev.size(), 0u);
    ecu_sched_fire_prime_pulse(4000u);
    ecu_sched_test_all_outputs_safe();
    EXPECT_EQ(prime_diag().active_mask, 0u);

    // PRE_FULL_SYNC com duas subidas no log: ruido, sem set_sync.
    fake::clear_flag_calls = 0;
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
    // Depois de um estouro do TCR2 (1398 ciclos = 16776000 ticks) a fase nao pode andar.
    fake::cycle_start = 16776000u;
    g_etpu_regs.TB2R_A.R = (16776000u + 10700u) & 0xFFFFFFu;
    EXPECT_EQ(ems::drv::ckp_snapshot().phase_A, true);
    g_etpu_regs.TB2R_A.R = (16776000u + 4600u) & 0xFFFFFFu;
    EXPECT_EQ(ems::drv::ckp_snapshot().phase_A, false);
    fake::cycle_start = 0u;

    // Commit: 10 graus, dwell 1 ms, pulso 2 ms -> 4 SPARK e 4 FUEL configurados e liberados.
    fake::clear_calls();
    commit(100, 62500u, 125000u);
    EXPECT_EQ(fake::sum(fake::spark_calls), 4);
    EXPECT_EQ(fake::sum(fake::fuel_cfg_calls), 4);
    EXPECT_EQ(fake::spark_ss_last[2].end_angle, 167);
    EXPECT_EQ(fake::spark_ss_last[2].dwell_time, 40000u);
    EXPECT_EQ(fake::spark_max_last[2], 120000u);              // 1 ms + folga de 2 ms
    EXPECT_EQ(fake::spark_gen_last[2], FS_ETPU_SPARK_GENERATION_ALLOWED);
    EXPECT_EQ(fake::fuel_last[0].angle_normal_end, 6333);
    EXPECT_EQ(fake::fuel_last[0].injection_time, 80000u);
    EXPECT_EQ(fake::fuel_last[0].generation_disable, FS_ETPU_FUEL_GENERATION_ALLOWED);

    // Teto do dwell segue o pedido: 6,3 ms (partida a 9 V) -> 8,82 ms; de volta a 1 ms, o teto volta a 3 ms.
    commit(100, 393750u, 125000u);
    EXPECT_EQ(fake::spark_ss_last[2].dwell_time, 252000u);
    EXPECT_EQ(fake::spark_max_last[2], 352800u);
    commit(100, 62500u, 125000u);
    EXPECT_EQ(fake::spark_max_last[2], 120000u);

    // FULL_SYNC: o FUEL injeta, salvo com os quatro cortados.
    EXPECT_EQ(ecu_sched_fuel_accepted(), 1u);
    ecu_sched_set_inj_inhibit_mask(0x0Fu);
    EXPECT_EQ(ecu_sched_fuel_accepted(), 0u);
    ecu_sched_set_inj_inhibit_mask(0u);
    // Prime em FULL_SYNC: recusado (o FUEL ja injeta; trocar o pad cortaria um pulso).
    fake::ev.clear();
    EXPECT_EQ(ecu_sched_fire_prime_pulse(4000u), 0u);
    EXPECT_EQ(fake::ev.size(), 0u);
    // Prime em PRE_FULL_SYNC que atravessa a entrada em FULL_SYNC: o FUEL dos cilindros no prime fica desligado
    // enquanto o pad esta em GPIO e volta no commit seguinte ao fim.
    fake::crank.eng_pos = FS_ETPU_ENG_POS_PRE_FULL_SYNC;
    ecu_sched_fire_prime_pulse(4000u);
    EXPECT_EQ(prime_diag().active_mask, 0x0Fu);
    fake::crank.eng_pos = FS_ETPU_ENG_POS_FULL_SYNC;
    commit(100, 62500u, 125000u);
    EXPECT_EQ(fake::fuel_last[0].generation_disable, FS_ETPU_FUEL_GENERATION_DISABLED);
    EXPECT_EQ(fake::fuel_last[3].generation_disable, FS_ETPU_FUEL_GENERATION_DISABLED);
    emios_isr();
    commit(100, 62500u, 125000u);
    EXPECT_EQ(fake::fuel_last[0].generation_disable, FS_ETPU_FUEL_GENERATION_ALLOWED);
    EXPECT_EQ(fake::fuel_last[3].generation_disable, FS_ETPU_FUEL_GENERATION_ALLOWED);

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
    // Mesma borda um estouro do TCR2 depois: mesmo angulo.
    fake::cycle_start = 16776000u;
    fake::cam_log[0] = port::kCamLogRising | ((16776000u + 1300u) & 0xFFFFFFu);
    fake::crank.counter_cycle = 1u;
    fake::cam = {1u, 0u, 0u};
    (void)ems::drv::ckp_snapshot();
    EXPECT_EQ(ems::drv::ckp_get_cam_edge(&ang), 4u);
    EXPECT_EQ(ang, 1620u);
    fake::cycle_start = 0u;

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

    // ---- conferencia da fase do came em FULL_SYNC (A4) -----------------------------------------------------------
    // tooth0 = 10600 ticks no ciclo. Referencia 0: volta certa = [10600, 4600), errada = [4600, 10600).
    {
        constexpr uint32_t R = port::kCamLogRising;
        constexpr uint32_t kGood = 1000u, kBad = 7000u, kNearGap = 4550u + 100u;
        uint32_t t = 0u;                    // inicio do ciclo corrente, multiplo de 12000
        uint8_t counter = 100u;
        auto resync = [&](bool falling, uint8_t ref) {
            fake::crank.eng_pos = FS_ETPU_ENG_POS_SEEK;
            (void)ems::drv::ckp_snapshot();
            ems::hal::tim5_ic_set_capture_polarity(true, falling);
            ems::drv::ckp_set_cmp_ref_half(ref);
            fake::crank.eng_pos = FS_ETPU_ENG_POS_PRE_FULL_SYNC;
            fake::crank.counter_cycle = 1u;
            fake::cam_log[0] = (falling ? 0u : R) | kGood;
            fake::cam = {1u, 0u, 0u};
            fake::isr();
            fake::crank.eng_pos = FS_ETPU_ENG_POS_FULL_SYNC;
            counter = 100u;
            fake::crank.counter_cycle = counter;
            (void)ems::drv::ckp_snapshot();
        };
        // Um ciclo: vira o contador, poe as bordas no log e le duas vezes.
        auto cycle = [&](std::initializer_list<uint32_t> edges, uint32_t item_bits = port::kCamLogRising) {
            t += 12000u;
            uint8_t n = 0u;
            for (uint32_t e : edges) { fake::cam_log[n++] = item_bits | ((t + e) & 0xFFFFFFu); }
            fake::cam = {n, 0u, 0u};
            counter = 2u;
            fake::crank.counter_cycle = counter;
            (void)ems::drv::ckp_snapshot();
            fake::crank.counter_cycle = 60u;
            return ems::drv::ckp_snapshot();
        };
        auto full = [](const ems::drv::CkpSnapshot& x) { return x.state == SyncState::FULL_SYNC; };

        resync(false, 0u);
        const uint32_t lost0 = ems::drv::ckp_get_cam_lost_count();
        // Antes da 1a virada de ciclo nada e conferido.
        fake::cam_log[0] = R | kBad;
        fake::cam_log[1] = R | (kBad + 12000u);
        fake::cam_log[2] = R | (kBad + 24000u);
        fake::cam_log[3] = R | (kBad + 36000u);
        fake::cam = {4u, 0u, 0u};
        EXPECT_EQ(full(ems::drv::ckp_snapshot()), true);
        for (int i = 0; i < 6; ++i) { EXPECT_EQ(full(cycle({kGood})), true); }
        // Um e dois ciclos ruins, depois um bom: nada.
        EXPECT_EQ(full(cycle({kBad})), true);
        EXPECT_EQ(full(cycle({kBad})), true);
        EXPECT_EQ(full(cycle({kGood})), true);
        // Ruido junto com a borda certa, todo ciclo, antes ou depois dela.
        for (int i = 0; i < 5; ++i) { EXPECT_EQ(full(cycle({kGood, kBad})), true); }
        for (int i = 0; i < 5; ++i) { EXPECT_EQ(full(cycle({kBad, kBad + 50u, kGood})), true); }
        // Came ausente e borda perto da falha nao decidem.
        for (int i = 0; i < 5; ++i) { EXPECT_EQ(full(cycle({})), true); }
        for (int i = 0; i < 5; ++i) { EXPECT_EQ(full(cycle({kNearGap})), true); }
        // Borda errada em posicoes diferentes a cada ciclo (ruido): nao confirma.
        for (int i = 0; i < 6; ++i) { EXPECT_EQ(full(cycle({(i & 1) != 0 ? 7000u : 9000u})), true); }
        EXPECT_EQ(full(cycle({kGood})), true);
        // Mudar referencia e polaridade em marcha so vale no proximo sincronismo.
        ems::drv::ckp_set_cmp_ref_half(1u);
        ems::hal::tim5_ic_set_capture_polarity(true, true);
        for (int i = 0; i < 4; ++i) { EXPECT_EQ(full(cycle({kGood})), true); }
        for (int i = 0; i < 4; ++i) { EXPECT_EQ(full(cycle({kBad}, 0u)), true); }   // descidas nao contam
        EXPECT_EQ(ems::drv::ckp_get_cam_lost_count(), lost0);
        // Fase errada de verdade: corta no 3o ciclo.
        ems::hal::tim5_ic_set_capture_polarity(true, false);
        ems::drv::ckp_set_cmp_ref_half(0u);
        commit(120, 62500u, 156250u);
        EXPECT_EQ(fake::fuel_last[0].generation_disable, FS_ETPU_FUEL_GENERATION_ALLOWED);
        EXPECT_EQ(full(cycle({kBad})), true);
        EXPECT_EQ(full(cycle({kBad})), true);
        ems::drv::CkpSnapshot x = cycle({kBad});
        EXPECT_EQ(static_cast<int>(x.state), static_cast<int>(SyncState::LOSS_OF_SYNC));
        EXPECT_EQ(x.cmp_confirms, 0u);
        EXPECT_EQ(ecu_sched_is_sequential(), 0u);
        EXPECT_EQ(ems::drv::ckp_get_cam_lost_count(), lost0 + 1u);
        commit(120, 62500u, 156250u);
        EXPECT_EQ(fake::fuel_last[0].generation_disable, FS_ETPU_FUEL_GENERATION_DISABLED);
        EXPECT_EQ(fake::spark_gen_last[0], FS_ETPU_SPARK_GENERATION_DISABLED);
        EXPECT_EQ(full(cycle({kGood})), false);   // travado ate o stall
        // Stall e sincronismo novo: volta a valer.
        resync(false, 0u);
        EXPECT_EQ(full(ems::drv::ckp_snapshot()), true);
        commit(120, 62500u, 156250u);
        EXPECT_EQ(fake::fuel_last[0].generation_disable, FS_ETPU_FUEL_GENERATION_ALLOWED);
        EXPECT_EQ(fake::spark_gen_last[0], FS_ETPU_SPARK_GENERATION_ALLOWED);
        // Referencia 1: a volta certa e a outra (o set_sync poe tooth0 + 0, a borda de kBad passa a ser a boa).
        resync(false, 1u);
        for (int i = 0; i < 4; ++i) { EXPECT_EQ(full(cycle({kBad})), true); }
        cycle({kGood});
        cycle({kGood});
        EXPECT_EQ(full(cycle({kGood})), false);
        // Polaridade de descida: conferem as descidas, as subidas nao contam.
        resync(true, 0u);
        cycle({kGood}, 0u);
        for (int i = 0; i < 4; ++i) { EXPECT_EQ(full(cycle({kBad})), true); }
        cycle({kBad}, 0u);
        cycle({kBad}, 0u);
        EXPECT_EQ(full(cycle({kBad}, 0u)), false);
        // Fase errada com ruido no mesmo ciclo, depois da borda: ainda detecta no 3o ciclo.
        resync(false, 0u);
        cycle({kGood});
        cycle({kBad, kBad + 50u});
        cycle({kBad, kBad + 50u});
        EXPECT_EQ(full(cycle({kBad, kBad + 50u})), false);
        // Fase errada com cada borda lida duas vezes (o contador volta antes do reset do log).
        resync(false, 0u);
        cycle({kGood});
        for (int i = 0; i < 3; ++i) {
            cycle({kBad});
            fake::crank.counter_cycle = 1u;
            (void)ems::drv::ckp_snapshot();
        }
        EXPECT_EQ(full(ems::drv::ckp_snapshot()), false);
        // Deteccao atravessando o estouro do TCR2.
        resync(false, 0u);
        t = 1397u * 12000u;
        fake::cycle_start = t;
        cycle({kGood});
        cycle({kBad});
        cycle({kBad});
        EXPECT_EQ(full(cycle({kBad})), false);
        fake::cycle_start = 0u;
    }

#ifdef E83_SENSOR_INTEGRA
    // Ponta a ponta com o sensors.cpp do OpenEMS e o ADC falso dele: os dentes contados no tick publicam MAP e TPS.
    {
        using ems::hal::AdcPrimaryChannel;
        ems::drv::sensors_init();
        fake::crank = {};
        e83_sensor_teeth_enable();
        uint32_t n = 0u;
        auto run_teeth = [&n](uint32_t count) {
            for (uint32_t i = 0u; i < count; ++i, ++n) {
                fake::crank = {7u, FS_ETPU_ENG_POS_FIRST_HALF_SYNC, static_cast<uint8_t>(n % 58u + 1u),
                               static_cast<uint8_t>(n % 116u + 1u), 0u, 40000u, 40000u};
                e83_sensor_teeth_tick();
            }
        };
        ems::hal::adc_test_set_raw_primary(AdcPrimaryChannel::MAP, 1000u);
        ems::hal::adc_test_set_raw_primary(AdcPrimaryChannel::TPS, 1000u);
        run_teeth(58u * 4u);
        const ems::drv::SensorData a = ems::drv::sensors_get();
        ems::hal::adc_test_set_raw_primary(AdcPrimaryChannel::MAP, 3000u);
        ems::hal::adc_test_set_raw_primary(AdcPrimaryChannel::TPS, 3000u);
        run_teeth(58u * 4u);
        const ems::drv::SensorData b = ems::drv::sensors_get();
        EXPECT_EQ(a.map_bar_x1000 > 0u && b.map_bar_x1000 > a.map_bar_x1000 + 500u, true);
        EXPECT_EQ(b.tps_pct_x10 > a.tps_pct_x10 + 200u, true);
    }
#else
    // Dentes para os sensores (e83_sensor_teeth_tick): uma chamada de sensors_on_tooth por dente, sem depender de
    // quem mais le o CRANK.
    {
        auto crank_at = [](uint8_t pos, uint32_t n, uint32_t period) {
            fake::crank = {7u, pos, static_cast<uint8_t>(n % 58u + 1u),
                           static_cast<uint8_t>(n % 116u + 1u), 0u, period, period};
        };
        fake::crank = {};
        (void)ems::drv::ckp_snapshot();
        // Antes do enable (boot): nenhum dente chega aos sensores.
        crank_at(FS_ETPU_ENG_POS_FULL_SYNC, 3u, 40000u);
        fake::sensor_calls = 0;
        e83_sensor_teeth_tick();
        EXPECT_EQ(fake::sensor_calls, 0);
        fake::crank = {};
        e83_sensor_teeth_enable();
        for (int i = 0; i < 5; ++i) { e83_sensor_teeth_tick(); }
        EXPECT_EQ(fake::sensor_calls, 0);                       // parado

        // SEEK: uma chamada por mudanca vista, com periodo 0.
        crank_at(FS_ETPU_ENG_POS_SEEK, 0u, 40000u);
        e83_sensor_teeth_tick();
        e83_sensor_teeth_tick();
        EXPECT_EQ(fake::sensor_calls, 1);
        EXPECT_EQ(fake::sensor_snap.tooth_period_ns, 0u);

        // Roda girando: posicao real = volta * 60 + dente (0..57), com jitter no tick e outro leitor no meio.
        for (const uint32_t rpm : {200u, 1000u, 3000u, 7000u}) {
            const uint32_t tooth_us = 1000000u / rpm;
            const uint32_t teeth = 58u * 40u;
            auto at_us = [tooth_us](uint32_t n) { return (n / 58u * 60u + n % 58u) * tooth_us; };
            fake::crank = {};
            e83_sensor_teeth_tick();
            fake::sensor_calls = 0;
            uint32_t n = 0u, now = 0u, step = 0u;
            crank_at(FS_ETPU_ENG_POS_FIRST_HALF_SYNC, 0u, 40000u);
            e83_sensor_teeth_tick();                            // primeiro dente visto
            while (n + 1u < teeth) {
                now += 700u + (step++ % 7u) * 100u;             // 0,7 a 1,3 ms
                while (n + 1u < teeth && at_us(n + 1u) <= now) { ++n; }
                crank_at(FS_ETPU_ENG_POS_FIRST_HALF_SYNC, n, 40000u);
                if (step % 3u == 0u) { (void)ems::drv::ckp_snapshot(); }
                e83_sensor_teeth_tick();
                if (fake::sensor_calls != static_cast<int>(n + 1u)) { break; }
                EXPECT_EQ(fake::sensor_snap.tooth_index, n % 58u);
            }
            EXPECT_EQ(fake::sensor_calls, static_cast<int>(teeth));
        }

        // Stall: no maximo a chamada da mudanca, e depois nada.
        fake::sensor_calls = 0;
        fake::crank = {};
        for (int i = 0; i < 20; ++i) { e83_sensor_teeth_tick(); }
        EXPECT_EQ(fake::sensor_calls <= 1, true);
    }

    // Periodos para o misfire_on_tooth, do registro por dente do CRANK, com os dois ajustes de fase do set_sync.
    for (const uint8_t ref : {0u, 1u}) {
        fake::crank = {};
        e83_sensor_teeth_tick();
        ems::drv::ckp_set_cmp_ref_half(ref);
        ems::hal::tim5_ic_set_capture_polarity(true, false);
        fake::crank.eng_pos = FS_ETPU_ENG_POS_PRE_FULL_SYNC;
        fake::cam_log[0] = port::kCamLogRising | 1000u;
        fake::cam = {1u, 0u, 0u};
        fake::isr();
        for (uint32_t i = 0u; i < 120u; ++i) { g_period_log[i] = 0xAB000000u | (40000u + i * 40u); }
        const bool pos0_a = ref == 1u;    // ref 1: a posicao 0 e o dente 0 da PHASE_A (decode_cam_log)
        fake::cam = {0u, 0u, 0u};
        auto at = [](uint8_t counter) {
            fake::crank = {7u, FS_ETPU_ENG_POS_FULL_SYNC, static_cast<uint8_t>((counter - 1u) % 60u + 1u),
                           counter, 0u, 40000u, 40000u};
            fake::mf.clear();
            e83_sensor_teeth_tick();
        };
        auto full = [](const ems::drv::CkpSwSnapshot& x) { return x.state == SyncState::FULL_SYNC; };
        // Posicoes [from, to) entregues em ordem, sem as da falha.
        auto expect_range = [&](uint32_t from, uint32_t to) {
            size_t k = 0u;
            for (uint32_t pos = from; pos != to; pos = (pos + 1u) % 120u) {
                if (pos % 60u >= 58u) { continue; }
                if (k >= fake::mf.size()) { break; }
                EXPECT_EQ(full(fake::mf[k]), true);
                EXPECT_EQ(fake::mf[k].tooth_index, pos % 60u);
                EXPECT_EQ(fake::mf[k].phase_A, (pos < 60u) == pos0_a);
                EXPECT_EQ(fake::mf[k].tooth_period_ns, (40000u + pos * 40u) * 25u);
                ++k;
            }
            uint32_t n = 0u;
            for (uint32_t pos = from; pos != to; pos = (pos + 1u) % 120u) { n += pos % 60u < 58u ? 1u : 0u; }
            EXPECT_EQ(fake::mf.size(), n);
        };
        at(10u);                                   // entrada: so o aviso de reinicio, nada do que ja estava gravado
        EXPECT_EQ(fake::mf.size(), 1u);
        EXPECT_EQ(full(fake::mf[0]), false);
        at(10u);
        EXPECT_EQ(fake::mf.size(), 0u);
        at(13u); expect_range(9u, 12u);            // ate a anterior a atual
        at(121u);                                  // instante da volta do ciclo: espera
        EXPECT_EQ(fake::mf.size(), 0u);
        at(57u); expect_range(12u, 56u);
        at(65u); expect_range(56u, 64u);           // falha e troca de fase
        at(119u); expect_range(64u, 118u);
        at(3u); expect_range(118u, 2u);            // volta 120 -> 1
        at(80u);                                   // atraso de mais de meio ciclo: recomeca
        EXPECT_EQ(fake::mf.size(), 1u);
        EXPECT_EQ(full(fake::mf[0]), false);
        fake::crank = {};
        fake::mf.clear();
        e83_sensor_teeth_tick();
        e83_sensor_teeth_tick();
        EXPECT_EQ(fake::mf.size(), 1u);            // perda de sincronismo: um aviso, uma vez
        EXPECT_EQ(full(fake::mf[0]), false);
    }
#endif

    std::printf("test_etpu_port_glue: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
