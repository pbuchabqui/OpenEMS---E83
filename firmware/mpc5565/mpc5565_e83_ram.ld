/* MPC5565: imagem de bancada carregada na SRAM pelo boot serial do BAM. NAO executada em chip.
   Nada vai para a Flash. O BAM escreve a imagem a partir do endereco de carga e salta para ele, entao _start tem de
   ser a primeira palavra. Montar o crt0.S com -DE83_RAM_BOOT. */
ENTRY(_start)

MEMORY
{
    RAM (rwx) : ORIGIN = 0x40000000, LENGTH = 80K
}

_stack_size = 8K;
_stack_top = ORIGIN(RAM) + LENGTH(RAM);

/* Teto da imagem carregada. O BAM liga o watchdog e so o renova depois da senha; com o host esperando o eco de cada
   byte, o prazo comporta cerca de 32 KB, qualquer que seja o cristal, sem contar o atraso do
   adaptador USB (o tools/bam_load.py mede e recusa se nao couber). Metade disso, por folga. Tambem fica longe do
   limite de fim de SRAM da errata e1722. */
_load_max = 16K;

SECTIONS
{
    . = ORIGIN(RAM);
    .boot : { KEEP(*(.text.boot)) } > RAM
    .vectors ALIGN(16) : { KEEP(*(.vectors)) } > RAM
    .text ALIGN(16) : { *(.text.trap) *(.text .text.*) } > RAM
    .rodata ALIGN(16) : { *(.rodata .rodata.* .sdata2 .sdata2.*) } > RAM
    .init_array ALIGN(4) :
    {
        __init_array_start = .;
        KEEP(*(.init_array))
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        __init_array_end = .;
    } > RAM

    /* .data fica onde o BAM a escreveu (LMA = VMA): a copia do crt0 e de cada palavra sobre ela mesma. O fim e
       preenchido ate um multiplo de 128, o passo do laco de ECC. */
    .data ALIGN(8) :
    {
        _sdata = .;
        . = ALIGN(2048);
        KEEP(*(.isr_table_ram))
        *(.ramfunc .ramfunc.*)
        *(.data .data.* .sdata .sdata.*)
        . = ALIGN(8);
        _edata = .;
        . = ALIGN(128);
        __image_end = .;
    } > RAM
    _sidata = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(8)
    {
        _sbss = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(8);
        _ebss = .;
    } > RAM

    .glink     : { *(.glink) }     > RAM
    .iplt      : { *(.iplt) }      > RAM
    .branch_lt : { *(.branch_lt) } > RAM
    .rela.dyn  : { *(.rela.iplt) *(.rela.*) } > RAM
    ASSERT(SIZEOF(.glink) == 0 && SIZEOF(.iplt) == 0 && SIZEOF(.branch_lt) == 0 && SIZEOF(.rela.dyn) == 0,
           "secoes de PLT/stub/relocacao dinamica nao vazias")

    __ecc_start = __image_end;
    __ecc_end = ORIGIN(RAM) + LENGTH(RAM);

    ASSERT(_start == ORIGIN(RAM), "_start fora do endereco de carga (o BAM salta para ele)")
    ASSERT(__ecc_start % 128 == 0, "fim da imagem fora de multiplo de 128")
    ASSERT(__image_end - ORIGIN(RAM) <= _load_max, "imagem maior que o teto de carga")
    ASSERT((e83_vectors >> 16) == ((e83_vectors_end - 1) >> 16), "vetores atravessam 64 KB")
    ASSERT((e83_isr_table & 0x7FF) == 0, "tabela do INTC fora do alinhamento de 2 KB")
    ASSERT(_ebss <= _stack_top - _stack_size, "RAM: imagem + .bss invadem a pilha")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gnu*) *(.PPC.EMB.apuinfo) }
}
