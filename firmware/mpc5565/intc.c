/* INTC do MPC5565 (GM ACDelco E83). Ver intc.h. NAO executado em chip. */
#include "intc.h"

#define INTC_BASE      0xFFF48000u                       /* RM Tabela 10-3 */
#define INTC_CPR       (*(volatile uint32_t *)(INTC_BASE + 0x08u))
#define INTC_SSCIR(n)  (*(volatile uint8_t *)(INTC_BASE + 0x20u + (n)))
#define INTC_PSR(n)    (*(volatile uint8_t *)(INTC_BASE + 0x40u + (n)))

#define SSCIR_SET      0x02u                             /* bit 6 do byte (RM Fig. 10-12) */
#define SSCIR_CLR      0x01u                             /* bit 7 do byte */
#define PRI_MASK       0x0Fu                             /* PSRn bits 4-7, CPR bits 28-31 */

/* Tabela do crt0 (.isr_table_ram, inicio da .data na SRAM). */
extern e83_isr_t e83_isr_table[E83_INTC_VECTORS];

static inline void msync(void) { __asm__ volatile("msync" ::: "memory"); }
static inline void isync(void) { __asm__ volatile("isync" ::: "memory"); }

int32_t e83_intc_install(uint32_t vector, e83_isr_t isr, uint32_t priority)
{
    if (vector >= E83_INTC_VECTORS || isr == 0 || priority == 0u || priority > 15u) {
        return E83_INTC_ERR_ARG;
    }
    e83_isr_table[vector] = isr;                         /* uma escrita de 32 bits: atomica para o leitor */
    msync();                                             /* a entrada vale antes que a fonte possa disparar */
    INTC_PSR(vector) = (uint8_t)priority;
    msync();
    return E83_INTC_OK;
}

void e83_intc_sw_raise(uint32_t n)
{
    if (n < E83_INTC_SW_COUNT) {
        INTC_SSCIR(n) = SSCIR_SET;
        msync();
    }
}

void e83_intc_sw_clear(uint32_t n)
{
    if (n < E83_INTC_SW_COUNT) {
        INTC_SSCIR(n) = SSCIR_CLR;
        msync();                                         /* RM 10.3.1.4: limpar a fonte antes do EOIR */
    }
}

uint32_t e83_intc_raise_priority(uint32_t priority)
{
    const uint32_t prev = INTC_CPR & PRI_MASK;
    if (priority > 15u) {
        priority = 15u;
    }
    /* Teto so sobe: pedir menos que o atual nao pode abrir a secao critica para ISRs que ja estavam barradas. */
    if (priority > prev) {
        INTC_CPR = priority;
        msync();                                         /* RM 10.5.5.2 */
        isync();
    }
    return prev;
}

void e83_intc_restore_priority(uint32_t previous)
{
    msync();                                             /* acessos ao recurso terminam antes de baixar */
    INTC_CPR = previous & PRI_MASK;
}
