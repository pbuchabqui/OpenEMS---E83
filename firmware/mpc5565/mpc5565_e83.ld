/* MPC5565 (GM ACDelco E83), boot pela Flash interna em Book E. NAO executado em chip.
   Mapa: Flash 0x0000_0000, 2 MB; SRAM 0x4000_0000, 80 KB (MPC5565 RM Rev. 1.0; errata e1538: 80 KB, nao 64).
   O shadow row (0x00FF_FC00..) fica fora: ele guarda a palavra de censura e a senha do boot serial. */
ENTRY(_start)

MEMORY
{
    /* Os ultimos 64 B da Flash ficam fora do codigo. No e200z7 isso cobre a pre-busca alem do fim; no e200z6 o
       alcance da pre-busca nao foi conferido, e a reserva e o lado seguro. */
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 2M - 64
    RAM   (rwx) : ORIGIN = 0x40000000, LENGTH = 80K
}

_stack_size = 8K;
_stack_top = ORIGIN(RAM) + LENGTH(RAM);     /* 0x4001_4000 */

SECTIONS
{
    /* RCHW no inicio do bloco 0 (RM Tabela 4-9); o vetor de reset e a palavra seguinte (Tabela 4-4). */
    .rchw 0x00000000 : { KEEP(*(.rchw)) } > FLASH

    .vectors ALIGN(4096) : { KEEP(*(.vectors)) } > FLASH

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
        /* Tabela de ISRs do INTC primeiro: a .data comeca em 0x4000_0000, entao o alinhamento de 2 KB do VTBA nao
           custa nada. Copiada pelo crt0 com as entradas em e83_trap; o intc.c troca as entradas. */
        . = ALIGN(2048);
        KEEP(*(.isr_table_ram))
        /* .ramfunc: codigo que nao pode rodar da Flash (escrita do FLASH_BIUCR, RM 13.3.2.8). Copiado pelo crt0
           junto com a .data; a SRAM do BAM e executavel. */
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

    /* Secoes que o ld do alvo powerpc-linux cria sozinho (PLT/IPLT, stubs de desvio longo, relocacoes dinamicas).
       Num firmware estatico sem PIC elas tem de ficar vazias; os ASSERT abaixo barram o contrario. */
    .glink     : { *(.glink) }     > FLASH
    .iplt      : { *(.iplt) }      > FLASH
    .branch_lt : { *(.branch_lt) } > FLASH
    .rela.dyn  : { *(.rela.iplt) *(.rela.*) } > FLASH
    ASSERT(SIZEOF(.glink) == 0 && SIZEOF(.iplt) == 0 && SIZEOF(.branch_lt) == 0 && SIZEOF(.rela.dyn) == 0,
           "secoes de PLT/stub/relocacao dinamica nao vazias: build com PIC ou desvio fora de alcance?")

    /* IVPR so tem os 16 bits altos: todos os vetores tem de estar nos mesmos 64 KB. */
    ASSERT((e83_vectors >> 16) == ((e83_vectors_end - 1) >> 16), "vetores atravessam uma fronteira de 64 KB")
    ASSERT((e83_isr_table & 0x7FF) == 0, "tabela do INTC fora do alinhamento de 2 KB")
    ASSERT(e83_isr_table >= ORIGIN(RAM) && e83_isr_table_end <= ORIGIN(RAM) + LENGTH(RAM),
           "tabela do INTC fora da SRAM (o intc.c escreve nela)")
    ASSERT(_ebss <= _stack_top - _stack_size, "RAM: .data+.bss invadem a pilha")
    /* .PPC.EMB.apuinfo: nota do GCC/as sobre APUs usadas (isel etc.); metadado, nao vai para a Flash. */
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gnu*) *(.PPC.EMB.apuinfo) }
}
