/* main da imagem de leitura (leitor.h). NAO executado em chip.
 * FLASH_BIUCR fica no valor do reset, de proposito: os wait states mais lentos valem em qualquer clock. */
#include "byte_link.h"
#include "clock.h"
#include "errata_workarounds.h"  /* e605/e2181 static asserts */
#include "intc.h"
#include "leitor.h"
#include "watchdog.h"

#if !E83_CAN_PADS_VERIFIED && !E83_UART_PADS_VERIFIED
#error "imagem sem CAN e sem serial: nao haveria como receber comando"
#endif

/* [BANCADA] watchdog externo: ver bancada_main.c. */
__attribute__((weak)) int e83_sbc_service(void) { return 0; }

void e83_link_service(void)
{
    e83_wdt_kick();
    (void)e83_sbc_service();
}

int main(void)
{
    e83_wdt_kick();
    const int clock_ok = e83_clock_init() == E83_CLOCK_OK;
    e83_wdt_start(E83_WDT_N_BOOT);
    while (!clock_ok) { e83_link_service(); }   /* sem taxa certa nao ha com quem falar: ver a imagem de bancada */
#if E83_UART_PADS_VERIFIED
    e83_link_uart_init();
#endif
#if E83_CAN_PADS_VERIFIED
    e83_link_can_init();
#endif
    e83_irq_enable();   /* tambem exigido pela leitura protegida contra ECC */
    for (;;) {
        e83_link_service();
#if E83_UART_PADS_VERIFIED
        e83_leitor_poll(&e83_link_uart);
#endif
#if E83_CAN_PADS_VERIFIED
        e83_leitor_poll(&e83_link_can);
#endif
    }
}
