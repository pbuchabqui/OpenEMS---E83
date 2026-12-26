// =============================================================================
// OpenEMS na E83 (MPC5565, e200z6 a 80 MHz): porte do src/main_stm32.cpp do commit fixado em
// firmware/openems_link/OPENEMS_COMMIT. NUNCA RODOU: compilado e linkado (link_openems.sh). O que ainda nao tem driver
// (ETB, wastegate, GPIO e PWM auxiliares, flex fuel, A/C, SD) e HAL inerte (openems_port/hal_inert_e83.cpp): nao toca
// em pino. Inerte nao e estado seguro: energizar com borboleta, bomba e reles desconectados ate o mapa de pinos.
//
// Mesma ordem de inicializacao e mesmos slots do laco (2/10/20/50/100/500 ms, comms e ETB a 2 ms) do original.
// Desvios, todos marcados com "E83:" no codigo:
//   - Clock: e83_clock_init (FMPLL a 80 MHz) + e83_flash_biu_init no lugar do system_stm32_init. Sem lock, segue
//     como o STM32 sem PLL: sem eTPU (sem sincronismo, nenhuma saida) e com DTC CLOCK_FAULT. O adaptador nao toca
//     o eTPU sem o e83_etpu_init (s_etpu_ready). millis() fica errado nesse caso (o TB conta no clock do reset).
//   - Base de tempo: e83_timebase_init (DEC a 1 ms) e e83_irq_enable no lugar do SysTick e do "cpsie i".
//   - Tick de 1 ms (e83_tick_hook) chama ecu_sched_watchdog_poll, como o ecu_sched_systick_hook do STM32: a
//     retaguarda do prime roda mesmo com o laco parado.
//   - Removidos por nao existirem na E83: LED PB2, USB CDC e a espera de 300 ms pela enumeracao, tim5_ic_init e
//     out_oc_hw_init (o eTPU faz CKP e saidas no ECU_Hardware_Init), nvm_boot_first_op (errata de Flash do
//     STM32), cs_prof_init (DWT do Cortex-M), NVIC (o IRQ do CRANK e instalado no ECU_Hardware_Init), SD e
//     datalog (a E83 nao tem cartao).
//   - ECU_Hardware_Init so com o clock bom: ele da partida no eTPU, que mede tempo no TCR1.
//   - Watchdog: o do nucleo e200z6 (mpc5565/watchdog.h) no lugar do IWDG. Liga logo depois do e83_timebase_init
//     com reset entre 6,7 e 10 s (o STM32 usa 10 s no boot) e estreita antes do laco para 0,84-1,26 s (o STM32
//     usa 0,8 s). iwdg_kick() chama e83_wdt_kick(); a condicao de kick pelo slot do ETB (g_etb_alive_ms) fica
//     como no original. Kick nunca no tick (e83_tick_hook): o link_openems.sh confere.
//   - Causa do ultimo reset (SIU_RSR + TSR[WRS]) capturada no inicio, em e83_last_reset (sysinfo.h).
//   - NVM: log de registros em L4/L5 (openems_port/nvm_e83.cpp, mpc5565/flash_nvm.c). e83_nvm_flash_init libera
//     gravar e apagar so com o PLL travado (errata e605). A compactacao do log roda pelo mesmo caminho do flush
//     adaptativo (motor parado ou compactacao em curso), sem mudar o laco.
//   - Transporte: UART pela HAL generica (hal/uart.h, driver do eSCI) e tuning pelo CAN
//     (EMS_TUNING_CAN=1 no build); sem USB.
// =============================================================================

#include <cstdint>
#include <cstring>

#include "etpu_port.h"
#include "app/can_rx_map.h"
#include "app/can_stack.h"
#include "app/nvm_boot.h"
#include "app/tuning_can.h"
#include "app/ui_protocol.h"
#include "drv/ckp.h"
#include "drv/sensors.h"
#include "engine/auxiliaries.h"
#include "engine/calibration.h"
#include "engine/constants.h"
#include "engine/cut_reason.h"
#include "engine/diagnostic_manager.h"
#include "engine/dtc_monitor.h"
#include "engine/ecu_sched.h"
#include "engine/engine_calc.h"
#include "engine/engine_config.h"
#include "engine/etb_autocal.h"
#include "engine/etb_control.h"
#include "engine/ewg_control.h"
#include "engine/fuel_calc.h"
#include "engine/fuel_trim.h"
#include "engine/ign_calc.h"
#include "engine/knock.h"
#include "engine/limp_gating.h"
#include "engine/map_estimator.h"
#include "engine/map_window.h"
#include "engine/math_utils.h"
#include "engine/misfire_detect.h"
#include "engine/output_test.h"
#include "engine/quick_crank.h"
#include "engine/sensors_diag.h"
#include "engine/spark_skip.h"
#include "engine/torque_manager.h"
#include "engine/transient_fuel.h"
#include "engine/vehicle_inputs.h"
#include "engine/xtau_autocalib.h"
#include "hal/ac_request.h"
#include "hal/adc.h"
#include "hal/can.h"
#include "hal/critical_section.h"
#include "hal/etb_driver.h"
#include "hal/flash.h"
#include "hal/flex_fuel.h"
#include "hal/system.h"
#include "hal/timer.h"
#include "hal/uart.h"

