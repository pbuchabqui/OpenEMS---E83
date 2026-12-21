/*
 * Stubs do contrato de HAL do OpenEMS para o teste de link na E83 (MPC5565). NAO e firmware executavel.
 *
 * Cada funcao chama e83_trap() (reset de sistema por software, crt0.S): se um stub rodar no chip, ele reinicia
 * em vez de devolver um valor que pareca saudavel. As variaveis so existem para o link fechar.
 *
 * Os stubs incluem os headers do OpenEMS que declaram cada simbolo: a mangling do C++ nao codifica o tipo de
 * retorno nem o tipo de variavel, entao um stub com tipo errado linkaria calado. Com o header incluido, o
 * compilador confere cada assinatura.
 *
 * Grupos (ver o plano, Artefatos):
 *   1. HAL do chip (ADC, CAN, NVM, SD, PWM, GPIO auxiliar, ETB/EWG, flex fuel, sistema): drivers da E83 a escrever.
 *   2. Agendador/CKP (backend TIM5 do STM32: ecu_sched.cpp e ckp.cpp ficam fora do link) + engine_ticks e
 *      tim5_ic_set_capture_polarity: o contrato do adaptador eTPU (CRANK/CAM/FUEL/SPARK), o proximo trabalho.
 *   3. Variaveis que o main_stm32.cpp define (cola do main).
 * millis() vem do timebase.c; memcpy/memset do rt.c; __divdi3/__udivdi3 da libgcc.
 */
#include <cstdint>

#include "drv/ckp.h"
#include "engine/ecu_sched.h"
#include "engine/ecu_sched_internal.h"
#include "hal/adc.h"
#include "hal/aux_gpio.h"
#include "hal/can.h"
#include "hal/etb_driver.h"
#include "hal/ewg_driver.h"
#include "hal/flash.h"
#include "hal/flex_fuel.h"
#include "hal/sd.h"
#include "hal/system.h"
#include "hal/timer.h"

extern "C" [[noreturn]] void e83_trap(void);

#define E83_STUB { e83_trap(); }

/* ---- 1. HAL do chip ---------------------------------------------------------------------------------------- */
extern "C" {
bool system_clock_ok(void) noexcept E83_STUB
uint32_t chip_idcode(void) noexcept E83_STUB
uint32_t icache_hits(void) noexcept E83_STUB
uint32_t icache_misses(void) noexcept E83_STUB
bool icache_is_enabled(void) noexcept E83_STUB
void icache_monitors_reset(void) noexcept E83_STUB

bool etb_driver_init(void) E83_STUB
etb_driver_fault_t etb_driver_read_sensors(etb_driver_data_t*) E83_STUB
bool etb_driver_set_motor_pwm(int16_t) E83_STUB
void etb_driver_shutdown(void) E83_STUB
etb_driver_state_t etb_driver_get_state(void) E83_STUB
}

