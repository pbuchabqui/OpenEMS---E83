/* main da imagem de leitura (leitor.h). NAO executado em chip.
 * FLASH_BIUCR fica no valor do reset, de proposito: os wait states mais lentos valem em qualquer clock. */
#include "boot_can_stream.h"
#include "clock.h"
#include "intc.h"
#include "leitor.h"
#include "timebase.h"
#include "uart.h"
#include "watchdog.h"

#ifndef E83_CAN_PADS_VERIFIED
#define E83_CAN_PADS_VERIFIED 0
#endif
#if !E83_CAN_PADS_VERIFIED && !E83_UART_PADS_VERIFIED
#error "leitor sem CAN e sem serial: nao haveria como receber comando"
#endif

/* [BANCADA] watchdog externo: ver bancada_main.c. */
__attribute__((weak)) int e83_sbc_service(void) { return 0; }

void e83_leitor_service(void)
{
    e83_wdt_kick();
    (void)e83_sbc_service();
}

#if E83_UART_PADS_VERIFIED
static bool uart_tx(uint8_t b)
{
    const uint64_t t0 = e83_tb_read();
    while (!e83_uart_tx_push(b)) {
        e83_leitor_service();
        if (e83_tb_read() - t0 > 100ull * E83_TB_PER_MS) { return false; }
    }
    return true;
}
static const struct e83_leitor_link s_uart = { e83_uart_rx_pop, uart_tx, e83_uart_tx_kick };
#endif

#if E83_CAN_PADS_VERIFIED
void e83_can_clock_ok(int ok);   /* can_e83.h e so C++ */
#endif

int main(void)
{
    e83_wdt_kick();
    const int clock_ok = e83_clock_init() == E83_CLOCK_OK;
    e83_wdt_start(E83_WDT_N_BOOT);
    while (!clock_ok) { e83_leitor_service(); }   /* sem taxa certa nao ha com quem falar: ver a imagem de bancada */
#if E83_UART_PADS_VERIFIED
    e83_uart_clock_ok(1);
    e83_uart_init(115200u);
    e83_uart_enable_rx();
#endif
#if E83_CAN_PADS_VERIFIED
    e83_can_clock_ok(1);
    e83_bootcan_init();
#endif
    e83_irq_enable();   /* tambem exigido pela leitura protegida contra ECC */
    for (;;) {
        e83_leitor_service();
#if E83_UART_PADS_VERIFIED
        e83_leitor_poll(&s_uart);
#endif
#if E83_CAN_PADS_VERIFIED
        e83_leitor_poll(&e83_leitor_can);
#endif
    }
}
