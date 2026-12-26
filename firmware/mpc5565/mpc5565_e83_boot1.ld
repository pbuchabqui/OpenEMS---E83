/* MPC5565 (GM ACDelco E83), estagio 1 do bootloader de 2 estagios (bootloader.h), boot pela Flash interna em
   Book E. NAO executado em chip. Mora inteiro em L0 (16 KB) - o mesmo bloco que o mpc5565_e83.ld do estagio 2
   so usa para o RCHW. Gravado uma vez por BAM/JTAG/I-O-Terminal (docs/bancada.md); dali em diante, atualiza o
   estagio 2 por CAN (boot_proto.h) sem precisar de ferramenta externa de novo. */
ENTRY(_start)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 16K
    RAM   (rwx) : ORIGIN = 0x40000000, LENGTH = 80K
}

_stack_size = 2K;   /* estagio 1 e so o loop de comando: bem menos pilha que o app (8K, mpc5565_e83.ld) */
_stack_top = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    /* RCHW no inicio de L0 (RM Tabela 4-9); o vetor de reset e a palavra seguinte (Tabela 4-4). Mesma secao
       .rchw do crt0.S do estagio 2 - so que aqui ela E o unico RCHW real da Flash inteira: o estagio 2 nunca
       tem o seu proprio (so o ponteiro em E83_STAGE2_ENTRY_PTR_ADDR, boot_entry.h). */
    .rchw 0x00000000 : { KEEP(*(.rchw)) } > FLASH

    . = 0x00000004;
    .vectors ALIGN(16) : { KEEP(*(.vectors)) } > FLASH

    .text ALIGN(16) :
    {
        KEEP(*(.text.boot))
        *(.text.trap)
        *(.text .text.*)
        . = ALIGN(16);
    } > FLASH

    .rodata ALIGN(16) :
    {
        *(.rodata .rodata.* .sdata2 .sdata2.*)
        . = ALIGN(16);
    } > FLASH

    .init_array ALIGN(4) :
    {
        __init_array_start = .;
        KEEP(*(.init_array))
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        __init_array_end = .;
    } > FLASH

    _sidata = LOADADDR(.data);

    .data : ALIGN(8)
    {
        _sdata = .;
        . = ALIGN(2048);
        KEEP(*(.isr_table_ram))
        . = ALIGN(4);
        _sramfunc = .;
        KEEP(*(.ramfunc .ramfunc.*))
        _eramfunc = .;
        *(.data .data.* .sdata .sdata.*)
        . = ALIGN(8);
        _edata = .;
    } > RAM AT > FLASH

    .bss (NOLOAD) : ALIGN(8)
    {
        _sbss = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(8);
        _ebss = .;
    } > RAM

    .glink     : { *(.glink) }     > FLASH
    .iplt      : { *(.iplt) }      > FLASH
    .branch_lt : { *(.branch_lt) } > FLASH
    .rela.dyn  : { *(.rela.iplt) *(.rela.*) } > FLASH
    ASSERT(SIZEOF(.glink) == 0 && SIZEOF(.iplt) == 0 && SIZEOF(.branch_lt) == 0 && SIZEOF(.rela.dyn) == 0,
           "secoes de PLT/stub/relocacao dinamica nao vazias: build com PIC ou desvio fora de alcance?")

    ASSERT((e83_vectors >> 16) == ((e83_vectors_end - 1) >> 16), "vetores atravessam uma fronteira de 64 KB")
    ASSERT((e83_isr_table & 0x7FF) == 0, "tabela do INTC fora do alinhamento de 2 KB")
    ASSERT(e83_isr_table >= ORIGIN(RAM) && e83_isr_table_end <= ORIGIN(RAM) + LENGTH(RAM),
           "tabela do INTC fora da SRAM")
    ASSERT(_ebss <= _stack_top - _stack_size, "RAM: .data+.bss invadem a pilha")
    ASSERT(SIZEOF(.rchw) <= 16, ".rchw maior que o RCHW + vetor de reset")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gnu*) *(.PPC.EMB.apuinfo) }
}
