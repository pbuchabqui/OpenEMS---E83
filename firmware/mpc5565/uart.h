#pragma once

/* Driver UART (eSCI) do MPC5565 (GM ACDelco E83). NAO executado em chip.
 *
 * Fonte: MPC5565 RM Rev. 1.0, cap. 17 (eSCI). Base do eSCI A: 0xFFF3_8000.
 *
 * Configuracao em tempo de compilacao:
 *   E83_UART_BAUD   baud rate (padrao 115200)
 *   E83_PINOUT_CONFIRMADO  1 = pinos de TX/RX do eSCI confirmados na bancada;
 *                          0 = driver compila mas nao configura pads (retorna sem fazer nada).
 *
 * A interface bate com hal/uart.h do OpenEMS (uart0_*). As funcoes sao
 * declaradas com linkage C para serem chamadas do main portado (C++).
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#define E83_UART_NOEXCEPT noexcept
#else
#define E83_UART_NOEXCEPT
#endif

/* Inicializa o eSCI a E83_UART_BAUD. Sem E83_PINOUT_CONFIRMADO, nao escreve
 * nos pads do SIU (apenas deixa a estrutura pronta). Chamar com interrupcoes
 * desligadas. */
void e83_uart_init(uint32_t baud) E83_UART_NOEXCEPT;

/* Habilita recepcao (RX). Chamar depois de e83_uart_init e de instalar o
 * handler do INTC para o eSCI. */
void e83_uart_enable_rx(void) E83_UART_NOEXCEPT;

/* Polifica RX (non-blocking): le ate max_bytes do FIFO e coloca no ring RX. */
void e83_uart_poll_rx(uint16_t max_bytes) E83_UART_NOEXCEPT;

/* Pop de um byte do ring RX. Retorna falso se vazio. */
bool e83_uart_rx_pop(uint8_t *byte) E83_UART_NOEXCEPT;

/* Push de um byte no ring TX. Retorna falso se cheio. */
bool e83_uart_tx_push(uint8_t byte) E83_UART_NOEXCEPT;

/* Drena o ring TX para o FIFO de transmissao (non-blocking, ate max_bytes). */
void e83_uart_tx_poll_nb(uint16_t max_bytes) E83_UART_NOEXCEPT;

/* Espaco livre no ring TX de software (bytes). */
uint16_t e83_uart_tx_free(void) E83_UART_NOEXCEPT;

/* Handler de interrupcao do eSCI (instalar no INTC, fonte eSCI_A). Chamar
 * do vetor de ISR correspondente. */
void e83_uart_isr(void) E83_UART_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#undef E83_UART_NOEXCEPT
