/* main do teste de link do OpenEMS na E83. Sobe so o que a E83 ja tem (clock, Flash, base de tempo, INTC) e para.
 * A sequencia de inicializacao e o laco do OpenEMS (openems_init e o laco de 2/10/100 ms do main_stm32.cpp) ainda
 * nao foram portados: o link sem --gc-sections mantem todo o codigo do OpenEMS no ELF para medir e auditar. */
#include "clock.h"
#include "flash_biu.h"
#include "intc.h"
#include "timebase.h"

void e83_trap(void) __attribute__((noreturn));

int main(void)
{
    if (e83_clock_init() != E83_CLOCK_OK) {
        e83_trap();
    }
    e83_flash_biu_init();
    e83_timebase_init();
    e83_irq_enable();
    for (;;) {
    }
}