// E83: HAL do MPC5565 (no lugar dos headers do STM32).
extern "C" {
#include "can_e83.h"
#include "uart.h"
#include "boot_entry.h"
#include "clock.h"
#include "flash_biu.h"
#include "intc.h"
#include "flash_nvm.h"
#include "sysinfo.h"
#include "timebase.h"
#include "watchdog.h"
}

// =============================================================================
// Estado de background (do firmware)
// =============================================================================

static constexpr uint16_t kCalibPageBytes = 512u;
alignas(4) static uint8_t g_calib_page0[kCalibPageBytes];

volatile uint32_t g_flash_write_faults = 0u;  // falhas de leitura/escrita da NVM

static int8_t g_last_advance_deg = 0;
static int16_t g_last_advance_x10 = 0;
// Spark retard from torque manager (TC/launch), updated in 2 ms ETB slot.
static int16_t g_torque_spark_retard_deg = 0;
static uint8_t g_last_pw_ms_x10 = 0u;
static int8_t g_last_stft_pct = 0;
static uint8_t g_last_lambda_target_d4 = 0u;
// MAP estimado do ultimo tick de 2 ms: fonte unica para os consumidores de 100 ms (STFT/alvo lambda).
static uint16_t g_last_map_fused_x100 = 0u;
static int8_t g_last_ltft_pct = 0;

static bool g_limp_active = false;
static bool g_limp_rpm_cut = false;

// DIAG rev-limit (dump 'D'): declaradas so por extern no app/ui_protocol.cpp e engine/limp_gating.cpp.
uint32_t g_dbg_rev_limit_trips = 0u;
uint32_t g_dbg_rev_limit_rpm_x10 = 0u;
uint32_t g_dbg_rev_limit_rpm_max = 0u;

static uint32_t g_last_net_pw_us = 0u;
// Correcao barometrica: amostra o MAP com o motor parado ha >= 2 s (bloco de baro no laco de 100 ms).
static uint32_t g_baro_stopped_since_ms = 0u;
static bool g_baro_sampled = false;
static uint32_t g_loop2ms_last_us = 0u;
static uint32_t g_loop2ms_max_us = 0u;

static constexpr uint16_t kMapMinBarX100 = 10u;
static constexpr uint16_t kMapMaxBarX100 = 300u;
static constexpr uint16_t kLambdaMinMilli = 700u;
static constexpr uint16_t kLambdaMaxMilli = 1400u;

static bool g_etb_initialized = false;
static bool g_clock_ok = false;  // E83: resultado do e83_clock_init (system_clock_ok)

// =============================================================================
// HAL de sistema da E83 (hal/system.h)
// =============================================================================

// E83: o FMPLL travou em 80 MHz. Sem lock o chip segue no clock do reset (ver o cabecalho).
bool system_clock_ok(void) noexcept { return g_clock_ok; }
// E83: watchdog do nucleo e200z6 (o MPC5565 nao tem outro). Ver mpc5565/watchdog.h.
void iwdg_kick(void) noexcept { e83_wdt_kick(); }

// =============================================================================
// Utilitarios
// =============================================================================

static inline bool elapsed(uint32_t now, uint32_t last, uint32_t period) noexcept {
    return static_cast<uint32_t>(now - last) >= period;
}

static inline uint16_t build_status_bits(const ems::drv::CkpSnapshot& snap,
                                         const ems::drv::SensorData& sensors) noexcept {
    uint16_t status = 0u;
    if (snap.state == ems::drv::SyncState::FULL_SYNC) { status |= ems::app::STATUS_SYNC_FULL; }
    if (snap.phase_A) { status |= ems::app::STATUS_PHASE_A; }
    if (sensors.fault_bits != 0u || sensors.vbatt_fault) { status |= ems::app::STATUS_SENSOR_FAULT; }
    if (g_rev_limit_active) { status |= ems::app::STATUS_REV_LIMIT; }
    if (ems::engine::torque_manager_get_launch_active() != 0u) { status |= ems::app::STATUS_LAUNCH_ACTIVE; }
    if (ems::engine::torque_manager_get_tc_reduction() > 0u) { status |= ems::app::STATUS_TC_ACTIVE; }
    if (ems::engine::engine_calc_limp_active()) { status |= ems::app::STATUS_LIMP_MODE; }
    if (ems::engine::etb_control_follow_fault()) { status |= ems::app::STATUS_ETB_LIMP; }
    if (ems::engine::xtau_is_learning()) { status |= ems::app::STATUS_XTAU_LEARN; }
    return status;
}

using ems::engine::clamp_u16;

static inline int8_t clamp_i8(int16_t v, int8_t lo, int8_t hi) noexcept {
    if (v < lo) { return lo; }
    if (v > hi) { return hi; }
    return static_cast<int8_t>(v);
}

