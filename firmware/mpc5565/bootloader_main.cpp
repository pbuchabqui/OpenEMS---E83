/* main do estagio 1 do bootloader de 2 estagios (bootloader.h, boot_proto.h, boot_entry.h). NAO executado em
 * chip. Grava-se em L0 (0x0000_0000-0x0000_3FFF) com build_bootloader.sh (mpc5565_e83_boot1.ld); so pela
 * primeira vez, por BAM/JTAG/I-O-Terminal (docs/bancada.md) - depois disso, atualiza o estagio 2 (M0+) por CAN.
 *
 * So polling: sem e83_timebase_init() nem e83_irq_enable(), o TB ja conta sozinho (crt0.S liga no boot) e a
 * leitura por e83_tb_read() nao depende de interrupcao nenhuma - nem o watchdog (watchdog.h, via SPR). Os
 * vetores/INTC do crt0 ficam prontos mas nunca disparam (MSR[EE] continua 0): symbols resolvidos, nada chamado.
 */
extern "C" {
#include "bam_flasher.h"
#include "clock.h"
#include "flash_biu.h"
#include "watchdog.h"
}
#include "bootloader.h"
#include "boot_can_stream.h"
#include "boot_proto.h"
#include "can_e83.h"

extern "C" int main(void)
{
    e83_wdt_kick();
    const int clock_ok = e83_clock_init() == E83_CLOCK_OK;
    e83_wdt_start(E83_WDT_N_BOOT);
    if (!clock_ok) {
        for (;;) { e83_wdt_kick(); }   /* sem clock certo: nada de Flash nem CAN, so segura o watchdog */
    }
    e83_flash_biu_init();
    e83_flasher_init(1);
    e83_can_clock_ok(1);
    e83_bootcan_init();

    if (e83_boot_window(E83_BOOT_WINDOW_MS)) {
        e83_boot_update_loop();
    }
    e83_boot_jump_to_app();   /* nao retorna */
}