namespace ems::hal {
void adc_init() noexcept E83_STUB
void adc_trigger_on_tooth(uint32_t) noexcept E83_STUB
AdcRegDiag adc_reg_diag() noexcept E83_STUB
uint16_t adc_primary_read(AdcPrimaryChannel) noexcept E83_STUB
uint16_t adc_secondary_read(AdcSecondaryChannel) noexcept E83_STUB
bool adc_is_recovering() noexcept E83_STUB
bool adc_recovery_failed() noexcept E83_STUB
uint32_t adc_get_timeout_count() noexcept E83_STUB
uint32_t adc_get_recovery_retries() noexcept E83_STUB
uint32_t adc_get_dma_fault_count() noexcept E83_STUB

void aux_gpio_pins_safe_early() noexcept E83_STUB
void aux_gpio_init() noexcept E83_STUB
void aux_gpio_write(AuxLine, bool) noexcept E83_STUB
bool aux_gpio_key_raw() noexcept E83_STUB

void can0_init() noexcept E83_STUB
bool can0_tx(const CanFrame&) noexcept E83_STUB
bool can0_rx_pop(CanFrame&) noexcept E83_STUB
uint32_t can0_get_rx_lost() noexcept E83_STUB
bool can0_bus_off() noexcept E83_STUB
bool can0_recover() noexcept E83_STUB
uint32_t can0_get_recoveries() noexcept E83_STUB

bool ewg_driver_init() noexcept E83_STUB
void ewg_driver_set_motor_pwm(int16_t) noexcept E83_STUB
uint16_t ewg_driver_read_position_raw() noexcept E83_STUB
void ewg_driver_shutdown() noexcept E83_STUB

uint8_t flex_fuel_ethanol_pct() noexcept E83_STUB
bool flex_fuel_valid() noexcept E83_STUB

bool nvm_save_dtc(const NvmDtcRecord*) noexcept E83_STUB
bool nvm_load_dtc(NvmDtcRecord*) noexcept E83_STUB
bool nvm_save_etb_cal(const EtbCalRecord*) noexcept E83_STUB
bool nvm_load_etb_cal(EtbCalRecord*) noexcept E83_STUB
bool nvm_write_ltft(uint8_t, uint8_t, int8_t) noexcept E83_STUB
int8_t nvm_read_ltft(uint8_t, uint8_t) noexcept E83_STUB
bool nvm_write_ltft_add(uint8_t, uint8_t, int8_t) noexcept E83_STUB
int8_t nvm_read_ltft_add(uint8_t, uint8_t) noexcept E83_STUB
void nvm_request_adaptive_flush_now() noexcept E83_STUB
bool nvm_adaptive_maps_dirty() noexcept E83_STUB
bool nvm_adaptive_flush_active() noexcept E83_STUB
bool nvm_write_knock(uint8_t, uint8_t, int8_t) noexcept E83_STUB
NvmBootOpDiag nvm_boot_first_op_diag() noexcept E83_STUB
bool nvm_save_calibration(uint8_t, const uint8_t*, uint16_t) noexcept E83_STUB
bool nvm_load_calibration(uint8_t, uint8_t*, uint16_t) noexcept E83_STUB

SdState sd_state() noexcept E83_STUB
bool sd_read_start(uint32_t, uint8_t*) noexcept E83_STUB
bool sd_write_start(uint32_t, const uint8_t*) noexcept E83_STUB
SdOpStatus sd_op_status() noexcept E83_STUB
void sd_op_ack() noexcept E83_STUB

void tim4_pwm_init(uint32_t) E83_STUB
void tim4_set_duty(uint8_t, uint16_t) noexcept E83_STUB
void tim12_pwm_init(uint32_t) E83_STUB
void tim12_set_duty(uint16_t) noexcept E83_STUB

/* ---- 2. Contrato do adaptador eTPU (base de tempo do motor) ------------------------------------------------ */
uint32_t engine_ticks() noexcept E83_STUB
void tim5_ic_set_capture_polarity(bool, bool) noexcept E83_STUB
}  // namespace ems::hal

/* ---- 2. Contrato do adaptador eTPU: CKP (drv/ckp.h) ---------------------------------------------------------- */
namespace ems::drv {
CkpSnapshot ckp_snapshot() noexcept E83_STUB
CkpIsrDiag ckp_isr_diag() noexcept E83_STUB
void ckp_isr_diag_reset() noexcept E83_STUB
uint32_t ckp_get_cmp_glitch_count() noexcept E83_STUB
void ckp_set_cmp_tooth_tol(uint8_t) noexcept E83_STUB
uint32_t ckp_get_cam_edge(uint16_t*) noexcept E83_STUB
uint8_t ckp_get_cmp_ref_tooth() noexcept E83_STUB
uint32_t ckp_instant_rpm_x10() noexcept E83_STUB
bool ckp_crank_active(uint32_t) noexcept E83_STUB
void ckp_set_decoder_config(uint8_t, uint8_t, uint8_t) noexcept E83_STUB
bool ckp_engine_still(uint32_t) noexcept E83_STUB

volatile uint32_t g_diag_isr_count;
volatile uint32_t g_dbg_tc_gap;
volatile uint32_t g_dbg_tc_spike;
volatile uint32_t g_dbg_tc_normal;
volatile uint32_t g_diag_cmp_isr_count;
volatile uint32_t g_diag_last_ckp_edge_tick;
volatile uint32_t g_diag_last_cmp_edge_tick;
volatile uint32_t g_dbg_gap_accepted;
volatile uint32_t g_dbg_gap_premature;
volatile uint32_t g_dbg_gap_last_tc;
volatile uint32_t g_dbg_loss_missing_gap;
volatile uint32_t g_dbg_loss_stall;
volatile uint32_t g_dbg_loss_avg;
volatile uint32_t g_dbg_loss_delta;
volatile uint32_t g_dbg_loss_histogram;
volatile uint32_t g_dbg_loss_wrap;
volatile uint32_t g_dbg_loss_hist_mn;
volatile uint32_t g_dbg_loss_hist_mx;
volatile uint32_t g_dbg_skip_after_silence;
volatile uint32_t g_scope_ckp_ts[64];
volatile uint8_t  g_scope_ckp_idx;
volatile uint32_t g_scope_cmp_ts[8];
volatile uint8_t  g_scope_cmp_idx;
}  // namespace ems::drv

