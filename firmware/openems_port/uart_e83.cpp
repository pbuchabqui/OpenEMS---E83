// Contrato ems::hal::uart0_* do OpenEMS sobre o driver do eSCI A (firmware/mpc5565/uart.c). O header do OpenEMS
// e incluido para o compilador conferir as assinaturas.
#include "hal/uart.h"

#include "uart.h"

namespace ems::hal {

void uart0_init(uint32_t baud) noexcept { e83_uart_init(baud); }
void uart0_enable_rx() noexcept { e83_uart_enable_rx(); }
void uart0_poll_rx(uint16_t) noexcept {}   // a recepcao e toda por interrupcao
bool uart0_rx_pop(uint8_t& byte) noexcept { return e83_uart_rx_pop(&byte); }
bool uart0_tx_push(uint8_t byte) noexcept { return e83_uart_tx_push(byte); }
void uart0_tx_poll_nb(uint16_t) noexcept { e83_uart_tx_kick(); }
uint16_t uart0_tx_free() noexcept { return e83_uart_tx_free(); }

}  // namespace ems::hal
