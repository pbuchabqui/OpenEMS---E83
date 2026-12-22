/* Ver uart.h. Em C puro. */
#include "uart.h"

#include "clock.h"
#include "intc.h"

/* eSCI A (RM Tabela 20-2). */
#define kBase 0xFFFB0000u
#define kCr1 (kBase + 0x00u)   /* 32 bits */
#define kCr2 (kBase + 0x04u)   /* 16 bits */
#define kDr (kBase + 0x06u)    /* 16 bits; dado nos 8 bits baixos */
#define kSr (kBase + 0x08u)    /* 32 bits; flags limpam escrevendo 1 */

/* CR1: SBR nos bits 3-15 do RM (metade alta); controle na metade baixa. */
#define kCr1SbrShift 16u
#define kCr1Tie (1u << 7)
#define kCr1Rie (1u << 5)      /* interrompe em RDRF e em OR */
#define kCr1Te (1u << 3)
#define kCr1Re (1u << 2)

/* SR: bit 0 do RM e o mais significativo. */
#define kSrTdre 0x80000000u
#define kSrRdrf 0x20000000u
#define kSrOr 0x08000000u
#define kSrRxErr 0x07000000u   /* NF, FE, PF */

/* SIU_PCR (RM 6.3.1.51/52): PA = 1 e a funcao eSCI; TX com slew maximo, RX com pull-up. */
#define kSiuPcr 0xC3F90040u
#define kPcrTxAddr (kSiuPcr + 2u * 89u)
#define kPcrRxAddr (kSiuPcr + 2u * 90u)
#define kPcrTx 0x040Cu
#define kPcrRx 0x0403u

#define kIntcSource 146u       /* eSCI A combinado (RM Tabela 10-9) */
#define kIrqPriority 4u        /* abaixo do CRANK (12) e do prime (13) */

#ifdef E83_HOST_TEST
uint32_t e83_test_uart_rd32(uint32_t a);
uint16_t e83_test_uart_rd16(uint32_t a);
void e83_test_uart_wr32(uint32_t a, uint32_t v);
void e83_test_uart_wr16(uint32_t a, uint16_t v);
uint32_t e83_test_uart_irq_save(void);
void e83_test_uart_irq_restore(uint32_t msr);
#define rd32(a) e83_test_uart_rd32(a)
#define rd16(a) e83_test_uart_rd16(a)
#define wr32(a, v) e83_test_uart_wr32((a), (v))
#define wr16(a, v) e83_test_uart_wr16((a), (v))
#define irq_save() e83_test_uart_irq_save()
#define irq_restore(m) e83_test_uart_irq_restore(m)
#else
static uint32_t rd32(uint32_t a) { return *(volatile uint32_t *)a; }
static uint16_t rd16(uint32_t a) { return *(volatile uint16_t *)a; }
static void wr32(uint32_t a, uint32_t v) { *(volatile uint32_t *)a = v; }
static void wr16(uint32_t a, uint16_t v) { *(volatile uint16_t *)a = v; }
#define irq_save() e83_irq_save()
#define irq_restore(m) e83_irq_restore(m)
#endif

/* Aneis de um produtor e um consumidor: RX (ISR -> laco), TX (laco -> ISR). Um lugar fica sempre vazio. */
#define kRxSize 128u
#define kTxSize 256u
static volatile uint8_t g_rx[kRxSize];
static volatile uint8_t g_tx[kTxSize];
static volatile uint16_t g_rx_head, g_rx_tail, g_tx_head, g_tx_tail;
static bool g_clock_ok, g_ready;

static void cr1_set(uint32_t bits)
{
    const uint32_t msr = irq_save();   /* a ISR tambem mexe no CR1 (TIE) */
    wr32(kCr1, rd32(kCr1) | bits);
    irq_restore(msr);
}

void e83_uart_clock_ok(int ok) { g_clock_ok = ok != 0; }

void e83_uart_init(uint32_t baud)
{
    g_ready = false;
    g_rx_head = g_rx_tail = g_tx_head = g_tx_tail = 0u;
    if (E83_UART_PADS_VERIFIED == 0 || !g_clock_ok || baud == 0u) {
        return;
    }
    /* baud = fsys / (16 x SBR), SBR de 1 a 8191, arredondado (RM Tabela 20-3). */
    uint32_t sbr = (E83_FSYS_HZ + 8u * baud) / (16u * baud);
    if (sbr < 1u) {
        sbr = 1u;
    }
    if (sbr > 8191u) {
        sbr = 8191u;
    }
    wr16(kCr2, 0u);                    /* MDIS = 0, sem DMA nem LIN */
    wr32(kCr1, (sbr << kCr1SbrShift) | kCr1Te);
    wr16(kPcrTxAddr, kPcrTx);
    wr16(kPcrRxAddr, kPcrRx);
    g_ready = e83_intc_install(kIntcSource, e83_uart_isr, kIrqPriority) == E83_INTC_OK;
}

void e83_uart_enable_rx(void)
{
    if (g_ready) {
        cr1_set(kCr1Re | kCr1Rie);
    }
}

bool e83_uart_rx_pop(uint8_t *byte)
{
    if (g_rx_head == g_rx_tail) {
        return false;
    }
    *byte = g_rx[g_rx_tail];
    g_rx_tail = (uint16_t)((g_rx_tail + 1u) % kRxSize);
    return true;
}

bool e83_uart_tx_push(uint8_t byte)
{
    const uint16_t next = (uint16_t)((g_tx_head + 1u) % kTxSize);
    if (!g_ready || next == g_tx_tail) {
        return false;
    }
    g_tx[g_tx_head] = byte;
    g_tx_head = next;
    cr1_set(kCr1Tie);                  /* depois de avancar o indice */
    return true;
}

void e83_uart_tx_kick(void)
{
    if (g_ready && g_tx_head != g_tx_tail) {
        cr1_set(kCr1Tie);
    }
}

uint16_t e83_uart_tx_free(void)
{
    if (!g_ready) {
        return 0u;
    }
    return (uint16_t)(kTxSize - 1u - ((g_tx_head + kTxSize - g_tx_tail) % kTxSize));
}

void e83_uart_isr(void)
{
    const uint32_t sr = rd32(kSr);

    if ((sr & (kSrRdrf | kSrOr)) != 0u) {
        const uint8_t byte = (uint8_t)rd16(kDr);
        wr32(kSr, sr & (kSrRdrf | kSrOr | kSrRxErr));
        const uint16_t next = (uint16_t)((g_rx_head + 1u) % kRxSize);
        if ((sr & kSrRdrf) != 0u && next != g_rx_tail) {   /* anel cheio: o byte se perde */
            g_rx[g_rx_head] = byte;
            g_rx_head = next;
        }
    }

    if ((rd32(kCr1) & kCr1Tie) != 0u && (sr & kSrTdre) != 0u) {
        if (g_tx_head == g_tx_tail) {
            /* Nada a enviar: desliga a interrupcao e deixa TDRE em 1 para a proxima vez. */
            wr32(kCr1, rd32(kCr1) & ~kCr1Tie);
        } else {
            wr32(kSr, kSrTdre);        /* limpar ANTES de escrever o dado (RM 20.4.4.2) */
            wr16(kDr, g_tx[g_tx_tail]);
            g_tx_tail = (uint16_t)((g_tx_tail + 1u) % kTxSize);
        }
    }
}
