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
 *   1. HAL do chip (ADC, CAN, NVM, SD, PWM, GPIO auxiliar, ETB/EWG, flex fuel, A/C, UART, sistema): drivers da E83 a
 *      escrever. As 15 funcoes que so o main chama (UART, adc_idle_poll, NVM adaptativa, init de flex/A/C,
 *      etb_driver_pins_safe_early) entraram com o porte do main.
 *   2. Agendador/CKP: nao e mais stub. O backend TIM5 do STM32 (ecu_sched.cpp e ckp.cpp) fica fora do link e o
 *      adaptador eTPU (firmware/openems_port/etpu_port.cpp) implementa o contrato.
 *   3. (vazio) As variaveis de cola do main agora vem do main portado (firmware/openems_main/main_e83.cpp) e os
 *      contadores do agendador do adaptador; system_clock_ok e iwdg_kick sao do main.
 * millis() vem do timebase.c; memcpy/memset do rt.c; __divdi3/__udivdi3 da libgcc.
 */
#include <cstdint>

#include "engine/ecu_sched.h"
#include "hal/ac_request.h"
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
#include "hal/uart.h"

extern "C" [[noreturn]] void e83_trap(void);

#define E83_STUB { e83_trap(); }

/* ---- 1. HAL do chip ---------------------------------------------------------------------------------------- */
extern "C" {
uint32_t chip_idcode(void) noexcept E83_STUB
uint32_t icache_hits(void) noexcept E83_STUB
uint32_t icache_misses(void) noexcept E83_STUB
bool icache_is_enabled(void) noexcept E83_STUB
void icache_monitors_reset(void) noexcept E83_STUB

void etb_driver_pins_safe_early(void) E83_STUB
bool etb_driver_init(void) E83_STUB
etb_driver_fault_t etb_driver_read_sensors(etb_driver_data_t*) E83_STUB
bool etb_driver_set_motor_pwm(int16_t) E83_STUB
void etb_driver_shutdown(void) E83_STUB
etb_driver_state_t etb_driver_get_state(void) E83_STUB
}

namespace ems::hal {
void ac_request_init() noexcept E83_STUB
bool ac_request_poll(uint32_t) noexcept E83_STUB

void adc_init() noexcept E83_STUB
void adc_idle_poll(uint32_t, bool) noexcept E83_STUB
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

void flex_fuel_init() noexcept E83_STUB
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
bool nvm_load_adaptive_maps() noexcept E83_STUB
bool nvm_flush_adaptive_maps() noexcept E83_STUB
void nvm_set_now_ms(uint32_t) noexcept E83_STUB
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

void uart0_init(uint32_t) noexcept E83_STUB
void uart0_poll_rx(uint16_t) noexcept E83_STUB
void uart0_enable_rx() noexcept E83_STUB
bool uart0_rx_pop(uint8_t&) noexcept E83_STUB
bool uart0_tx_push(uint8_t) noexcept E83_STUB
void uart0_tx_poll_nb(uint16_t) noexcept E83_STUB
uint16_t uart0_tx_free() noexcept E83_STUB

void tim4_pwm_init(uint32_t) E83_STUB
void tim4_set_duty(uint8_t, uint16_t) noexcept E83_STUB
void tim12_pwm_init(uint32_t) E83_STUB
void tim12_set_duty(uint16_t) noexcept E83_STUB

}  // namespace ems::hal

