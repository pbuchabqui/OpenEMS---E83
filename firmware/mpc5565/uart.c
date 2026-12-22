/* Driver UART (eSCI A) do MPC5565 (GM ACDelco E83).
 *
 * Fonte: MPC5565 RM Rev. 1.0, cap. 17 (eSCI). Base do eSCI A: 0xFFF3_8000.
 *
 * NAO executado em chip. Sem E83_PINOUT_CONFIRMADO, nao configura pads do SIU.
 * Em C puro: compilado com powerpc-linux-gnu-gcc-13 via link_openems.sh / check.sh.
 */
#include "uart.h"

#include <stdbool.h>
#include <stdint.h>

/* ============================================================================
 * 1. Enderecos e registradores do eSCI A (RM Tabela 17-2)
 * ============================================================================ */
#define E83_UART_BASE 0xFFF38000u

#define kScibd (E83_UART_BASE + 0x00u)   /* Baud Rate Register */
#define kScicr1 (E83_UART_BASE + 0x04u)  /* Control Register 1 */
#define kScicr2 (E83_UART_BASE + 0x08u)  /* Control Register 2 */
#define kScisr (E83_UART_BASE + 0x0Cu)   /* Status Register */
#define kScidr (E83_UART_BASE + 0x10u)   /* Data Register */

/* SCICR1 (RM Tabela 17-5): numeracao do RM, bit 0 = LSB. */
#define kScicr1TIE  (1u << 7u)   /* Transmit Interrupt Enable */
#define kScicr1TCIE (1u << 6u)   /* Transmit Complete Interrupt Enable */
#define kScicr1RIE  (1u << 5u)   /* Receiver Interrupt Enable */
#define kScicr1ILIE (1u << 4u)   /* Idle Line Interrupt Enable */
#define kScicr1TE   (1u << 3u)   /* Transmitter Enable */
#define kScicr1RE   (1u << 2u)   /* Receiver Enable */
#define kScicr1RWU  (1u << 1u)   /* Receiver Wakeup */
#define kScicr1SBK  (1u << 0u)   /* Send Break */

/* SCISR (RM Tabela 17-7): bit 0 = LSB. */
#define kScisrTDRE  (1u << 7u)   /* Transmit Data Register Empty */
#define kScisrTC    (1u << 6u)   /* Transmit Complete */
#define kScisrRDRF  (1u << 5u)   /* Receive Data Register Full */
#define kScisrIDLE  (1u << 4u)   /* Idle Line */
#define kScisrOR    (1u << 3u)   /* Overrun */

/* ============================================================================
 * 2. Leitura/escrita de registradores (mesmo padrao de can_e83.cpp)
 * ============================================================================ */
#ifdef E83_HOST_TEST
extern uint32_t e83_test_uart_rd(uint32_t a);
extern void e83_test_uart_wr(uint32_t a, uint32_t v);
extern void e83_test_uart_wr16(uint32_t a, uint16_t v);
static uint32_t rd(uint32_t a) { return e83_test_uart_rd(a); }
static void wr(uint32_t a, uint32_t v) { e83_test_uart_wr(a, v); }
static void wr16(uint32_t a, uint16_t v) { e83_test_uart_wr16(a, v); }
#else
static uint32_t rd(uint32_t a) { return *(volatile uint32_t *)a; }
static void wr(uint32_t a, uint32_t v) { *(volatile uint32_t *)a = v; }
static void wr16(uint32_t a, uint16_t v) { *(volatile uint16_t *)a = v; }
#endif

/* ============================================================================
 * 3. Ring buffers de software (RX e TX)
 * ============================================================================ */
#define UART_RX_SIZE 64u
#define UART_TX_SIZE 256u

static volatile uint8_t g_rx_buf[UART_RX_SIZE];
static volatile uint16_t g_rx_head = 0u, g_rx_tail = 0u;

static volatile uint8_t g_tx_buf[UART_TX_SIZE];
static volatile uint16_t g_tx_head = 0u, g_tx_tail = 0u;

static bool rx_full(void) {
    return (uint16_t)((g_rx_head + 1u) % UART_RX_SIZE) == g_rx_tail;
}
static bool rx_empty(void) { return g_rx_head == g_rx_tail; }
static void rx_push(uint8_t b) {
    g_rx_buf[g_rx_head] = b;
    g_rx_head = (uint16_t)((g_rx_head + 1u) % UART_RX_SIZE);
}
static uint8_t rx_pop(void) {
    uint8_t b = g_rx_buf[g_rx_tail];
    g_rx_tail = (uint16_t)((g_rx_tail + 1u) % UART_RX_SIZE);
    return b;
}

static bool tx_full(void) {
    return (uint16_t)((g_tx_head + 1u) % UART_TX_SIZE) == g_tx_tail;
}
static bool tx_empty(void) { return g_tx_head == g_tx_tail; }
static bool tx_push(uint8_t b) {
    if (tx_full()) { return false; }
    g_tx_buf[g_tx_head] = b;
    g_tx_head = (uint16_t)((g_tx_head + 1u) % UART_TX_SIZE);
    return true;
}
static uint8_t tx_pop(void) {
    uint8_t b = g_tx_buf[g_tx_tail];
    g_tx_tail = (uint16_t)((g_tx_tail + 1u) % UART_TX_SIZE);
    return b;
}

/* ============================================================================
 * 4. Baud rate
 * ============================================================================ */
