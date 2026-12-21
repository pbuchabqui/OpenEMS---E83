/* FLASH_BIUCR do MPC5565 (GM ACDelco E83): wait states e prefetch da Flash. NAO executado em chip.
 * Fonte: MPC5565 RM Rev. 1.0, 13.3.2.8 e Tabelas 13-13/13-14.
 *
 * O registrador "must not be written while executing from flash" (RM 13.3.2.8). Por isso a escrita roda numa
 * funcao na secao .ramfunc, que o linker poe na .data (VMA na SRAM, LMA na Flash) e o crt0 copia junto. A SRAM
 * da TLB do BAM e cache-inhibited e executavel (o proprio boot serial do BAM executa codigo baixado nela).
 */
#pragma once
#include <stdint.h>
#include "clock.h"

/* Linha da Tabela 13-14 pela frequencia maxima de operacao (APC, RWSC, WWSC). */
#if (E83_FSYS_HZ) <= 82000000u
#define E83_BIU_APC  1u
#define E83_BIU_RWSC 1u
#define E83_BIU_WWSC 1u
#elif (E83_FSYS_HZ) <= 102000000u
#define E83_BIU_APC  1u
#define E83_BIU_RWSC 2u
#define E83_BIU_WWSC 1u
#elif (E83_FSYS_HZ) <= 132000000u
#define E83_BIU_APC  2u
#define E83_BIU_RWSC 3u
#define E83_BIU_WWSC 1u
#else
#error "E83_FSYS_HZ acima de 132 MHz: sem linha na Tabela 13-14"
#endif

/* Campos do FLASH_BIUCR (RM Fig. 13-12; bit n = 1 << (31 - n)) */
#define BIUCR_M0PFE      (1u << 16)                  /* bit 15: prefetch disparado pelo nucleo */
#define BIUCR_APC(x)     ((uint32_t)(x) << 13)       /* bits 16-18 */
#define BIUCR_WWSC(x)    ((uint32_t)(x) << 11)       /* bits 19-20 */
#define BIUCR_RWSC(x)    ((uint32_t)(x) << 8)        /* bits 21-23 */
#define BIUCR_DPFEN(x)   ((uint32_t)(x) << 6)        /* bits 24-25 */
#define BIUCR_IPFEN(x)   ((uint32_t)(x) << 4)        /* bits 26-27 */
#define BIUCR_PFLIM(x)   ((uint32_t)(x) << 1)        /* bits 28-30 */
#define BIUCR_BFEN       (1u << 0)                   /* bit 31 */

/* Passo 1: wait states da frequencia final e buffers de linha ligados, prefetch ainda desligado (RM Tabela 13-13,
 * nota do BFEN: desligar o prefetch antes de ligar/desligar os buffers). */
#define E83_BIUCR_STEP1 (BIUCR_APC(E83_BIU_APC) | BIUCR_WWSC(E83_BIU_WWSC) | BIUCR_RWSC(E83_BIU_RWSC) | BIUCR_BFEN)
/* Passo 2: prefetch so para o nucleo, disparado so por leitura em rajada (DPFEN = IPFEN = 01), ate 2 linhas
 * (PFLIM = 010). A Tabela 13-14 tambem aceita o maximo (11/11/110); o conservador fica ate medir. */
#define E83_BIUCR_STEP2 (E83_BIUCR_STEP1 | BIUCR_M0PFE | BIUCR_DPFEN(1u) | BIUCR_IPFEN(1u) | BIUCR_PFLIM(2u))

/* Ajusta o FLASH_BIUCR para E83_FSYS_HZ. Chamar DEPOIS de e83_clock_init() ter travado o PLL (para descer o
 * clock, a ordem e a inversa: wait states do reset primeiro). Desliga MSR[EE] durante a troca, porque uma
 * interrupcao executaria da Flash no meio dela, e restaura o estado anterior. */
#ifdef __cplusplus
extern "C" {
#endif
void e83_flash_biu_init(void);
/* Liga (on != 0) ou desliga o prefetch da BIU, mantendo os buffers de linha e os wait states. O RM (nota do BFEN,
 * 13.4.1.10) pede o prefetch desligado ao comecar uma gravacao ou apagamento, que invalida os buffers; a NVM
 * (flash_nvm.c) desliga antes e religa depois. So depois de e83_flash_biu_init. */
void e83_flash_biu_prefetch(int on);
#ifdef __cplusplus
}
#endif
