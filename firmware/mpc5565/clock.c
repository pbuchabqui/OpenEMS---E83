/* FMPLL do MPC5565 (GM ACDelco E83). Ver clock.h. NAO executado em chip. */
#include "clock.h"

#define FMPLL_BASE   0xC3F80000u                     /* RM Tabela 1-3 */
#define FMPLL_SYNCR  (*(volatile uint32_t *)(FMPLL_BASE + 0x0u))
#define FMPLL_SYNSR  (*(volatile uint32_t *)(FMPLL_BASE + 0x4u))

/* FMPLL_SYNCR (RM Fig. 11-8; bit n da figura = 1 << (31 - n)) */
#define SYNCR_PREDIV(x) ((uint32_t)(x) << 28)        /* bits 1-3 */
#define SYNCR_MFD(x)    ((uint32_t)(x) << 23)        /* bits 4-8 */
#define SYNCR_RFD(x)    ((uint32_t)(x) << 19)        /* bits 10-12 */
#define SYNCR_RFD_MASK  SYNCR_RFD(7u)
#define SYNCR_LOCEN     (1u << 18)                   /* bit 13 */
#define SYNCR_LOLRE     (1u << 17)                   /* bit 14 */
#define SYNCR_LOCRE     (1u << 16)                   /* bit 15 */
#define SYNCR_DISCLK    (1u << 15)                   /* bit 16 */

/* FMPLL_SYNSR (RM Fig. 11-9) */
#define SYNSR_LOLF      (1u << 9)                    /* bit 22, w1c */
#define SYNSR_LOCF      (1u << 4)                    /* bit 27, w1c */
#define SYNSR_LOCK      (1u << 3)                    /* bit 28 */

/* Espera do travamento: o DS da ate 750 us (Tabela 12, spec 14). Cada volta do laco leva varios ciclos, e o pior
 * clock durante a busca e o modo auto-clock (>= 7,4 MHz): 200000 voltas passam de 25 ms, bem acima do limite. */
#define LOCK_SPINS 200000u

static inline void msync(void) { __asm__ volatile("msync" ::: "memory"); }

int32_t e83_clock_init(void)
{
    /* Passo 2a/2b (RM 11.4.3.1): sem modulacao (DEPTH = 0) e sem reset nem interrupcao por perda de travamento
       antes de mexer no MFD. O resto do SYNCR (RATE, EXP, LOLIRQ, LOCIRQ) vai a 0; CLKOUT fica como esta. */
    uint32_t keep = FMPLL_SYNCR & (SYNCR_PREDIV(7u) | SYNCR_MFD(31u) | SYNCR_RFD_MASK | SYNCR_DISCLK);
    FMPLL_SYNCR = keep;
    msync();

    /* Passo 2c: PREDIV e MFD finais com RFD = final + 1 (divide por 2), numa so escrita. O clock intermediario
       (E83_FSYS_HZ / 2) fica abaixo do final e do atual dobro do reset, o que limita o surto de corrente.
       RFD >= 1 ao mudar o MFD tambem protege do overshoot (RM 11.4.2.2). */
    FMPLL_SYNCR = (keep & SYNCR_DISCLK) | SYNCR_PREDIV(E83_PLL_PREDIV) | SYNCR_MFD(E83_PLL_MFD) | SYNCR_RFD(1u);
    msync();                                         /* RM 11.3.1.1: msync entre o MFD e a leitura do LOCK */

    /* Passo 3: espera o LOCK. */
    uint32_t n = LOCK_SPINS;
    while ((FMPLL_SYNSR & SYNSR_LOCK) == 0u) {
        if (--n == 0u) {
            return E83_CLOCK_ERR_LOCK_TIMEOUT;
        }
    }

    /* Passo 4: RFD final (0, divide por 1). So o RFD muda: sem nova busca de travamento. */
    FMPLL_SYNCR = (FMPLL_SYNCR & ~SYNCR_RFD_MASK) | SYNCR_RFD(0u);
    msync();

    /* Errata e1111: depois de travar, limpar LOLF (e LOCF) antes de ligar qualquer reacao a eles. */
    FMPLL_SYNSR = SYNSR_LOLF | SYNSR_LOCF;
    msync();

    /* Reset por perda de travamento (so com o PLL travado, RM Tabela 11-4) e por perda de clock. */
    FMPLL_SYNCR = FMPLL_SYNCR | SYNCR_LOLRE | SYNCR_LOCEN | SYNCR_LOCRE;
    msync();
    return E83_CLOCK_OK;
}
