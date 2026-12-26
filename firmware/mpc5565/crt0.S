/*
 * crt0 do MPC5565 (GM ACDelco E83) em Book E classico. GNU as (powerpc-linux-gnu, -mcpu=8548 -Wa,-mregnames).
 * Adaptado de src/hal/mpc5674/boot.S do OpenEMS (porting GPEC2A, MPC5674F) e conferido contra o
 * MPC5565 Reference Manual Rev. 1.0 (RM) e o e200z6 PowerPC Core Reference Manual Rev. 0 (CORE).
 * NAO executado em chip: a verificacao e estatica (firmware/mpc5565/check.sh).
 *
 * -DE83_RAM_BOOT: variante de bancada carregada na SRAM pelo boot serial do BAM (mpc5565_e83_ram.ld). Sem RCHW, e a
 * ECC e inicializada so DEPOIS da imagem (o BAM ja a escreveu em doublewords; limpar a SRAM inteira apagaria o
 * proprio programa).
 *
 * Sem a macro, so o boot pela Flash interna (BOOTCFG = 00). O BAM le o RCHW no inicio do bloco 0 e salta para o endereco
 * gravado na palavra seguinte (RM Tabela 4-4), com a TLB padrao ja montada em Book E porque RCHW[VLE] = 0
 * (Bridge B I/G, Flash, EBI, SRAM I, Bridge A I/G). Esta sequencia NAO reescreve a TLB.
 *
 * Fica para o C (HAL), de proposito:
 *   - FMPLL: depende do cristal da E83, ainda nao medido.
 *   - FLASH_BIUCR: nao pode ser escrito executando da Flash (RM 13.3.2.8); precisa de rotina copiada para a SRAM.
 *   - Cache: nao e ligada aqui.
 *   - MSR[EE]: o crt0 liga so o MSR[ME]. O main configura clock, INTC e base de tempo e so entao chama
 *     e83_irq_enable() (intc.h); assim o FMPLL sobe com as interrupcoes desligadas, como o clock.h pede.
 *
 * Diferencas para o boot.S do MPC5674F:
 *   - RCHW 0x005A (sem o bit SWT, reservado no MPC5565); sem servico de SWT (o modulo nao existe; o watchdog do
 *     ECSM fica no reset, RM 8.2.1.1). Com WTE = 0 o watchdog do nucleo tambem fica desligado.
 *   - BUCSR = 0x200 (so BBFI/BPEN existem no z6, CORE Fig. 2-39).
 *   - MCSR: no CORE Rev. 0 o registrador e R/W, sem w1c documentado. Le e regrava o valor lido (limpa se for w1c)
 *     e depois grava 0 (limpa se for R/W). Nunca grava 1 nos bits (no R/W isso ligaria os sindromes).
 *   - IVOR32-34 so (nao ha IVOR35 no z6: mtspr num SPR inexistente da excecao de instrucao ilegal, CORE 2.16.1).
 *   - IVOR9 nao e gravado: a interrupcao nao existe no z6 (CORE, nota 4 da tabela de SPRs) e o manual nao diz se
 *     o SPR 409 existe.
 *   - ECC: 80 KB, 640 x stmw r0 (128 B), sem servico de watchdog no meio.
 *   - INTC com 232 vetores; a tabela de ISRs fica na SRAM (inicio da .data, copiada daqui com todas as entradas
 *     em e83_trap) para que a HAL registre handlers em tempo de execucao (intc.c).
 *   - Decrementer (IVOR10) com handler proprio: limpa TSR[DIS] e chama e83_tick_isr (timebase.c).
 */
#include "boot_defs.h"

#ifndef E83_RAM_BOOT
    .section .rchw, "a"
    .globl  e83_rchw
e83_rchw:
    .short  RCHW_VALUE              /* RM Fig. 4-3: WTE=0, PS0=0, VLE=0, BOOTID=0x5A */
    .short  0
    .long   _start                  /* RM Tabela 4-4: vetor de reset na palavra seguinte ao RCHW */
#endif

    .section .text.boot, "ax"
    .globl  _start
    .type   _start, @function
