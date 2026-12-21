/* Watchdog do nucleo e200z6 (GM ACDelco E83). Ver watchdog.h. NAO executado em chip. */
#include "watchdog.h"
#include "intc.h"

#define SPR_TSR 336
#define SPR_TCR 340

#define BIT64(n) (1u << (63 - (n)))
_Static_assert(E83_TCR_WRC_RESET == BIT64(34), "TCR[WRC] = 0b10 nao e o bit 34");
_Static_assert(E83_TCR_WIE == BIT64(36), "TCR[WIE] nao e o bit 36");
_Static_assert(E83_TSR_ENW == BIT64(32), "TSR[ENW] nao e o bit 32");
_Static_assert(E83_TSR_WIS == BIT64(33), "TSR[WIS] nao e o bit 33");
_Static_assert(E83_TCR_WP_MASK == (BIT64(32) | BIT64(33)), "TCR[WP] nao ocupa os bits 32-33");
_Static_assert(E83_TCR_WPEXT_MASK == (BIT64(43) | BIT64(44) | BIT64(45) | BIT64(46)),
               "TCR[WPEXT] nao ocupa os bits 43-46");
/* Tabela 2-16 do CORE: WPEXT 1001 / WP 00 = bit 36, 2^28 ciclos; WPEXT 1001 / WP 11 = bit 39, 2^25 ciclos. */
_Static_assert(E83_WDT_PERIOD_CYCLES(E83_WDT_N_BOOT) == 268435456ull, "periodo de boot difere da Tabela 2-16");
_Static_assert(E83_WDT_PERIOD_CYCLES(E83_WDT_N_RUN) == 33554432ull, "periodo de marcha difere da Tabela 2-16");
_Static_assert(((E83_WDT_N_BOOT >> 2) == 0x9u) && ((E83_WDT_N_BOOT & 3u) == 0u), "bit 36 = WPEXT 1001, WP 00");
_Static_assert(((E83_WDT_N_RUN >> 2) == 0x9u) && ((E83_WDT_N_RUN & 3u) == 3u), "bit 39 = WPEXT 1001, WP 11");
/* Reset entre 2P e 3P (watchdog.h): em marcha, a 80 MHz, entre 0,8 e 1,3 s. */
_Static_assert(2ull * E83_WDT_PERIOD_CYCLES(E83_WDT_N_RUN) >= 8ull * (E83_FSYS_HZ / 10u),
               "watchdog de marcha reinicia antes de 0,8 s");
_Static_assert(3ull * E83_WDT_PERIOD_CYCLES(E83_WDT_N_RUN) <= 13ull * (E83_FSYS_HZ / 10u),
               "watchdog de marcha demora mais de 1,3 s");

#define MTSPR(spr, v) __asm__ volatile("mtspr %0, %1" : : "i"(spr), "r"(v) : "memory")
#define MFSPR(spr) ({ uint32_t v_; __asm__ volatile("mfspr %0, %1" : "=r"(v_) : "i"(spr)); v_; })

/* MSR[EE] desligado durante o read-modify-write do TCR: o TCR tambem guarda DIE/ARE do tick e nao pode ser
 * regravado com um valor velho. */

void e83_wdt_kick(void)
{
    MTSPR(SPR_TSR, E83_TSR_ENW | E83_TSR_WIS);
}

static void write_tcr_wp(uint32_t n, uint32_t extra)
{
    const uint32_t msr = e83_irq_save();
    const uint32_t tcr = MFSPR(SPR_TCR) & ~(E83_TCR_WP_MASK | E83_TCR_WPEXT_MASK | E83_TCR_WIE);
    e83_wdt_kick();
    MTSPR(SPR_TCR, tcr | e83_tcr_wp_fields(n) | extra);
    __asm__ volatile("isync" ::: "memory");
    e83_wdt_kick();
    e83_irq_restore(msr);
}

void e83_wdt_start(uint32_t n)
{
    write_tcr_wp(n, E83_TCR_WRC_RESET);
}

void e83_wdt_set_period(uint32_t n)
{
    write_tcr_wp(n, 0u);   /* o WRC ja gravado fica (TCR lido e regravado; WRC nao volta a 0 por software) */
}
