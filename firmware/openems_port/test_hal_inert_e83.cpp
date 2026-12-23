// Host: a HAL inerte nunca devolve valor de aparencia saudavel.
#include <cstdio>
#include <cstring>

#include "hal/ac_request.h"
#include "hal/aux_gpio.h"
#include "hal/etb_driver.h"
#include "hal/ewg_driver.h"
#include "hal/flex_fuel.h"
#include "hal/sd.h"
#include "hal/system.h"

static int g_fail = 0, g_pass = 0;
#define EXPECT(c)                                                                     \
    do {                                                                              \
        if (c) { ++g_pass; } else { ++g_fail; std::printf("FALHA %d: %s\n", __LINE__, #c); } \
    } while (0)

int main() {
    using namespace ems::hal;
    etb_driver_data_t d;
    std::memset(&d, 0xA5, sizeof(d));
    EXPECT(!etb_driver_init());
    EXPECT(etb_driver_read_sensors(&d) == ETB_DRV_FAULT_NOT_INITIALIZED);
    EXPECT(d.fault == ETB_DRV_FAULT_NOT_INITIALIZED && d.state == ETB_DRV_STATE_OFF);
    EXPECT(d.tps1_raw == 0u && d.tps2_raw == 0u && d.tps_validated == 0.0f && d.motor_pwm == 0);
    EXPECT(etb_driver_read_sensors(nullptr) == ETB_DRV_FAULT_NOT_INITIALIZED);
    EXPECT(!etb_driver_set_motor_pwm(500));
    EXPECT(etb_driver_get_state() == ETB_DRV_STATE_OFF);
    EXPECT(!ac_request_poll(1000u));
    EXPECT(aux_gpio_key_raw());
    EXPECT(!ewg_driver_init());
    EXPECT(ewg_driver_read_position_raw() == 0u);
    EXPECT(!flex_fuel_valid() && flex_fuel_ethanol_pct() == 0u);
    EXPECT(sd_state() == SdState::ABSENT && sd_op_status() == SdOpStatus::IDLE);
    EXPECT(!sd_read_start(0u, nullptr) && !sd_write_start(0u, nullptr));
    EXPECT(!icache_is_enabled() && icache_hits() == 0u && icache_misses() == 0u);
    std::printf("test_hal_inert_e83: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