_start:
    /* 0. Marca de entrada do bootloader de 2 estagios (boot_entry.h): guarda r3 ANTES de qualquer instrucao
          mexer nele. So gravada na variavel de verdade depois do passo 7 (zero da .bss), senao o proprio zero
          apagaria. Sem bootloader (boot direto por BAM/JTAG), r3 aqui e so o que sobrou no banco de
          registradores - nao definido pelo RM, ver o risco residual documentado em boot_entry.h. */
    mr      r14, r3

    /* 1. MSR = 0: EE, CE, ME, DE e SPE desligados. */
    li      r0, 0
    mtmsr   r0
    isync

    /* 2. BTB invalidado e desligado antes de qualquer desvio previsto. */
    li      r3, BUCSR_INIT
    mtspr   1013, r3                /* BUCSR */
    isync

    /* 3. MCSR limpo sem nunca gravar 1 num bit que estava em 0 (ver cabecalho). */
    mfspr   r3, 572
    mtspr   572, r3
    li      r3, 0
    mtspr   572, r3
    isync

    /* 4. TLB: mantida do BAM. Nada a fazer. */

    /* 5. ECC da SRAM (RM; AN5200): escritas de 64 bits em toda a SRAM antes de qualquer leitura. stmw r0 grava os
          32 GPRs (128 B = 16 escritas de 64 bits alinhadas). A pilha so e usada depois. */
#ifdef E83_RAM_BOOT
    /* Do fim da imagem (multiplo de 128, o linker garante) ao fim da SRAM. */
    lis     r11, __ecc_start@ha
    addi    r11, r11, __ecc_start@l
    lis     r12, __ecc_end@ha
    addi    r12, r12, __ecc_end@l
    subf    r12, r11, r12
    srwi    r12, r12, 7
#else
    lis     r11, SRAM_BASE_H
    li      r12, SRAM_ECC_ITERS
#endif
    mtctr   r12
1:  stmw    r0, 0(r11)
    addi    r11, r11, 128
    bdnz    1b
    msync
    isync

    /* 6. Pilha, r2 e r13 (-msdata=none: nenhum acesso por r2/r13; ficam em 0). */
    lis     r1, _stack_top@ha
    addi    r1, r1, _stack_top@l
    subi    r1, r1, 16              /* _stack_top e o fim da SRAM: o primeiro quadro fica 16 B abaixo */
    li      r0, 0
    stw     r0, 0(r1)               /* back chain */
    mr      r2, r0
    mr      r13, r0

    /* 7. .data da Flash para a SRAM (palavras; o linker alinha as bordas em 8) e zera .bss. */
    lis     r3, _sidata@ha
    addi    r3, r3, _sidata@l
    lis     r4, _sdata@ha
    addi    r4, r4, _sdata@l
    lis     r5, _edata@ha
    addi    r5, r5, _edata@l
    cmplw   r4, r5
    bge     4f
3:  lwz     r6, 0(r3)
    stw     r6, 0(r4)
    addi    r3, r3, 4
    addi    r4, r4, 4
    cmplw   r4, r5
    blt     3b
4:  lis     r4, _sbss@ha
    addi    r4, r4, _sbss@l
    lis     r5, _ebss@ha
    addi    r5, r5, _ebss@l
    li      r6, 0
    cmplw   r4, r5
    bge     6f
5:  stw     r6, 0(r4)
    addi    r4, r4, 4
    cmplw   r4, r5
    blt     5b
