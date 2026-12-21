/* Constantes do crt0.S do MPC5565 (GM ACDelco E83). Macros porque o montador nao le C.
 * Fontes: MPC5565 Reference Manual Rev. 1.0 (RM) e e200z6 PowerPC Core Reference Manual Rev. 0 (CORE). */
#pragma once

/* RCHW (RM Fig. 4-3, Tabela 4-8): bits 0-4 reservados (0), WTE = 0, PS0 = 0, VLE = 0 (Book E), BOOTID = 0x5A.
 * NAO usar o 0x085A do MPC5674F: o bit 4 (SWT la) e reservado aqui. */
#define RCHW_VALUE         0x005A

/* BUCSR (CORE Fig. 2-39): so BBFI (bit 54 = 0x200, invalida o BTB) e BPEN (bit 63 = 0x1). 55-62 reservados.
 * Boot: invalida e deixa o BTB desligado; ligar BPEN e decisao posterior (sem errata do z6 que obrigue). */
#define BUCSR_INIT         0x200
#define HID0_TBEN          0x4000          /* HID0[TBEN], bit 49 (CORE Fig. 2-37) */
#define MSR_EE             0x8000
#define MSR_ME             0x1000

/* TSR (CORE Fig. 2-25, SPR 336, w1c): DIS = bit 36 = 0x0800_0000. Metade alta para o lis do crt0; o timebase.c
 * confere contra o numero de bit. */
#define TSR_DIS_H          0x0800

#define INTC_BASE_H        0xFFF4          /* INTC 0xFFF4_8000 (RM Tabela 10-3) */
#define INTC_VECTORS       232             /* RM 10.x: 231 utilizaveis + 1 reservado, total 232 */

/* SIU_SRCR = SIU 0xC3F9_0000 + 0x10 (RM 4.3.1.2, Tabela 4-3): SSR = bit 0 (reset de sistema por software);
 * CRE = bit 16 (reset no checkstop, ligado no POR) e mantido em 1 na mesma escrita. */
#define SIU_BASE_H         0xC3F9
#define SIU_SRCR_OFF       0x10
#define SIU_SRCR_SSR_H     0x8000          /* 0x8000_0000 */
#define SIU_SRCR_CRE_L     0x8000          /* 0x0000_8000 */

#define SRAM_BASE_H        0x4000         /* SRAM 0x4000_0000, 80 KB (RM; errata e1538) */
#define SRAM_ECC_ITERS     640             /* 80 KB / 128 B (stmw r0 = 32 GPRs = 128 B) */

#ifdef __ASSEMBLER__
    .macro LOAD_INTC reg
    lis     \reg, INTC_BASE_H
    ori     \reg, \reg, 0x8000
    .endm
#endif
