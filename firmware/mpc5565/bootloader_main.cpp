/* main do estagio 1 (bootloader.h), gravado em L0 por build_bootloader.sh. NAO executado em chip.
 * So polling: nenhuma fonte de interrupcao e ligada (o TB ja conta desde o crt0). */
#include "bam_flasher.h"
#include "boot_can_stream.h"
#include "bootloader.h"
#include "can_e83.h"
#include "clock.h"
#include "flash_biu.h"
#include "watchdog.h"

extern "C" int main(void)
{
    e83_wdt_kick();
    const bool clock_ok = e83_clock_init() == E83_CLOCK_OK;
    e83_wdt_start(E83_WDT_N_BOOT);
    if (!clock_ok) {
        /* Sem clock nao ha CAN nem gravacao. O app trata a falha do clock sozinho; sem app, o watchdog reinicia e
           tenta o FMPLL de novo. */
        uint32_t entry;
        if (e83_boot_app_valid(&entry)) { e83_boot_jump(entry); }
        for (;;) { __asm__ volatile("" ::: "memory"); }
    }
    e83_flash_biu_init();
    e83_flasher_init(1);
    e83_can_clock_ok(1);
    e83_bootcan_init();
    e83_boot_jump(e83_boot_run());
}