6:
    /* 7b. So agora grava a marca do passo 0 (boot_entry.h): antes, o zero da .bss acima teria apagado. */
    lis     r4, e83_boot_entry_reason@ha
    addi    r4, r4, e83_boot_entry_reason@l
    stw     r14, 0(r4)

    /* 8. Vetores: IVPR[32-47] || IVORn[48-59] || 0000 (CORE 1.x/5.x). O linker garante que todos os vetores
          ficam nos mesmos 64 KB de e83_vectors. */
    lis     r3, e83_vectors@h
    mtspr   63, r3                  /* IVPR */
    .macro  SET_IVOR spr, label
    lis     r3, \label@h
    ori     r3, r3, \label@l
    andi.   r3, r3, 0xFFF0
    mtspr   \spr, r3
    .endm
    SET_IVOR 400, e83_vec_critical      /* IVOR0 */
    SET_IVOR 401, e83_vec_machine_check /* IVOR1 */
    SET_IVOR 402, e83_vec_dsi           /* IVOR2 */
    SET_IVOR 403, e83_vec_isi           /* IVOR3 */
    SET_IVOR 404, e83_vec_external      /* IVOR4 */
    SET_IVOR 405, e83_vec_alignment     /* IVOR5 */
    SET_IVOR 406, e83_vec_program       /* IVOR6 */
    SET_IVOR 407, e83_vec_fpu           /* IVOR7: FP indisponivel (o z6 nao tem FPU Book E) */
    SET_IVOR 408, e83_vec_syscall       /* IVOR8 */
                                        /* IVOR9: nao gravado (ver cabecalho) */
    SET_IVOR 410, e83_vec_decrementer   /* IVOR10 */
    SET_IVOR 411, e83_vec_fit           /* IVOR11 */
    SET_IVOR 412, e83_vec_watchdog      /* IVOR12 */
    SET_IVOR 413, e83_vec_dtlb          /* IVOR13 */
    SET_IVOR 414, e83_vec_itlb          /* IVOR14 */
    SET_IVOR 415, e83_vec_debug         /* IVOR15 */
    SET_IVOR 528, e83_vec_spe           /* IVOR32: SPE indisponivel */
    SET_IVOR 529, e83_vec_efp_data      /* IVOR33 */
    SET_IVOR 530, e83_vec_efp_round     /* IVOR34 */
    isync

    /* 9. INTC em modo vetor por software (HVEN = 0, VTES = 0), CPR = 0 (reset = 15, tudo mascarado),
          IACKR = base da tabela de ISRs (RM 10.3.1; VTBA = bits 0-20, alinhamento de 2 KB). Nenhuma fonte
          configurada: PSRn ficam em 0. A Bridge B do BAM e guarded, como o RM pede para o INTC. */
    LOAD_INTC r4
    li      r3, 0
    stw     r3, 0(r4)               /* INTC_MCR */
    stw     r3, 8(r4)               /* INTC_CPR */
    lis     r3, e83_isr_table@h
    ori     r3, r3, e83_isr_table@l
    stw     r3, 0x10(r4)            /* INTC_IACKR: VTBA */
    msync
    isync

    /* 10. Base de tempo: TBEN desligado, TBL/TBU = 0, depois liga (HID0[SEL_TBCLK] = 0: clock do sistema). */
    mfspr   r3, 1008
    li      r4, HID0_TBEN
    andc    r3, r3, r4
    mtspr   1008, r3
    isync
    li      r3, 0
    mtspr   284, r3                 /* TBL (escrita) */
    mtspr   285, r3                 /* TBU (escrita) */
    mfspr   r3, 1008
    ori     r3, r3, HID0_TBEN
    mtspr   1008, r3
    isync

    /* 11. Construtores estaticos (C++; vazio em C). */
    lis     r3, __init_array_start@ha
    addi    r3, r3, __init_array_start@l
    lis     r4, __init_array_end@ha
    addi    r4, r4, __init_array_end@l
    cmplw   r3, r4
    bge     8f
7:  lwz     r5, 0(r3)
    mtctr   r5
    stw     r3, -8(r1)              /* r3 e r4 sobrevivem a chamada: guardados na pilha */
    stw     r4, -4(r1)
    subi    r1, r1, 16
    bctrl
    addi    r1, r1, 16
    lwz     r3, -8(r1)
    lwz     r4, -4(r1)
    addi    r3, r3, 4
    cmplw   r3, r4
    blt     7b
8:
    /* 12. MCSR de novo, logo antes de ligar o machine check; depois MSR[ME] e main. MSR[EE] fica desligado ate
           o main chamar e83_irq_enable() (ver cabecalho). */
    mfspr   r3, 572
    mtspr   572, r3
    li      r3, 0
    mtspr   572, r3
    isync
    mfmsr   r3
    ori     r3, r3, MSR_ME
    mtmsr   r3
    isync
    bl      main
    b       e83_trap                /* main nao retorna; se voltar, reset por software */
    .size   _start, . - _start

/* ---------------------------------------------------------------------------------------------------------
 * Vetores. 16 bytes por entrada (IVORn em multiplos de 16). Todos, menos a externa e o decrementer, vao para
 * e83_trap (reset por software; ver abaixo). A externa trata o INTC em modo vetor por software: le o IACKR, chama
 * o handler da tabela, msync, escreve o EOIR. O decrementer e excecao do nucleo, nao fonte do INTC: nao le o
 * IACKR nem escreve o EOIR (isso desempilharia a prioridade do INTC). Sem aninhamento: o hardware limpa MSR[EE]
 * na entrada das duas.
 * ------------------------------------------------------------------------------------------------------ */
    .section .vectors, "ax"
    .balign 16
    .globl  e83_vectors
