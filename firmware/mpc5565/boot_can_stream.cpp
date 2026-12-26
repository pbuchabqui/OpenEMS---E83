/* Ver boot_can_stream.h. NAO executado em chip. */
#include "boot_can_stream.h"
#include "boot_proto.h"
#include "hal/can.h"
#include "timebase.h"
#include "watchdog.h"

using ems::hal::CanFrame;

namespace {
uint8_t s_rx_buf[8];
uint32_t s_rx_len, s_rx_i;

uint8_t s_tx_buf[8];
uint32_t s_tx_len;

uint64_t s_recover_t0;
bool s_recovering;

constexpr uint64_t kTxTimeout = 100ull * E83_TB_PER_MS;
constexpr uint64_t kRecoverRetry = 100ull * E83_TB_PER_MS;

void tx_flush()
{
    if (s_tx_len == 0u) { return; }
    CanFrame f{};
    f.id = E83_BOOTCAN_RSP_ID;
    f.extended = false;
    f.dlc = static_cast<uint8_t>(s_tx_len);
    for (uint32_t i = 0u; i < s_tx_len; ++i) { f.data[i] = s_tx_buf[i]; }
    /* Um unico MB de TX: espera o quadro anterior sair. Sem ninguem no barramento ele nunca sai: desiste do novo. */
    const uint64_t t0 = e83_tb_read();
    while (!ems::hal::can0_tx(f) && e83_tb_read() - t0 < kTxTimeout) {
        e83_wdt_kick();
        e83_bootcan_service();
    }
    s_tx_len = 0u;
}
}  // namespace

extern "C" void e83_bootcan_init(void)
{
    s_rx_len = s_rx_i = 0u;
    s_tx_len = 0u;
    s_recovering = false;
    ems::hal::can0_init();
}

extern "C" void e83_bootcan_service(void)
{
    if (!ems::hal::can0_bus_off()) { s_recovering = false; return; }
    const uint64_t now = e83_tb_read();
    if (s_recovering && now - s_recover_t0 < kRecoverRetry) { return; }
    s_recovering = true;
    s_recover_t0 = now;
    (void)ems::hal::can0_recover();
}

extern "C" bool e83_bootcan_rx_pop(uint8_t *b)
{
    if (s_rx_i == s_rx_len) {
        CanFrame f;
        for (;;) {
            if (!ems::hal::can0_rx_pop(f)) { return false; }
            if (f.id != E83_BOOTCAN_CMD_ID || f.extended) { continue; }   /* nao e deste protocolo: descarta */
            break;
        }
        s_rx_len = f.dlc > 8u ? 8u : f.dlc;
        s_rx_i = 0u;
        for (uint32_t i = 0u; i < s_rx_len; ++i) { s_rx_buf[i] = f.data[i]; }
        if (s_rx_len == 0u) { return false; }   /* quadro de 0 B: nada a entregar desta vez */
    }
    *b = s_rx_buf[s_rx_i++];
    return true;
}

extern "C" void e83_bootcan_tx_push(uint8_t b)
{
    s_tx_buf[s_tx_len++] = b;
    if (s_tx_len == 8u) { tx_flush(); }
}

extern "C" void e83_bootcan_tx_kick(void) { tx_flush(); }
