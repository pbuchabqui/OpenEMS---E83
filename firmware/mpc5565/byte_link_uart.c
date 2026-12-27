/* eSCI A do byte_link.h. */
#include "byte_link.h"
#include "timebase.h"
#include "uart.h"

static bool uart_tx(uint8_t b)
{
    const uint64_t t0 = e83_tb_read();
    while (!e83_uart_tx_push(b)) {
        e83_link_service();
        if (e83_tb_read() - t0 > 100ull * E83_TB_PER_MS) { return false; }
    }
    return true;
}

void e83_link_uart_init(void)
{
    e83_uart_clock_ok(1);
    e83_uart_init(115200u);
    e83_uart_enable_rx();
}

const struct e83_byte_link e83_link_uart = { e83_uart_rx_pop, uart_tx, e83_uart_tx_kick };