// Transporte a 2 ms: UART <-> protocolo e tuning pelo CAN. E83: sem USB CDC (o espelho no USB saiu).
static inline void comms_pump() noexcept {
    const uint32_t now_ms = millis();
    ems::hal::uart0_poll_rx(32u);
    {
        uint8_t b = 0u;
        while (ems::hal::uart0_rx_pop(b)) {
            if (ems::app::tuning_rx_allowed(ems::app::Transport::SERIAL, now_ms)) { ems::app::ui_rx_byte(b); }
        }
    }
    // Tuning pelo CAN: o dreno do RX e o do can_stack (unico leitor do FIFO) e passa o ID de tuning ao ISO-TP.
    if (ems::app::kTuningCanEnabled) { ems::app::can_stack_rx_pump(now_ms); }
    ems::app::ui_process();
    ems::app::tuning_can_pump(now_ms);

    // Drena ui_tx -> UART no espaco livre do UART (no original, o menor entre UART e USB).
    const uint16_t budget = ems::hal::uart0_tx_free();
    uint8_t tx_buf[32] = {};
    uint16_t tx_n = 0u;
    const uint16_t cap = budget < sizeof(tx_buf) ? budget : static_cast<uint16_t>(sizeof(tx_buf));
    while (ems::app::tuning_serial_tx_allowed(now_ms) && tx_n < cap && ems::app::ui_tx_pop(tx_buf[tx_n])) {
        ++tx_n;
    }
    for (uint16_t i = 0u; i < tx_n; ++i) { ems::hal::uart0_tx_push(tx_buf[i]); }
    ems::hal::uart0_tx_poll_nb(16u);
}

// Ponto de servico do burn de calibracao do STM32 (o flash.cpp de la chama durante erase+program, com o laco
// parado). E83: nada chama hoje. A gravacao da NVM e curta e o apagamento nao bloqueia (openems_port/nvm_e83.cpp);
// fica para um driver futuro que precise esperar com o laco parado.
extern "C" void nvm_burn_service_hook() noexcept {
    ::ecu_sched_dwell_watchdog();
    ::ecu_sched_inj_watchdog();
    iwdg_kick();
}

// E83: tick de 1 ms do DEC (timebase.c, dentro da interrupcao, MSR[EE] = 0). Mesmo papel do
// ecu_sched_systick_hook do STM32: retaguarda independente do laco.
// E83: tambem entrega aos sensores os dentes do ultimo 1 ms (etpu_port.cpp).
extern "C" void e83_tick_hook(void) {
    ::ecu_sched_watchdog_poll();
    e83_sensor_teeth_tick();
}

// =============================================================================
// Inicializacao: mesma sequencia do main_stm32.cpp
// =============================================================================

