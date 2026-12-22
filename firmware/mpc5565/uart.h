/* Driver UART (eSCI A) do MPC5565 (GM ACDelco E83). NAO executado em chip.
 *
 * Fonte: MPC5565 RM Rev. 1.0, cap. 20 (eSCI), 6.3.1.51/52 (SIU_PCR89/90), Tabela 10-9 (INTC, vetor 146). A errata
 * do MPC5565 nao foi conferida para o eSCI.
 *
 * Por interrupcao nos dois sentidos: o eSCI nao tem FIFO e a 115200 chega um byte a cada 87 us.
 * A interface do OpenEMS (ems::hal::uart0_*) fica em openems_port/uart_e83.cpp.
 */
#ifndef E83_UART_H
#define E83_UART_H

#include <stdbool.h>
#include <stdint.h>

/* [BANCADA] Portao dos pads: 1 depois de confirmar, na placa, que a serial esta em TXDA/RXDA (PCR89/90). Com 0 o
 * driver nao escreve em nenhum registrador. */
#ifndef E83_UART_PADS_VERIFIED
#define E83_UART_PADS_VERIFIED 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Sem o PLL o baud estaria errado: chamar antes de e83_uart_init. */
void e83_uart_clock_ok(int ok);
/* Configura eSCI, pads e instala a ISR. TX habilitado; RX so com e83_uart_enable_rx. */
void e83_uart_init(uint32_t baud);
void e83_uart_enable_rx(void);
bool e83_uart_rx_pop(uint8_t *byte);
/* Poe no anel de TX e liga a interrupcao de transmissao. Falso se o anel estiver cheio. */
bool e83_uart_tx_push(uint8_t byte);
/* Religa a interrupcao de transmissao se houver dado no anel. */
void e83_uart_tx_kick(void);
uint16_t e83_uart_tx_free(void);
void e83_uart_isr(void);

#ifdef __cplusplus
}
#endif

#endif /* E83_UART_H */
