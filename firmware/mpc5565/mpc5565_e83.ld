/* MPC5565 (GM ACDelco E83), boot pela Flash interna em Book E. NAO executado em chip.
   Mapa: Flash 0x0000_0000, 2 MB; SRAM 0x4000_0000, 80 KB (MPC5565 RM Rev. 1.0; errata e1538: 80 KB, nao 64).
   O shadow row (0x00FF_FC00..) fica fora: ele guarda a palavra de censura e a senha do boot serial. */
ENTRY(_start)

/* Mapa da Flash (RM Tabela 13-3) e por que o codigo comeca no M0 (ver nvm_layout.h):
     L0  0x0000_0000 16 KB  part. 1  so o RCHW + vetor de reset (o BAM le o RCHW no inicio de L0)
     L1-L3 0x0000_4000..0x0001_FFFF  part. 1  livres
     L4  0x0002_0000 64 KB  part. 2  NVM, bloco A  } 100 mil ciclos (DS Tabela 15); a particao 2 nao tem codigo,
     L5  0x0003_0000 64 KB  part. 2  NVM, bloco B  } entao gravar/apagar nela nao trava a busca (RWW, RM 13.4.2.2)
     M0.. 0x0004_0000..0x001F_FFFF   part. 3-9  4 B: ponteiro p/ _start (bootloader); resto: codigo, vetores, constantes */
MEMORY
{
    BOOT  (rx)  : ORIGIN = 0x00000000, LENGTH = 16K
    /* Os ultimos 64 B da Flash ficam fora do codigo. No e200z7 isso cobre a pre-busca alem do fim; no e200z6 o
       alcance da pre-busca nao foi conferido, e a reserva e o lado seguro. */
    FLASH (rx)  : ORIGIN = 0x00040000, LENGTH = 2M - 0x40000 - 64
    RAM   (rwx) : ORIGIN = 0x40000000, LENGTH = 80K
}

/* Blocos da NVM (nvm_layout.h confere os mesmos valores). */
e83_nvm_block_a = 0x00020000;
e83_nvm_block_b = 0x00030000;
e83_nvm_block_size = 64K;

_stack_size = 8K;
_stack_top = ORIGIN(RAM) + LENGTH(RAM);     /* 0x4001_4000 */

SECTIONS
{
    /* RCHW no inicio do bloco 0 (RM Tabela 4-9); o vetor de reset e a palavra seguinte (Tabela 4-4). */
    .rchw 0x00000000 : { KEEP(*(.rchw)) } > BOOT

    /* Ponteiro para o _start real, no primeiro endereco de M0 (fixo, igual para qualquer build deste app):
       o bootloader de 2 estagios (boot_proto.h) le so este endereco para saltar, sem depender do tamanho dos
       vetores/.text mudar de build para build. Mesma ideia do RCHW, um nivel acima. Sem bootloader (gravacao
       direta via BAM/JTAG), este valor fica ali sem uso - nao atrapalha o boot normal. */
    .stage2hdr 0x00040000 : { LONG(_start) } > FLASH

    . = ORIGIN(FLASH) + 4;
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
    /* Nada de codigo nem constante nas particoes 1-2 alem do RCHW: gravar a NVM (particao 2) com a busca na
       mesma particao travaria a CPU. */
    ASSERT(ADDR(.vectors) >= 0x00040000 && ADDR(.text) >= 0x00040000, "codigo abaixo do M0 (particoes da NVM)")
    ASSERT(SIZEOF(.rchw) <= 16, ".rchw maior que o RCHW + vetor de reset")
    ASSERT(ADDR(.stage2hdr) == 0x00040000 && SIZEOF(.stage2hdr) == 4, "ponteiro do estagio 2 fora do inicio de M0")
    /* .PPC.EMB.apuinfo: nota do GCC/as sobre APUs usadas (isel etc.); metadado, nao vai para a Flash. */
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gnu*) *(.PPC.EMB.apuinfo) }
}