e83_vectors:
    .macro  VEC name
    .globl  \name
    .balign 16
\name:
    b       e83_trap
    .endm
    VEC e83_vec_critical
    VEC e83_vec_machine_check
    .balign 16
    .globl  e83_vec_dsi
e83_vec_dsi:
    b       e83_dsi_isr
    VEC e83_vec_isi
    .balign 16
    .globl  e83_vec_external
e83_vec_external:
    b       e83_external_isr
    VEC e83_vec_alignment
    VEC e83_vec_program
    VEC e83_vec_fpu
    VEC e83_vec_syscall
    .balign 16
    .globl  e83_vec_decrementer
e83_vec_decrementer:
    b       e83_dec_isr
    VEC e83_vec_fit
    VEC e83_vec_watchdog
    VEC e83_vec_dtlb
    VEC e83_vec_itlb
    VEC e83_vec_debug
    VEC e83_vec_spe
    VEC e83_vec_efp_data
    VEC e83_vec_efp_round
    .globl  e83_vectors_end
e83_vectors_end:

/* Trap: excecao sem handler ou fonte do INTC sem ISR. Com WTE = 0 nao ha watchdog do nucleo para tirar o chip
 * de um laco, e um eTPU ja em andamento continuaria disparando com os ultimos parametros. Por isso o padrao e
 * reset de sistema por software (SIU_SRCR[SSR]), que devolve todas as saidas ao estado de reset. Para depurar
 * com JTAG (parar no trap e ler SRR0/SRR1/ESR/MCSR), monte com -DE83_TRAP_HANG. */
    .section .text.trap, "ax"
    .globl  e83_trap
e83_trap:
#ifdef E83_TRAP_HANG
    b       e83_trap
#else
    lis     r3, SIU_BASE_H
    lis     r4, SIU_SRCR_SSR_H
    ori     r4, r4, SIU_SRCR_CRE_L
    stw     r4, SIU_SRCR_OFF(r3)
    msync
1:  b       1b                      /* o reset chega em poucos ciclos */
#endif

/* DSI (IVOR2) da leitura protegida da NVM (flash_nvm.c). Com MSR[EE] = 1, um erro de ECC nao corrigivel numa
 * leitura de dados vira DSI preciso: SRR0 = a instrucao de load, ESR[XTE] (adendo do RM Rev. 2; CORE Tabela 5-10).
 * Se SRR0 for o lwz de e83_nvm_safe_copy, pula a instrucao e liga r6 (o flag de erro da rotina); qualquer outro
 * DSI vai para o e83_trap. Usa SPRG0-2 como rascunho (nada mais usa). r6 so e tocado depois da comparacao. */
    .section .text.trap, "ax"
    .globl  e83_dsi_isr
    .type   e83_dsi_isr, @function
e83_dsi_isr:
    mtspr   272, r3                 /* SPRG0 */
    mtspr   273, r4                 /* SPRG1 */
    mfcr    r4
    mtspr   274, r4                 /* SPRG2 = CR */
    mfspr   r3, 26                  /* SRR0 */
    lis     r4, e83_nvm_safe_ld@ha
    addi    r4, r4, e83_nvm_safe_ld@l
    cmplw   r3, r4
    bne     1f
    addi    r3, r3, 4
    mtspr   26, r3                  /* retoma na instrucao seguinte ao lwz */
    mfspr   r4, 274
    mtcrf   0xFF, r4
    mfspr   r4, 273
    mfspr   r3, 272
    li      r6, 1
    rfi
1:  b       e83_trap

/* uint32_t e83_nvm_safe_copy(const volatile uint32_t *src, uint32_t *dst, uint32_t nwords): copia nwords (>= 1)
 * palavras; devolve 0, ou 1 se alguma leitura deu DSI (a palavra copiada fica indefinida). Chamar com MSR[EE] = 1:
 * com EE = 0 o erro vira machine check, impreciso, e o e83_trap reinicia. */
    .section .text, "ax"
    .globl  e83_nvm_safe_copy
    .type   e83_nvm_safe_copy, @function
e83_nvm_safe_copy:
    li      r6, 0
    mtctr   r5
2:
    .globl  e83_nvm_safe_ld
e83_nvm_safe_ld:
    lwz     r7, 0(r3)
    stw     r7, 0(r4)
    addi    r3, r3, 4
    addi    r4, r4, 4
    bdnz    2b
    mr      r3, r6
    blr
    .size   e83_nvm_safe_copy, . - e83_nvm_safe_copy

