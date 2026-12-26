/* Gravador de Flash de uso geral (fora do log da NVM, flash_nvm.h) para a imagem de bancada carregada pelo BAM,
 * NAO executado em chip. Serve para a GRAVACAO FINAL do firmware (etapa 2.2/3, docs/bancada.md): uma imagem
 * pequena roda na SRAM via boot serial e grava a Flash de verdade, sem JTAG.
 *
 * Reaproveita a mesma sequencia de registradores do flash_nvm.c (RM 13.4.2.3/13.4.2.4: destrava, PGM/ERS +
 * interlock + EHV, espera DONE, confere PEG, destrava), so que parametrizada pelo bit de bloco em vez de fixa
 * em L4/L5.
 *
 * O QUE JA TEM E O QUE AINDA FALTA (nao e seguranca de mais, e dado que falta medir na placa): a geometria e o
 * bit de L0-L5 e M0/M1 (bam_flasher.c) cruzam com o driver de boot serial de codigo aberto do RTEMS para a
 * mesma familia de chip (MPC5553/5554/5566/5567 - a MPC5565 nao aparece nominalmente la), e batem exatamente
 * com L4/L5 (64 KB, ja confirmados por este projeto via nvm_layout.h): e essa batida exata que da confianca
 * no resto da tabela, nao uma garantia por si so. M0 e M1 cobrem 0x0004_0000-0x0007_FFFF (256 KB), que e onde
 * o `mpc5565_e83.ld` comeca o codigo de verdade - mas so os primeiros 256 KB dele. Dali em diante (ate
 * 0x001F_FFFF, a maior parte do espaco de codigo) fica um TERCEIRO registrador (HLR, nao o LMLR/SLMLR que
 * este arquivo usa) que ainda nao foi implementado aqui — por isso esses blocos continuam recusados. Nenhum
 * numero disto foi medido na placa real; o portao (abaixo) continua desligado por padrao independente da
 * tabela. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "clock.h"   /* E83_NOEXCEPT */

#ifdef __cplusplus
extern "C" {
#endif

#define E83_FLASH_BLOCK_UNKNOWN_BIT 0xFFFFFFFFu

struct e83_flash_block {
    uint32_t addr;
    uint32_t size;
    uint32_t lock_bit;   /* E83_FLASH_BLOCK_UNKNOWN_BIT: bloco existe mas o bit nao foi confirmado - recusado */
};
extern const struct e83_flash_block e83_flash_blocks[];
extern const uint32_t e83_flash_blocks_count;

/* Portoes, como o E83_NVM_ERASE_VERIFIED do flash_nvm.c: 0 ate a bancada confirmar. Dois separados porque
 * apagar e gravar sao operacoes diferentes (mesma regra do caminho B do dump: nunca o mesmo portao). Ligar
 * E83_BAM_FLASH_WRITE_VERIFIED so depois de um PROGRAMA pequeno (nao um apagamento) confirmar o bit de um
 * bloco por LEITURA de volta, como o flash_nvm.h manda para L4/L5. */
#ifndef E83_BAM_FLASH_WRITE_VERIFIED
#define E83_BAM_FLASH_WRITE_VERIFIED 0
#endif
#ifndef E83_BAM_FLASH_ERASE_VERIFIED
#define E83_BAM_FLASH_ERASE_VERIFIED 0
#endif

/* Faixa do shadow row (plano, 1.1; mpc5565_e83.ld): nunca gravavel nem apagavel por aqui, portao ligado ou nao. */
#define E83_SHADOW_ROW_BASE 0x00FFFC00u
#define E83_SHADOW_ROW_SIZE 0x00000400u

void e83_flasher_init(int clock_ok) E83_NOEXCEPT;
bool e83_flasher_write_enabled(void) E83_NOEXCEPT;
bool e83_flasher_erase_enabled(void) E83_NOEXCEPT;

/* true se [addr, addr+len) tocar o shadow row, com ou sem estouro de uint32_t. */
bool e83_flasher_in_shadow(uint32_t addr, uint32_t len) E83_NOEXCEPT;

/* Acha o bloco de e83_flash_blocks que contem [addr, addr+len) por inteiro (sem cruzar fronteira). NULL se
 * nenhum bloco cobrir a faixa inteira. Nao confere o bit: so geometria. */
const struct e83_flash_block *e83_flasher_find_block(uint32_t addr, uint32_t len) E83_NOEXCEPT;

/* Recusa (false, sem tocar registrador) se: desligado, faixa cruzando o shadow row, nenhum bloco cobrir a
 * faixa inteira, ou o bloco tiver lock_bit desconhecido. Faixa tem de ser multipla de E83_NVM_DW e caber em
 * uma pagina (E83_NVM_PAGE, nvm_layout.h) por chamada, igual ao flash_nvm.c. */
bool e83_flasher_program(uint32_t addr, const void *src, uint32_t len) E83_NOEXCEPT;

/* Apaga o bloco inteiro de indice idx em e83_flash_blocks (nao por endereco, para nao arriscar apagar um
 * pedaco errado por conta de aritmetica). Mesmas recusas do programa, mais: bloco tem de ter lock_bit
 * conhecido e nao ser o shadow row (nunca esta na tabela, mas confere-se de novo aqui). Nao bloqueia: pollar
 * com e83_flasher_erase_poll, dando kick no watchdog enquanto espera (nvm_layout.h, apagamento ate 6 s). */
bool e83_flasher_erase_start(uint32_t idx) E83_NOEXCEPT;
int8_t e83_flasher_erase_poll(void) E83_NOEXCEPT;

/* Leitura protegida contra ECC (e83_nvm_safe_copy, flash_nvm.h): nunca de dentro de secao critica nem ISR. */
bool e83_flasher_read(uint32_t addr, void *dst, uint32_t len) E83_NOEXCEPT;

uint32_t e83_flasher_crc32(const void *data, uint32_t len, uint32_t seed) E83_NOEXCEPT;

struct e83_flasher_diag {
    uint32_t refused;       /* chamada recusada antes de tocar registrador (portao, bloco, shadow) */
    uint32_t ecc_faults;
    uint32_t timeouts;
    uint32_t peg_failures;
};
extern volatile struct e83_flasher_diag e83_flasher_diag;

#ifdef __cplusplus
}
#endif
