/*
 * HAL INERTE da E83 para o que ainda nao tem driver: ETB, wastegate, GPIO e PWM auxiliares, flex fuel, pedido de A/C,
 * cartao SD e contadores de cache. Substitui os stubs que reiniciavam o chip.
 *
 * Nenhuma funcao toca em pino nem em registrador. As leituras devolvem ausencia ou falha.
 *
 * INERTE NAO E ESTADO SEGURO: os *_pins_safe_early nao acionam nada e os pinos ficam como saem do reset. Ate existir
 * o mapa de pinos, energizar a placa com borboleta, bomba e reles desconectados. O OpenEMS e a telemetria podem
 * mostrar bomba ou ventoinha ligada sem que nada seja acionado.
 */
#include <cstdint>

#include "hal/ac_request.h"
#include "hal/aux_gpio.h"
#include "hal/etb_driver.h"
#include "hal/ewg_driver.h"
#include "hal/flex_fuel.h"
#include "hal/sd.h"
#include "hal/system.h"
#include "hal/timer.h"

extern "C" {

uint32_t icache_hits(void) noexcept { return 0u; }
uint32_t icache_misses(void) noexcept { return 0u; }
bool icache_is_enabled(void) noexcept { return false; }   // o crt0 nao liga a cache
void icache_monitors_reset(void) noexcept {}

// ETB: init falso -> o main nao faz a autocalibracao e a ponte nunca e acionada.
void etb_driver_pins_safe_early(void) {}
bool etb_driver_init(void) { return false; }
etb_driver_fault_t etb_driver_read_sensors(etb_driver_data_t* data) {
    if (data != nullptr) {
        *data = etb_driver_data_t{};
        data->state = ETB_DRV_STATE_OFF;
        data->fault = ETB_DRV_FAULT_NOT_INITIALIZED;
    }
    return ETB_DRV_FAULT_NOT_INITIALIZED;
}
bool etb_driver_set_motor_pwm(int16_t) { return false; }
void etb_driver_shutdown(void) {}
etb_driver_state_t etb_driver_get_state(void) { return ETB_DRV_STATE_OFF; }

}  // extern "C"

namespace ems::hal {

void ac_request_init() noexcept {}
bool ac_request_poll(uint32_t) noexcept { return false; }

void aux_gpio_pins_safe_early() noexcept {}
void aux_gpio_init() noexcept {}
void aux_gpio_write(AuxLine, bool) noexcept {}
// Chave sempre ligada, como o main ja a trata: "desligada" levaria ao AFTER_RUN. Limite: com a retencao do rele
// habilitada na calibracao, o desligamento nunca e visto.
bool aux_gpio_key_raw() noexcept { return true; }

// Wastegate: o OpenEMS ignora o retorno do init e le a posicao 0 como valvula fechada.
bool ewg_driver_init() noexcept { return false; }
void ewg_driver_set_motor_pwm(int16_t) noexcept {}
uint16_t ewg_driver_read_position_raw() noexcept { return 0u; }
void ewg_driver_shutdown() noexcept {}

void flex_fuel_init() noexcept {}
uint8_t flex_fuel_ethanol_pct() noexcept { return 0u; }
bool flex_fuel_valid() noexcept { return false; }

SdState sd_state() noexcept { return SdState::ABSENT; }
bool sd_read_start(uint32_t, uint8_t*) noexcept { return false; }
bool sd_write_start(uint32_t, const uint8_t*) noexcept { return false; }
SdOpStatus sd_op_status() noexcept { return SdOpStatus::IDLE; }
void sd_op_ack() noexcept {}

void tim4_pwm_init(uint32_t) {}
void tim4_set_duty(uint8_t, uint16_t) noexcept {}
void tim12_pwm_init(uint32_t) {}
void tim12_set_duty(uint16_t) noexcept {}

}  // namespace ems::hal