/* Frame de 80 B: r0, r3-r12, cr, lr, ctr, xer, srr0, srr1 (SysV: r3-r12 volateis). Sem SPE no build
 * (-msoft-float, MSR[SPE] = 0), entao a metade alta dos GPRs nao precisa ser salva. 80 e multiplo de 16: a pilha
 * segue alinhada para o C, e a palavra 4(r1) fica livre para o LR que o handler em C salva. */
    .macro  ISR_SAVE
    stwu    r1, -80(r1)
    stw     r0, 8(r1)
    stw     r3, 12(r1)
    stw     r4, 16(r1)
    stw     r5, 20(r1)
    stw     r6, 24(r1)
    stw     r7, 28(r1)
    stw     r8, 32(r1)
    stw     r9, 36(r1)
    stw     r10, 40(r1)
    stw     r11, 44(r1)
    stw     r12, 48(r1)
    mfcr    r0
    stw     r0, 52(r1)
    mflr    r0
    stw     r0, 56(r1)
    mfctr   r0
    stw     r0, 60(r1)
    mfxer   r0
    stw     r0, 64(r1)
    mfspr   r0, 26                  /* SRR0 */
    stw     r0, 68(r1)
    mfspr   r0, 27                  /* SRR1 */
    stw     r0, 72(r1)
    .endm
    .macro  ISR_RESTORE
    lwz     r0, 72(r1)
    mtspr   27, r0
    lwz     r0, 68(r1)
    mtspr   26, r0
    lwz     r0, 64(r1)
    mtxer   r0
    lwz     r0, 60(r1)
    mtctr   r0
    lwz     r0, 56(r1)
    mtlr    r0
    lwz     r0, 52(r1)
    mtcrf   0xFF, r0
    lwz     r0, 8(r1)
    lwz     r3, 12(r1)
    lwz     r4, 16(r1)
    lwz     r5, 20(r1)
    lwz     r6, 24(r1)
    lwz     r7, 28(r1)
    lwz     r8, 32(r1)
    lwz     r9, 36(r1)
    lwz     r10, 40(r1)
    lwz     r11, 44(r1)
    lwz     r12, 48(r1)
    addi    r1, r1, 80
    .endm

    .globl  e83_external_isr
    .type   e83_external_isr, @function
e83_external_isr:
    ISR_SAVE
    LOAD_INTC r3
    lwz     r4, 0x10(r3)            /* INTC_IACKR: reconhece e devolve o endereco da entrada da tabela */
    lwz     r4, 0(r4)               /* endereco do handler */
    mtctr   r4
    bctrl
    LOAD_INTC r3
    msync                           /* escrita que limpa a fonte termina antes do EOIR */
    li      r4, 0
    stw     r4, 0x18(r3)            /* INTC_EOIR */
    ISR_RESTORE
    rfi
    .size   e83_external_isr, . - e83_external_isr

/* Decrementer (IVOR10). TSR[DIS] e limpo ANTES do handler: se o handler passar de um periodo, o proximo evento
 * fica pendente em vez de se perder. e83_tick_isr e fraco aqui (so blr); o timebase.c traz o forte. */
    .globl  e83_dec_isr
    .type   e83_dec_isr, @function
e83_dec_isr:
    ISR_SAVE
    lis     r3, TSR_DIS_H
    mtspr   336, r3                 /* TSR: w1c, so o DIS */
    bl      e83_tick_isr
    ISR_RESTORE
    rfi
    .size   e83_dec_isr, . - e83_dec_isr

    .weak   e83_tick_isr
    .type   e83_tick_isr, @function
e83_tick_isr:
    blr
    .size   e83_tick_isr, . - e83_tick_isr

    /* Tabela de ISRs do INTC (232 palavras, alinhada em 2 KB porque o VTBA tem 21 bits). Fica na SRAM: o linker
       a poe no inicio da .data, e o crt0 copia a imagem da Flash com todas as entradas em e83_trap (uma fonte sem
       handler reinicia o chip). e83_intc_install() (intc.c) troca a entrada. */
    .section .isr_table_ram, "aw"
    .balign 2048
    .globl  e83_isr_table
e83_isr_table:
    .rept   INTC_VECTORS
    .long   e83_trap
    .endr
    .globl  e83_isr_table_end
e83_isr_table_end:

    .section .note.GNU-stack, "", @progbits