static void openems_init() noexcept {
    // E83: causa do ultimo reset, antes de qualquer coisa mexer no TSR.
    e83_reset_cause_capture();

    // 1) E83: FMPLL a 80 MHz e wait states da Flash para 80 MHz (no lugar do system_stm32_init).
    // Se o estagio 1 do bootloader de 2 estagios (boot_entry.h) ja saltou para ca, o FMPLL ja foi travado por
    // ele: religar o e83_clock_init() reconfiguraria os divisores do zero e esperaria uma nova busca de
    // travamento, podendo interromper o clock do sistema no meio de algo que o estagio 1 tenha em andamento.
    if (e83_boot_entry_reason == E83_BOOT_REASON_JUMPED) {
        g_clock_ok = true;
    } else {
        g_clock_ok = e83_clock_init() == E83_CLOCK_OK;
    }
    if (g_clock_ok) { e83_flash_biu_init(); }
    e83_nvm_flash_init(g_clock_ok ? 1 : 0);   // E83: gravar/apagar a NVM so com o PLL travado (errata e605)
    e83_can_clock_ok(g_clock_ok ? 1 : 0);     // E83: sem o PLL o bit timing do CAN estaria errado
    e83_uart_clock_ok(g_clock_ok ? 1 : 0);    // e o baud da UART tambem

    // 1a) Saidas em estado seguro antes de qualquer espera.
    ::ecu_sched_outputs_safe_early();
    ::etb_driver_pins_safe_early();
    ems::engine::auxiliaries_pins_safe_early();
    ::ecu_sched_set_inj_inhibit_mask(0x0Fu);
    ::ecu_sched_set_inj_pw_ticks(0u);

    // 1b) E83: tick de 1 ms e IRQs globais (no lugar do SysTick + "cpsie i").
    e83_timebase_init();
    // E83: watchdog com a janela longa do boot (no lugar do IWDG de 10 s do system_stm32_init). Sem o FMPLL o TB
    // conta no clock do reset e a janela so fica mais longa.
    e83_wdt_start(E83_WDT_N_BOOT);
    e83_irq_enable();

    // E83: 1c) LED, 1d) USB CDC e 1e) espera de 300 ms pela enumeracao USB: nao existem na E83.

    // 2) misfire_init antes do CKP: a tabela dente->cilindro parte de zero, que e um cilindro valido.
    ems::engine::misfire_init();
    // E83: nvm_boot_first_op (errata de Flash do STM32) e tim5_ic_init nao se aplicam. O eTPU (CRANK, CAM, FUEL,
    // SPARK) sobe no ECU_Hardware_Init, e so com o clock bom: sem ele o TCR1 mediria tempo errado.
    iwdg_kick();
    if (system_clock_ok()) { ::ECU_Hardware_Init(); }
    // E83: out_oc_hw_init nao se aplica (as saidas ja sao do eTPU).
    ::ecu_sched_set_presync_inj_auto(1u);
    ::ecu_sched_set_inj_inhibit_mask(0x0Fu);
    ::ecu_sched_set_inj_pw_ticks(0u);
    iwdg_kick();

    // 3) ADC.
    ems::hal::adc_init();
    iwdg_kick();

    // 4) CAN + comunicacao de bancada.
    ems::hal::can0_init();
    ems::hal::uart0_init(115200u);
    ems::hal::uart0_enable_rx();
    ems::engine::ewg_control_init();
    ems::hal::flex_fuel_init();
    ems::hal::ac_request_init();
    // E83: SD e datalog nao existem (sem cartao).
    iwdg_kick();

    // 5) NVM -> calibracoes persistidas.
    if (!ems::hal::nvm_load_calibration(0u, g_calib_page0, kCalibPageBytes)) {
        ++g_flash_write_faults;
        // Pagina recusada (gravacao interrompida / CRC): trata como apagada.
        std::memset(g_calib_page0, 0xFF, kCalibPageBytes);
    }
    // Pagina apagada, recusada ou toda zero: nao aplica (ficam os defaults de compilacao).
    if (!ems::app::page_is_blank(g_calib_page0, kCalibPageBytes)) {
        ems::app::ui_boot_apply_page0(g_calib_page0, kCalibPageBytes);
    }
    // Paginas de tabela so carregam se a versao de layout gravada bater com o firmware.
    const bool cal_layout_ok =
        g_calib_page0[ems::engine::kCalLayoutVersionOffset] == ems::engine::kCalLayoutVersion;
    ems::app::nvm_boot_load_tables(cal_layout_ok);
    if (!ems::hal::nvm_load_adaptive_maps()) { ++g_flash_write_faults; }

    // 6) Drivers. E83: cs_prof_init (DWT do Cortex-M) saiu.
    ems::drv::sensors_init();
    e83_sensor_teeth_enable();   // E83: a partir daqui o tick pode chamar o sensors_on_tooth
    iwdg_kick();

    // 6a) Sistemas "invisiveis" ao motorista.
    ems::engine::DiagnosticManager::init();
    // Historico de DTC da NVM: volta so como historico, antes de qualquer report_fault do boot.
    ems::engine::dtc_persist_boot();
    ems::engine::dtc_monitor_reset();
    if (!system_clock_ok()) {
        // Nunca e limpo: so o reset (com o clock de volta) reabilita o motor.
        ems::engine::DiagnosticManager::report_fault(ems::engine::DiagnosticCode::CLOCK_FAULT,
                                                     ems::engine::FaultSeverity::CRITICAL);
    }
    ems::engine::map_estimator_init();
    ems::engine::xtau_autocalib_init();

    // 6b) ETB e Torque Manager. Uma conversao de ADC antes do etb_driver_init (buffers em 0 = "TPS1 aberto").
    ems::hal::adc_idle_poll(millis());
    for (const uint32_t t0 = millis(); (millis() - t0) < 3u;) {
    }
    // E83: primeira leitura de CLT, IAT e VBATT antes do laco. Sem ela o combustivel usava 0,0 C ate o 1o tick de
    // 100 ms. O driver eQADC precisa entregar esses canais convertidos ate o fim da espera acima.
    ems::drv::sensors_tick_100ms();
    g_etb_initialized = etb_control_init();
    if (g_etb_initialized) { ems::engine::etb_autocal_start(); }
    torque_manager_init();
    iwdg_kick();

    // 7) Motor.
    ems::engine::fuel_reset_adaptives();
    ems::engine::auxiliaries_init();
    // Sem entrada de ignicao: o prime da bomba (2 s) parte do boot e depois ela segue o rpm.
    ems::engine::auxiliaries_set_key_on(true);
    ems::engine::knock_init();
    ems::engine::quick_crank_reset();
    iwdg_kick();

    // 8) Aplicacao.
    ems::app::ui_init();
    ems::app::can_stack_init(ems::engine::wbo2_can_id);
    ems::app::tuning_can_init();

    // 9) E83: sem NVIC. O IRQ do CRANK (INTC 68) e o do eMIOS do prime sao instalados no ECU_Hardware_Init.

    // 10) Sem espera por sync: o laco principal trata a ausencia de sync.
    iwdg_kick();
}

// =============================================================================
// main(): laco de slots do main_stm32.cpp
// =============================================================================