#ifndef E83_UART_BAUD
#define E83_UART_BAUD 115200u
#endif

/* baud = f_sys / (16 * (SCIBD + 1))  (RM 17.4.1.1, modo normal, SBR[12:0])
 * SCIBD tem 13 bits (0..8191). */
static uint16_t compute_scibd(uint32_t f_sys, uint32_t baud) {
    uint32_t sbr = f_sys / (16u * baud);
    if (sbr < 1u) { sbr = 1u; }
    if (sbr > 8191u) { sbr = 8191u; }
    return (uint16_t)sbr;
}

/* ============================================================================
 * 5. API pública (extern "C" no header, bate com hal/uart.h do OpenEMS)
 * ============================================================================ */

void e83_uart_init(uint32_t baud) {
    uint16_t scibd = compute_scibd(80000000u, baud);

    /* Desabilita transmissor e receptor antes de reconfigurar. */
    wr(kScicr1, rd(kScicr1) & ~(kScicr1TE | kScicr1RE));

    /* Baud rate: SCIBD[7:0] em kScibd, bits [10:8] no offset +2 (mapa de 16 bits). */
    wr(kScibd, (uint32_t)(scibd & 0x1FFu));
    wr16(kScibd + 2u, (uint16_t)((scibd >> 9u) & 0x7u));
    /* SCICR2: modo normal, sem prescaler extra. */
    wr(kScicr2, 0u);

    /* SCICR1: 8 bits, sem paridade, TX e RX habilitados, interrupcoes desligadas
     * (polling ou ISR separado via e83_uart_isr). */
    wr(kScicr1, kScicr1TE | kScicr1RE);

    /* Limpa flags de status. */
    (void)rd(kScisr);
    (void)rd(kScidr);

    g_rx_head = g_rx_tail = 0u;
    g_tx_head = g_tx_tail = 0u;
}

void e83_uart_enable_rx(void) {
    uint32_t cr1 = rd(kScicr1);
    cr1 |= kScicr1RE | kScicr1RIE;
    wr(kScicr1, cr1);
}

void e83_uart_poll_rx(uint16_t max_bytes) {
    while (max_bytes-- > 0u) {
        uint32_t sr = rd(kScisr);
        if ((sr & kScisrRDRF) == 0u) { break; }
        uint8_t b = (uint8_t)rd(kScidr);
        if (!rx_full()) { rx_push(b); }
        /* Se o ring estiver cheio, o byte eh descartado. */
    }
}

bool e83_uart_rx_pop(uint8_t *byte) {
    if (rx_empty()) { return false; }
    *byte = rx_pop();
    return true;
}

bool e83_uart_tx_push(uint8_t byte) {
    if (tx_full()) { return false; }
    bool was_empty = tx_empty();
    if (!tx_push(byte)) { return false; }
    /* Se o TX estava vazio, dispara a primeira escrita no FIFO de transmissao. */
    if (was_empty) {
        uint32_t sr = rd(kScisr);
        if ((sr & kScisrTDRE) != 0u) {
            wr(kScidr, (uint32_t)tx_pop());
        }
    }
    return true;
}

void e83_uart_tx_poll_nb(uint16_t max_bytes) {
    while (max_bytes-- > 0u) {
        uint32_t sr = rd(kScisr);
        if ((sr & kScisrTDRE) == 0u) { break; }   /* FIFO de TX cheio ou ocupado */
        if (tx_empty()) { break; }
        wr(kScidr, (uint32_t)tx_pop());
    }
}

uint16_t e83_uart_tx_free(void) {
    uint16_t used = (uint16_t)((g_tx_head + UART_TX_SIZE - g_tx_tail) % UART_TX_SIZE);
    return (uint16_t)(UART_TX_SIZE - 1u - used);
}

void e83_uart_isr(void) {
    uint32_t sr = rd(kScisr);

    /* Recepcao: le todos os bytes disponiveis. */
    while ((sr & kScisrRDRF) != 0u) {
        uint8_t b = (uint8_t)rd(kScidr);
        if (!rx_full()) { rx_push(b); }
        sr = rd(kScisr);
    }

    /* Transmissao: enche o FIFO de TX enquanto houver espaco e dados. */
    while ((sr & kScisrTDRE) != 0u) {
        if (tx_empty()) { break; }
        wr(kScidr, (uint32_t)tx_pop());
        sr = rd(kScisr);
    }

    /* Limpa flag de idle/overrun se presentes. */
    if ((sr & (kScisrIDLE | kScisrOR)) != 0u) {
        (void)rd(kScisr);
        (void)rd(kScidr);
    }
}

/* ============================================================================
 * 6. Aliases com o nome esperado por hal/uart.h do OpenEMS (extern "C")
 * ============================================================================ */
void uart0_init(uint32_t baud) { e83_uart_init(baud); }
void uart0_poll_rx(uint16_t max_bytes) { e83_uart_poll_rx(max_bytes); }
void uart0_enable_rx(void) { e83_uart_enable_rx(); }
bool uart0_rx_pop(uint8_t *byte) { return e83_uart_rx_pop(byte); }
bool uart0_tx_push(uint8_t byte) { return e83_uart_tx_push(byte); }
void uart0_tx_poll_nb(uint16_t max_bytes) { e83_uart_tx_poll_nb(max_bytes); }
uint16_t uart0_tx_free(void) { return e83_uart_tx_free(); }
