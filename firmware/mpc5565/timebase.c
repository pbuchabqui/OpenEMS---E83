/* Base de tempo do MPC5565 (GM ACDelco E83). Ver timebase.h. NAO executado em chip. */
#include "timebase.h"
#include "boot_defs.h"

/* SPRs (CORE Tabela 2-x): DEC 22, DECAR 54, TBL/TBU leitura 268/269, TSR 336, TCR 340. */
#define SPR_DEC    22
#define SPR_DECAR  54
#define SPR_TSR    336
#define SPR_TCR    340

/* Bit n (numeracao 32-63 do CORE) = 1 << (63 - n). */
#define BIT64(n)   (1u << (63 - (n)))
#define TCR_DIE    0x04000000u                           /* TCR bit 37 (CORE Tabela 2-15) */
#define TCR_ARE    0x00400000u                           /* TCR bit 41 */
#define TSR_DIS    0x08000000u                           /* TSR bit 36 (CORE Fig. 2-25), w1c */
_Static_assert(TCR_DIE == BIT64(37), "TCR[DIE] nao e o bit 37");
_Static_assert(TCR_ARE == BIT64(41), "TCR[ARE] nao e o bit 41");
_Static_assert(TSR_DIS == BIT64(36), "TSR[DIS] nao e o bit 36");
_Static_assert(TSR_DIS == ((uint32_t)TSR_DIS_H << 16), "TSR_DIS_H do crt0 difere de TSR[DIS]");

#define MTSPR(spr, v) __asm__ volatile("mtspr %0, %1" : : "i"(spr), "r"(v) : "memory")
#define MFSPR(spr) ({ uint32_t v_; __asm__ volatile("mfspr %0, %1" : "=r"(v_) : "i"(spr)); v_; })

static volatile uint32_t tick_count;

__attribute__((weak)) void e83_tick_hook(void) { }

/* Chamado pelo e83_dec_isr do crt0, que ja limpou o TSR[DIS]. */
void e83_tick_isr(void)
{
    tick_count = tick_count + 1u;
    e83_tick_hook();
}

void e83_timebase_init(void)
{
    /* DEC e DECAR sao indefinidos depois do POR e o TB ja conta desde o crt0: o DIS pode estar em 1.
       Ordem: DIE desligado, DECAR, DEC, limpa DIS, liga DIE + ARE. O TCR e lido e regravado: o WRC, uma vez
       diferente de 0, nao muda mais (CORE Tabela 2-15), e o resto fica como estava. */
    uint32_t tcr = MFSPR(SPR_TCR);
    MTSPR(SPR_TCR, tcr & ~(TCR_DIE | TCR_ARE));
    /* Periodo: o CORE 2.9.5 diz que o DECAR e copiado para o DEC quando ele decrementa de 1 para 0, logo o DEC
       passa por DECAR, ..., 1 e recarrega: DECAR ciclos por evento (80000 = 1 ms a 80 MHz). Se o silicio usar
       DECAR + 1, o tick erra 12,5 ppm; millis()/micros() vem do TB e nao herdam esse erro. */
    MTSPR(SPR_DECAR, (uint32_t)E83_DEC_PERIOD);
    MTSPR(SPR_DEC, (uint32_t)E83_DEC_PERIOD);
    MTSPR(SPR_TSR, TSR_DIS);
    tick_count = 0u;
    MTSPR(SPR_TCR, (tcr & ~(TCR_DIE | TCR_ARE)) | TCR_DIE | TCR_ARE);
    __asm__ volatile("isync" ::: "memory");
}

uint64_t e83_tb_read(void)
{
    uint32_t hi, lo, hi2;
    do {
        hi = MFSPR(269);                                 /* TBU */
        lo = MFSPR(268);                                 /* TBL */
        hi2 = MFSPR(269);
    } while (hi != hi2);                                 /* o TBL deu a volta entre as leituras */
    return ((uint64_t)hi << 32) | lo;
}

uint32_t micros(void) { return (uint32_t)(e83_tb_read() / E83_TB_PER_US); }
uint32_t millis(void) { return (uint32_t)(e83_tb_read() / E83_TB_PER_MS); }
uint32_t e83_ticks(void) { return tick_count; }

void e83_delay_us(uint32_t us)
{
    const uint64_t end = e83_tb_read() + (uint64_t)us * E83_TB_PER_US;
    while (e83_tb_read() < end) {
    }
}
