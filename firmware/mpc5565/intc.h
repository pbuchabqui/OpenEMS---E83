/* INTC do MPC5565 (GM ACDelco E83) em modo vetor por software. NAO executado em chip.
 * Fonte: MPC5565 RM Rev. 1.0, cap. 10 (RM).
 *
 * O crt0 deixa o INTC em modo vetor por software (MCR = 0), CPR = 0 e o VTBA apontando para e83_isr_table, que
 * fica na SRAM com todas as entradas em e83_trap. Todas as PSRn saem do reset em 0: prioridade 0 nunca passa do
 * CPR (que mascara "a mesma ou menor"), entao uma fonte so interrompe depois de e83_intc_install().
 */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define E83_INTC_VECTORS   232u    /* 0-7 software, 8-231 periferico (RM 10.3.1.6) */
#define E83_INTC_SW_COUNT  8u

typedef void (*e83_isr_t)(void);

enum {
    E83_INTC_OK = 0,
    E83_INTC_ERR_ARG = -1,         /* vetor >= 232, prioridade fora de 1-15 ou handler nulo */
};

/* Registra o handler do vetor e grava a prioridade (1 = mais baixa, 15 = mais alta) na INTC_PSRn.
 * Ordem: entrada da tabela, msync, PSRn. O RM 10.3.1.6 proibe mudar a PRIn com o pedido daquela fonte ativo:
 * chame ANTES de ligar a interrupcao no periferico (ou com ela desligada la). O handler e uma funcao C comum,
 * chamada pelo e83_external_isr do crt0 com o contexto volatil salvo; ele tem de limpar o flag do periferico. */
int32_t e83_intc_install(uint32_t vector, e83_isr_t isr, uint32_t priority);

/* Pedidos por software 0-7 (INTC_SSCIRn: SET = 0x02, CLR = 0x01, RM Tabela 10-7). Vetor = n. */
void e83_intc_sw_raise(uint32_t n);
void e83_intc_sw_clear(uint32_t n);

/* Teto de prioridade (RM 10.5.5): sobe o CPR para proteger um recurso compartilhado com ISRs de prioridade
 * <= priority e devolve o valor anterior, que vai para e83_intc_restore_priority(). So sobe: se priority for
 * menor ou igual ao CPR atual, nada muda (e o retorno continua sendo o atual). Acima de 15 vale 15. Com as
 * barreiras do RM 10.5.5.2 (msync + isync depois de subir; msync antes de baixar). Com 15 serve tambem ao
 * contorno da errata e1031 (CINV/CLFC da cache abortados por interrupcao externa mesmo com MSR[EE] = 0). */
uint32_t e83_intc_raise_priority(uint32_t priority);
void e83_intc_restore_priority(uint32_t previous);

/* MSR[EE]. O crt0 sai com EE = 0; o main liga depois de configurar clock, INTC e base de tempo. */
static inline void e83_irq_enable(void) { __asm__ volatile("wrteei 1" ::: "memory"); }
/* Desliga e devolve o MSR anterior para e83_irq_restore(). */
static inline uint32_t e83_irq_save(void)
{
    uint32_t msr;
    __asm__ volatile("mfmsr %0\n\twrteei 0" : "=r"(msr) : : "memory");
    return msr;
}
static inline void e83_irq_restore(uint32_t msr) { __asm__ volatile("wrtee %0" : : "r"(msr) : "memory"); }

#ifdef __cplusplus
}
#endif