/* ---- 2. Contrato do adaptador eTPU: agendador (engine/ecu_sched.h, ecu_sched_internal.h) -------------------- */
namespace ems::engine::sched_internal {
volatile int32_t  g_advance_x10;
volatile int16_t  g_cyl_retard_x10[4];
volatile uint32_t g_dwell_ticks;
volatile uint32_t g_inj_pw_ticks;
volatile uint32_t g_inj_pw_alt_ticks;
volatile uint8_t  g_inj_pw_main_seq;
volatile uint32_t g_eoi_lead_deg;
volatile uint8_t  g_presync_inj_mode;
volatile uint8_t  g_knock_sequential;
}  // namespace ems::engine::sched_internal

extern "C" {
void ecu_sched_commit_calibration_x10(int32_t, uint32_t, uint32_t, uint32_t) E83_STUB
void ecu_sched_set_cyl_retard_x10(const uint16_t[4]) E83_STUB
void ecu_sched_commit_calibration_pair_x10(int32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint8_t) E83_STUB
void ecu_sched_gap_diag(uint32_t[4]) E83_STUB
void ecu_sched_gap_diag_reset(void) E83_STUB
void ecu_sched_set_presync_inj_mode(uint8_t) E83_STUB
void ecu_sched_oc_diag(EcuSchedOcDiag*) E83_STUB
void ecu_sched_oc_diag_reset(void) E83_STUB
void ecu_sched_set_mspark(uint8_t, uint32_t, uint32_t) E83_STUB
void ecu_sched_set_inj_inhibit_mask(uint8_t) E83_STUB
uint8_t ecu_sched_get_inj_inhibit_mask(void) E83_STUB
void ecu_sched_set_ign_inhibit_mask(uint8_t) E83_STUB
uint8_t ecu_sched_get_ign_inhibit_mask(void) E83_STUB
void ecu_sched_fire_prime_pulse(uint32_t) E83_STUB
void ecu_sched_bench_pw_lock_next_commit(void) E83_STUB
void ecu_sched_bench_pw_lock_clear(void) E83_STUB
void ecu_sched_get_angle_trace(uint32_t*, uint8_t*, EcuSchedTsSample[8]) E83_STUB
void ecu_sched_get_pin_counts_u32x24(uint32_t[24]) E83_STUB
void ecu_sched_get_diag_snapshot(EcuSchedDiagSnapshot*) E83_STUB
void ecu_sched_test_pulse_inj(uint8_t, uint32_t) E83_STUB
void ecu_sched_test_pulse_ign(uint8_t, uint32_t) E83_STUB
void ecu_sched_test_all_outputs_safe(void) E83_STUB
uint8_t ecu_sched_is_sequential(void) E83_STUB
uint8_t ecu_sched_presync_inj_mode(void) E83_STUB

/* ---- 3. Cola do main (definidas no main_stm32.cpp) ------------------------------------------------------------ */
volatile uint32_t g_cycle_schedule_drop_count;      /* engine/ecu_sched.h */
}

/* Declaradas so por extern nos .cpp (app/ui_protocol.cpp, engine/limp_gating.cpp), sem header: tipo copiado de la. */
uint32_t g_dbg_rev_limit_trips;
uint32_t g_dbg_rev_limit_rpm_x10;
uint32_t g_dbg_rev_limit_rpm_max;
