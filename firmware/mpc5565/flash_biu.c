/* FLASH_BIUCR do MPC5565 (GM ACDelco E83). Ver flash_biu.h. NAO executado em chip. */
#include "flash_biu.h"

void e83_flash_biucr_write_ram(volatile uint32_t *biucr, uint32_t step1, uint32_t step2)
    __attribute__((section(".ramfunc"), noinline, used));

/* Roda da SRAM (.ramfunc). So usa registradores e os argumentos: nenhuma leitura da Flash (nem .rodata) e
 * nenhuma chamada para fora enquanto o BIUCR muda. O endereco do registrador vem em r3 para nao depender de
 * constante na Flash. */
void e83_flash_biucr_write_ram(volatile uint32_t *biucr, uint32_t step1, uint32_t step2)
{
    __asm__ volatile("msync\n\tisync" ::: "memory");
    *biucr = step1;                                  /* RM: so escrita de 32 bits */
    __asm__ volatile("msync\n\tisync" ::: "memory");
    *biucr = step2;
    __asm__ volatile("msync\n\tisync" ::: "memory");
}

#define FLASH_BIUCR_ADDR 0xC3F8801Cu                 /* Flash 0xC3F8_8000 + 0x1C (RM 13.3.2.8) */

void e83_flash_biu_init(void)
{
    uint32_t msr;
    __asm__ volatile("mfmsr %0" : "=r"(msr));
    __asm__ volatile("wrteei 0" ::: "memory");
    /* A Flash (0x0000_0000) e a SRAM (0x4000_0000) ficam a mais de 32 MB: um bl nao alcanca, e o ld do alvo
       powerpc-linux nao aceita __attribute__((longcall)) num executavel estatico (bss-plt). O ponteiro volatile
       obriga a chamada indireta (lis/addi do endereco absoluto, mtctr, bctrl). */
    void (*volatile ram_write)(volatile uint32_t *, uint32_t, uint32_t) = e83_flash_biucr_write_ram;
    /* A copia da funcao para a SRAM (crt0, com stw) tem de estar completa antes de buscar instrucoes dela. */
    __asm__ volatile("msync\n\tisync" ::: "memory");
    ram_write((volatile uint32_t *)FLASH_BIUCR_ADDR, E83_BIUCR_STEP1, E83_BIUCR_STEP2);
    if (msr & 0x8000u) {                             /* MSR[EE] */
        __asm__ volatile("wrteei 1" ::: "memory");
    }
}

void e83_flash_biu_prefetch(int on)
{
    uint32_t msr;
    __asm__ volatile("mfmsr %0" : "=r"(msr));
    __asm__ volatile("wrteei 0" ::: "memory");
    void (*volatile ram_write)(volatile uint32_t *, uint32_t, uint32_t) = e83_flash_biucr_write_ram;
    __asm__ volatile("msync\n\tisync" ::: "memory");
    ram_write((volatile uint32_t *)FLASH_BIUCR_ADDR, E83_BIUCR_STEP1, on ? E83_BIUCR_STEP2 : E83_BIUCR_STEP1);
    if (msr & 0x8000u) {
        __asm__ volatile("wrteei 1" ::: "memory");
    }
}
