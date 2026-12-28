/* main da imagem de GRAVACAO via BAM (bam_flasher.h; comandos em bam_flasher_cmd.c). NAO executado em chip. */
#include "bam_flasher.h"
#include "byte_link.h"
#include "clock.h"
#include "errata_workarounds.h"  /* e605/e2181 static asserts */
#include "flash_biu.h"
#include "intc.h"
#include "watchdog.h"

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
    e83_flash_biu_init();
    e83_flasher_init(1);
#if E83_UART_PADS_VERIFIED
    e83_link_uart_init();
#endif
#if E83_CAN_PADS_VERIFIED
    e83_link_can_init();
#endif
    e83_irq_enable();
    for (;;) {
        e83_link_service();
#if E83_UART_PADS_VERIFIED
        e83_flasher_poll(&e83_link_uart);
#endif
#if E83_CAN_PADS_VERIFIED
        e83_flasher_poll(&e83_link_can);
#endif
    }
}
