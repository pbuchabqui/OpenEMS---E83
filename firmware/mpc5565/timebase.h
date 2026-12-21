/* Base de tempo do MPC5565 (GM ACDelco E83): time base (TB) e decrementer (DEC) do e200z6. NAO executado em chip.
 * Fonte: e200z6 PowerPC Core Reference Manual Rev. 0 (CORE), 2.9.
 *
 * O TB e o DEC contam no clock do sistema (HID0[SEL_TBCLK] = 0, ligado pelo crt0). Antes do e83_clock_init() o
 * clock e o do reset (1,5 x cristal), entao millis()/micros() e o tick so valem depois dele: chame
 * e83_timebase_init() depois de e83_clock_init() ter retornado OK.
 *
 * millis()/micros() tem o mesmo contrato do OpenEMS (hal/stm32h562/system.h): uint32_t que da a volta, desde o
 * boot. Os dois vem do TB (64 bits), nao do contador do tick: nao acumulam erro de periodo do DEC.
 */
#pragma once
#include <stdint.h>
#include "clock.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef E83_TICK_HZ
#define E83_TICK_HZ 1000u
#endif

#define E83_TB_PER_US  ((E83_FSYS_HZ) / 1000000u)
#define E83_TB_PER_MS  ((E83_FSYS_HZ) / 1000u)
#define E83_DEC_PERIOD ((E83_FSYS_HZ) / (E83_TICK_HZ))

E83_STATIC_ASSERT((E83_FSYS_HZ) % 1000000u == 0u, "E83_FSYS_HZ tem de ser multiplo de 1 MHz (micros exato)");
E83_STATIC_ASSERT((E83_FSYS_HZ) % (E83_TICK_HZ) == 0u, "periodo do tick nao e inteiro em ciclos do TB");
E83_STATIC_ASSERT((E83_DEC_PERIOD) >= 1000u, "tick rapido demais: o handler nao cabe no periodo");

/* Liga o tick periodico: DEC com auto-reload (TCR[ARE]) e interrupcao (TCR[DIE]). O evento so chega com
 * MSR[EE] = 1 (e83_irq_enable(), intc.h). */
void e83_timebase_init(void);

/* TB de 64 bits (TBU/TBL com releitura se o TBU mudar no meio). */
uint64_t e83_tb_read(void);

/* noexcept em C++: o hal/stm32h562/system.h do OpenEMS declara os dois assim, e uma redeclaracao sem noexcept
 * nao compila. */
uint32_t millis(void) E83_NOEXCEPT;
uint32_t micros(void) E83_NOEXCEPT;

/* Espera ocupada pelo TB. Nao depende do tick nem de interrupcao. */
void e83_delay_us(uint32_t us);

/* Ticks desde e83_timebase_init() (incrementado no handler do DEC). */
uint32_t e83_ticks(void);

/* Gancho chamado a cada tick, dentro da interrupcao (MSR[EE] = 0). Definicao fraca vazia no timebase.c; a
 * aplicacao define o forte. Tem de terminar bem antes de um periodo (E83_DEC_PERIOD ciclos). */
void e83_tick_hook(void);

#ifdef __cplusplus
}
#endif