int main() {
    openems_init();

    uint32_t g_t2ms_ = millis();
    uint32_t g_t10ms_ = g_t2ms_;
    uint32_t g_t20ms_ = g_t2ms_;
    uint32_t g_t50ms_ = g_t2ms_;
    uint32_t g_t100ms_ = g_t2ms_;
    uint32_t g_t500ms_ = g_t2ms_;
    uint32_t g_t_etb_ms = g_t2ms_;
    uint32_t g_t_comms_ms = g_t2ms_;

    // E83: estreita o watchdog para a marcha (reset entre 0,84 e 1,26 s; o STM32 estreita o IWDG para 0,8 s).
    e83_wdt_set_period(E83_WDT_N_RUN);

    uint32_t g_etb_alive_ms = g_t2ms_;  // ultimo instante em que o slot do ETB rodou (ou estava em teste)

    for (;;) {
        // Watchdog: so alimenta se o slot de 2 ms do ETB continua rodando (senao a ponte H seguraria o
        // ultimo PWM; sem kick o chip reinicia e a ponte volta ao estado seguro).
        if (!g_etb_initialized || (millis() - g_etb_alive_ms) <= 200u) { iwdg_kick(); }

        const uint32_t now = millis();
        ems::hal::adc_idle_poll(now, ems::drv::ckp_engine_still(ems::hal::engine_ticks()));
        ems::hal::uart0_poll_rx(16u);

        // -- 2 ms: combustivel + ignicao + commit -------------------------------------------------------------
        if (elapsed(now, g_t2ms_, 2u)) {
            const uint32_t pedal_dt_ms = now - g_t2ms_;
            g_t2ms_ = now;
            ems::drv::sensors_tick_pedal(pedal_dt_ms);
            const uint32_t loop2ms_start_us = micros();

            // Estol antes do snapshot: o snapshot deste ciclo ja reflete a perda de sincronismo.
            if (ems::drv::ckp_stall_poll(ems::hal::engine_ticks())) { ecu_sched_on_stall(); }

            // Retaguardas de bobina/injetor (E83: dwell no proprio eTPU; injetor = prime).
            ecu_sched_dwell_watchdog();
            ecu_sched_inj_watchdog();

            const auto snap = ems::drv::ckp_snapshot();
            const auto sensors = ems::drv::sensors_get();

            ems::engine::output_test_poll(now, snap.rpm_x10);
            ems::engine::EngineCalcIn calc_in{};
            calc_in.now_ms = now;
            calc_in.snap = snap;
            calc_in.sensors = sensors;
            calc_in.lambda_x1000 = ems::app::can_stack_lambda_milli();
            calc_in.lambda_valid = ems::app::can_stack_wbo2_fresh(now);
            calc_in.torque_spark_retard_deg = g_torque_spark_retard_deg;
            const ems::engine::EngineCalcOut& calc = ems::engine::engine_calc_step(calc_in);
            ems::app::ui_set_rev_limit_active(g_rev_limit_active);
            ems::app::ui_update_rt_map_fuel(calc.map_fused_x100, calc.net_pw_us);
            g_last_map_fused_x100 = calc.map_fused_x100;
            g_last_net_pw_us = calc.net_pw_us;
            if (ems::drv::sensors_is_bench_mode()) {
                // Sem WBO2: o lambda simulado responde ao trim aplicado, senao o STFT so satura.
                const uint16_t bench_map = clamp_u16(calc.map_fused_x100, kMapMinBarX100, kMapMaxBarX100);
                const int16_t bench_trim = static_cast<int16_t>(ems::engine::fuel_get_stft_pct_x10() +
                                                                ems::engine::fuel_get_ltft_at(snap.rpm_x10, bench_map));
                ems::app::can_stack_set_bench_lambda(
                    true, ems::engine::fuel_bench_lambda_x1000(
                              ems::engine::get_lambda_target_x1000(snap.rpm_x10, bench_map), bench_trim));
            }
            g_last_pw_ms_x10 = calc.pw_ms_x10;
            g_limp_active = calc.limp_active;
            g_limp_rpm_cut = calc.limp_rpm_cut;
            g_dbg_rev_limit_rpm_max = calc.rpm_max_x10;
            if (calc.committed) {
                // Telemetria em graus inteiros (arredondado); o agendador recebeu 0,1 grau.
                const int16_t x10 = calc.spark_x10;
                g_last_advance_x10 = x10;
                g_last_advance_deg = clamp_i8(static_cast<int16_t>((x10 + (x10 >= 0 ? 5 : -5)) / 10), -20, 60);
            }

            // EWG: malha interna de posicao (2 ms).
            if (!ems::engine::output_test_active()) {
                const uint16_t demand = ems::engine::auxiliaries_ewg_position_demand_x10();
                const uint16_t pos = ems::engine::ewg_read_position_pct_x10();
                ems::engine::ewg_control_update(demand, pos);
            }

            g_loop2ms_last_us = micros() - loop2ms_start_us;
            if (g_loop2ms_last_us > g_loop2ms_max_us) { g_loop2ms_max_us = g_loop2ms_last_us; }
            ems::app::ui_update_loop_diag(g_loop2ms_last_us, g_loop2ms_max_us);
        }

        // -- 10 ms: VVT, wastegate ----------------------------------------------------------------------------
        if (elapsed(now, g_t10ms_, 10u)) {
            g_t10ms_ = now;
            ems::engine::auxiliaries_tick_10ms();
        }

        // -- 20 ms: UI + tarefas auxiliares + CAN -------------------------------------------------------------
        if (elapsed(now, g_t20ms_, 20u)) {
            g_t20ms_ = now;
            const auto snap = ems::drv::ckp_snapshot();
            const auto sensors = ems::drv::sensors_get();
            ems::app::ui_update_rt_metrics(g_last_pw_ms_x10, g_last_advance_deg, g_last_stft_pct,
                                           g_last_lambda_target_d4, g_last_ltft_pct);
            ems::app::ui_update_rt_sched_diag(g_late_event_count, g_cycle_schedule_drop_count,
                                              g_calibration_clamp_count, g_last_advance_x10,
                                              static_cast<uint8_t>(snap.state));
            ems::engine::auxiliaries_tick_20ms();
            ems::app::can_stack_process(now, snap, sensors, g_last_advance_deg, g_last_pw_ms_x10, g_last_stft_pct,
                                        0u, 0u, build_status_bits(snap, sensors));
        }

        // -- 50 ms: sensores lentos ---------------------------------------------------------------------------
        if (elapsed(now, g_t50ms_, 50u)) {
            g_t50ms_ = now;
            ems::drv::sensors_tick_50ms();
            ems::engine::sensors_diag_poll();
        }

        // -- 100 ms: sensores + STFT + misfire + baro ---------------------------------------------------------
        if (elapsed(now, g_t100ms_, 100u)) {
            g_t100ms_ = now;
            ems::engine::diagnostic_tick(100u);
            ems::drv::sensors_tick_100ms();

            // DTCs (CMP perdido, bateria, overspeed, avanco no limite) e historico -> shadow da NVM.
            {
                const auto dsnap = ems::drv::ckp_snapshot();
                const auto dsens = ems::drv::sensors_get();
                ems::engine::DtcMonitorIn din{};
                din.rpm_x10 = dsnap.rpm_x10;
                din.cranking = ems::engine::is_cranking();
                din.vbatt_mv = dsens.vbatt_mv;
                din.vbatt_fault = dsens.vbatt_fault;
                din.cam_lost_count = ems::drv::ckp_get_cam_lost_count();
                din.cam_confirmed = dsnap.cmp_confirms >= 2u;
                din.spark_x10 = g_last_advance_x10;
                din.spark_valid = dsnap.rpm_x10 > 0u;
                din.rev_limit_rpm_x10 = ems::engine::rev_limit_rpm_x10;
                ems::engine::dtc_monitor_tick_100ms(din);
                ems::engine::dtc_persist_tick();
            }

            // Sensor de knock morto: report unico na transicao.
            {
                static bool s_knock_dead_reported = false;
                const bool dead = ems::engine::knock_sensor_dead();
                if (dead && !s_knock_dead_reported) {
                    ems::engine::DiagnosticManager::report_fault(ems::engine::DiagnosticCode::KNOCK_SENSOR_FAULT,
                                                                 ems::engine::FaultSeverity::WARNING);
                    s_knock_dead_reported = true;
                } else if (!dead) {
                    s_knock_dead_reported = false;
                }
            }

            // Flex fuel: AFR estequiometrico pelo % de etanol, como override em tempo de execucao (o configurado
            // nunca e sobrescrito). Confirma N leituras estaveis, com slew; perda de sinal decai ao configurado.
            {
                static uint16_t s_flex_stoich_x100 = 0u;  // 0 = sem override (configurado)
                static uint16_t s_flex_last_pct = 0u;
                static uint8_t s_flex_stable_cnt = 0u;
                constexpr uint16_t kFlexSlewX100PerTick = 5u;  // 0,05 AFR/100 ms = 0,5 AFR/s
                constexpr uint8_t kFlexStableTicks = 3u;       // 300 ms estavel antes de mover
                const uint16_t rest_x100 = ems::engine::cfg::g_eng_cfg.stoich_afr_x100;

                if (ems::hal::flex_fuel_valid()) {
                    const uint16_t pct = ems::hal::flex_fuel_ethanol_pct();
                    if (pct == s_flex_last_pct) {
                        if (s_flex_stable_cnt < 255u) { ++s_flex_stable_cnt; }
                    } else {
                        s_flex_stable_cnt = 0u;
                        s_flex_last_pct = pct;
                    }
                    if (s_flex_stable_cnt >= kFlexStableTicks) {
                        const uint16_t target = static_cast<uint16_t>(1470u - (pct * 570u) / 100u);
                        if (s_flex_stoich_x100 == 0u) {
                            s_flex_stoich_x100 = target;
                        } else if (target > s_flex_stoich_x100) {
                            const uint16_t d = static_cast<uint16_t>(target - s_flex_stoich_x100);
                            s_flex_stoich_x100 = static_cast<uint16_t>(
                                s_flex_stoich_x100 + ((d > kFlexSlewX100PerTick) ? kFlexSlewX100PerTick : d));
                        } else {
                            const uint16_t d = static_cast<uint16_t>(s_flex_stoich_x100 - target);
                            s_flex_stoich_x100 = static_cast<uint16_t>(
                                s_flex_stoich_x100 - ((d > kFlexSlewX100PerTick) ? kFlexSlewX100PerTick : d));
                        }
                    }
                } else if (s_flex_stoich_x100 != 0u) {
                    if (s_flex_stoich_x100 > rest_x100) {
                        const uint16_t d = static_cast<uint16_t>(s_flex_stoich_x100 - rest_x100);
                        s_flex_stoich_x100 = static_cast<uint16_t>(
                            s_flex_stoich_x100 - ((d > kFlexSlewX100PerTick) ? kFlexSlewX100PerTick : d));
                    } else if (s_flex_stoich_x100 < rest_x100) {
                        const uint16_t d = static_cast<uint16_t>(rest_x100 - s_flex_stoich_x100);
                        s_flex_stoich_x100 = static_cast<uint16_t>(
                            s_flex_stoich_x100 + ((d > kFlexSlewX100PerTick) ? kFlexSlewX100PerTick : d));
                    } else {
                        s_flex_stoich_x100 = 0u;
                    }
                    s_flex_stable_cnt = 0u;
                }
                ems::engine::fuel_set_stoich_override_x100(s_flex_stoich_x100);
            }
            const auto snap = ems::drv::ckp_snapshot();
            const auto sensors = ems::drv::sensors_get();

            // Baro depois de 2 s parado (gate por ckp_engine_still: rpm 0 e sem atividade de virabrequim).
            if (ems::drv::ckp_engine_still(ems::hal::engine_ticks())) {
                if (g_baro_stopped_since_ms == 0u) {
                    g_baro_stopped_since_ms = now;
                    g_baro_sampled = false;
                } else if (!g_baro_sampled && (now - g_baro_stopped_since_ms) >= 2000u) {
                    uint16_t map_baro = 0u;
                    if (ems::drv::sensors_map_baro_bar_x100(&map_baro)) {
                        ems::engine::fuel_set_baro_bar_x100(map_baro);
                        g_baro_sampled = true;
                    }
                }
            } else {
                g_baro_stopped_since_ms = 0u;
            }

            // Misfire: DTC pelo balde com vazamento do misfire_detect.
            if (snap.state == ems::drv::SyncState::FULL_SYNC) {
                constexpr ems::engine::DiagnosticCode kMisfireCodes[4] = {
                    ems::engine::DiagnosticCode::MISFIRE_CYLINDER_1,
                    ems::engine::DiagnosticCode::MISFIRE_CYLINDER_2,
                    ems::engine::DiagnosticCode::MISFIRE_CYLINDER_3,
                    ems::engine::DiagnosticCode::MISFIRE_CYLINDER_4,
                };
                for (uint8_t c = 0u; c < 4u; ++c) {
                    if (ems::engine::misfire_fault_active(c)) {
                        ems::engine::DiagnosticManager::report_fault(kMisfireCodes[c],
                                                                     ems::engine::FaultSeverity::WARNING);
                    }
                }
            }

            if (snap.state == ems::drv::SyncState::FULL_SYNC) {
                const uint16_t map_bar_x100 = clamp_u16(g_last_map_fused_x100, kMapMinBarX100, kMapMaxBarX100);
                const uint16_t lambda_measured =
                    clamp_u16(ems::app::can_stack_lambda_milli_safe(now), kLambdaMinMilli, kLambdaMaxMilli);
                const bool lambda_valid = ems::app::can_stack_wbo2_fresh(now);
                const uint16_t lambda_target_x1000 = ems::engine::get_lambda_target_x1000(snap.rpm_x10, map_bar_x100);
                const bool rev_cut = g_limp_active && (snap.rpm_x10 > ems::engine::kLimpRpmLimit_x10);
                const bool ae_active = ems::engine::fuel_ae_stft_freeze_active();
                // STFT congelado em qualquer corte intencional de combustivel.
                const bool stft_inhibit =
                    rev_cut || ems::engine::fuel_decel_cut_active() || (::ecu_sched_get_inj_inhibit_mask() != 0u);
                if (ems::engine::map_is_transient()) { ems::engine::fuel_trim_note_transient(); }
                const int16_t stft = ems::engine::fuel_update_stft_delayed(
                    now, snap.rpm_x10, map_bar_x100, static_cast<int16_t>(lambda_target_x1000),
                    static_cast<int16_t>(lambda_measured), sensors.clt_degc_x10, lambda_valid, ae_active,
                    stft_inhibit, g_last_net_pw_us, sensors.app_pct_x10);
                ems::engine::fuel_ae_stft_freeze_clear();
                g_last_stft_pct = clamp_i8(static_cast<int16_t>(stft / 10), -25, 25);
                g_last_lambda_target_d4 = ems::engine::clamp_u8(lambda_target_x1000 / 5u);
                g_last_ltft_pct = clamp_i8(ems::engine::fuel_get_ltft_at(snap.rpm_x10, map_bar_x100) / 10, -25, 25);

                // X-tau: so com transiente real e gates de qualidade lambda/STFT/RPM.
                const bool xtau_learning_ok = (stft >= -500 && stft <= 500 && lambda_valid && snap.rpm_x10 >= 20000u);
                const bool xtau_transient = ems::engine::map_is_transient() && xtau_learning_ok && !ae_active;
                ems::engine::xtau_autocalib_update(snap.rpm_x10, map_bar_x100,
                                                   static_cast<int16_t>(lambda_target_x1000),
                                                   static_cast<int16_t>(ems::app::can_stack_lambda_milli_safe(now)),
                                                   sensors.clt_degc_x10, xtau_transient);
            } else {
                g_last_stft_pct = 0;
            }

            const uint32_t rpm = snap.rpm_x10;
            // Borda rodando -> parado: forca o flush da NVM adaptativa fora do rate-limit de 60 s.
            static bool s_prev_rpm_nonzero = false;
            if (rpm > 0u) {
                s_prev_rpm_nonzero = true;
            } else if (s_prev_rpm_nonzero) {
                s_prev_rpm_nonzero = false;
                ems::engine::dtc_persist_tick(true);
#if EMS_KNOCK_HW_PRESENT
                ems::engine::knock_save_to_nvm();
#endif
                ems::hal::nvm_request_adaptive_flush_now();
            }
        }

        // -- 500 ms: agenda o flush da Flash. E83: sem LED de heartbeat. ---------------------------------------
        static bool adaptive_flush_pending = false;
        ems::hal::nvm_set_now_ms(now);
        if (elapsed(now, g_t500ms_, 500u)) {
            g_t500ms_ = now;
            // Gate de Flash: motor comprovadamente parado (sem rpm e sem bordas de CKP).
            const bool engine_still = ems::drv::ckp_engine_still(ems::hal::engine_ticks());
            if (engine_still && ems::hal::nvm_adaptive_maps_dirty()) { adaptive_flush_pending = true; }
        }
        if (adaptive_flush_pending) {
            const bool engine_still = ems::drv::ckp_engine_still(ems::hal::engine_ticks());
            // Flush ja iniciado termina mesmo com o motor girando (senao o setor ficava apagado).
            if (engine_still || ems::hal::nvm_adaptive_flush_active()) {
                adaptive_flush_pending = !ems::hal::nvm_flush_adaptive_maps();
            }
        }

        // -- Transporte (2 ms, fora da medicao do loop2) ------------------------------------------------------
        if (elapsed(now, g_t_comms_ms, 2u)) {
            g_t_comms_ms = now;
            comms_pump();
        }

        // E83: datalog no SD saiu (sem cartao).

        // -- ETB (2 ms) ---------------------------------------------------------------------------------------
        if (ems::engine::output_test_active()) { g_etb_alive_ms = now; }  // teste de saidas e dono do ETB
        if (elapsed(now, g_t_etb_ms, 2u) && !ems::engine::output_test_active()) {
            // Periodo real desde o tick anterior: PID, slews, dashpot e TC escalam com ele.
            const uint32_t etb_dt_raw = now - g_t_etb_ms;
            const uint16_t etb_dt_ms = static_cast<uint16_t>(etb_dt_raw < 1u ? 1u : (etb_dt_raw > 50u ? 50u : etb_dt_raw));
            g_t_etb_ms = now;
            g_etb_alive_ms = now;
            const auto sensors_etb = ems::drv::sensors_get();
            const auto snap_etb = ems::drv::ckp_snapshot();
            if (ems::engine::etb_autocal_active()) {
                ems::engine::etb_autocal_tick(etb_dt_ms, snap_etb.rpm_x10);
            } else {
                const bool etb_rev_cut = ems::engine::etb_rev_cut_request(g_rev_limit_active, g_limp_rpm_cut);
                ems::engine::torque_idle_set_ac_load(ems::hal::ac_request_poll(now) ? 1u : 0u);
                const auto torque_out = ems::engine::torque_manager_update(
                    snap_etb, sensors_etb, true, g_limp_active, etb_rev_cut,
                    ems::engine::auxiliaries_idle_target_rpm_x10(sensors_etb.clt_degc_x10), etb_dt_ms);
                g_torque_spark_retard_deg = torque_out.spark_retard_deg;
                const auto etb = ems::engine::etb_control_update(torque_out.etb_target_pct_x10,
                                                                 sensors_etb.etb_tps_pct_x10,
                                                                 torque_out.etb_enable_request, etb_dt_ms);
                if (ems::engine::etb_control_follow_fault()) {
                    ems::engine::limp_gating_report_etb_problem();
                    ems::engine::DiagnosticManager::report_fault(
                        ems::engine::DiagnosticCode::ETB_FOLLOW_FAULT, ems::engine::FaultSeverity::ERROR,
                        static_cast<uint16_t>(torque_out.etb_target_pct_x10),
                        static_cast<uint16_t>(sensors_etb.etb_tps_pct_x10));
                }
                const auto follow = ems::engine::etb_follow_recovery_tick(now, snap_etb.rpm_x10, sensors_etb.app_pct_x10,
                                                                          sensors_etb.etb_tps_pct_x10);
                if (follow == ems::engine::EtbFollowAction::ClearDtc) {
                    ems::engine::DiagnosticManager::clear_fault(ems::engine::DiagnosticCode::ETB_FOLLOW_FAULT);
                }
                // PID -> ponte H. Desligado/falha/sem calibracao: mola de retorno.
                ems::engine::etb_apply_output(torque_out.etb_enable_request, etb.active, g_etb_initialized,
                                              etb.output_pct_x10);
            }
        }
    }
}
