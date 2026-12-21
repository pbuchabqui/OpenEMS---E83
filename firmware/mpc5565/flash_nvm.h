/* Driver da Flash para a NVM da E83 (blocos L4/L5, nvm_layout.h): implementa as quatro funcoes e83_nvm_port_* que
 * o log de registros (firmware/openems_port/nvm_log.h) usa. NAO executado em chip.
 *
 * Fontes: MPC5565 RM Rev. 1.0, 13.3.2.1 (FLASH_MCR), 13.3.2.2/13.3.2.4 (LMLR/SLMLR e senhas), 13.3.2.5 (LMSR),
 * 13.4.1.10 (buffers da BIU), 13.4.2.3 (programa), 13.4.2.4 (apagamento); errata e605 (nada de gravar ou apagar
 * abaixo de 25 MHz); MPC5565 Data Sheet Tabela 14 (tempos).
 *
 *   - Gravar e apagar so depois de e83_nvm_flash_init(1), chamado pelo main com o PLL travado e a BIU ajustada
 *     (e605). Sem isso, programa e apagamento recusam; a leitura funciona.
 *   - Cada operacao destrava so L4/L5 (LMLR e SLMLR, com as senhas) e trava de novo no fim; desliga o prefetch da
 *     BIU antes de comecar (RM 13.4.1.10) e religa no fim.
 *   - Programa: sincrono, ate 4 doublewords de uma pagina, com limite de tempo de 20 ms (o maximo do DS e 500 us por
 *     doubleword); estourado, aborta (EHV = 0) e falha.
 *   - Apagamento: comeca em e83_nvm_port_erase_start e termina nos polls; limite de 6 s (maximo do DS para 64 KB:
 *     5 s), estourado, aborta e falha. Nada bloqueia: o laco principal continua dando kick no watchdog.
 *   - Leitura: protegida contra erro de ECC (e83_nvm_safe_copy + e83_dsi_isr no crt0.S), com MSR[EE] = 1 durante
 *     a copia (com EE = 0 o erro vira machine check impreciso). Recusa com programa ou apagamento em curso (RWW:
 *     ler a particao em operacao da erro e liga FLASH_MCR[RWE]).
 *   - e83_nvm_port_read liga MSR[EE]: nunca chamar de dentro de secao critica nem de ISR.
 *   - O prefetch da BIU fica desligado durante o apagamento inteiro (ate 5 s): a busca de instrucoes fica mais lenta.
 *     Medir o tempo do laco nesse intervalo na bancada.
 *   - Apagamento atras do portao E83_NVM_ERASE_VERIFIED (padrao 0): sem ele o log nao compacta nem formata um bloco
 *     com conteudo, e a NVM cai nos defaults (L4/L5 com dados da GM: nada carrega, nada grava). Ligar depois dos
 *     itens 1-2 abaixo. O procedimento de gravacao do firmware deve apagar L4/L5; se nao apagar, o primeiro boot
 *     com o portao ligado apaga (compactacao com o motor parado).
 *   - Bancada, nesta ordem:
 *     1. primeiro um PROGRAMA, nunca um apagamento: um doubleword em 0x0002_0000 e a leitura de volta. Se a ordem
 *        dos bits do LLOCK/LSEL estivesse invertida (E83_NVM_LSEL_A = bit de L0), L4 continuaria travado e o
 *        resultado seria PEG = 0, sem dano. So apagar depois disso;
 *     2. ler um bloco recem-apagado: tem de dar 0xFF sem erro de ECC;
 *     3. doubleword rasgado sem tirar a energia: comecar um programa e limpar EHV antes de DONE (aborto, dados
 *        indeterminados), depois ler o endereco: ecc_faults sobe e a placa nao reinicia (exercita o e83_dsi_isr).
 *   - A cache do nucleo nao e ligada (crt0). Se um dia for, a janela da NVM tem de ficar fora dela (cache-inhibited),
 *     senao uma leitura depois de gravar pode vir da cache.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "clock.h"   /* E83_NOEXCEPT */

#ifdef __cplusplus
extern "C" {
#endif

/* clock_ok != 0: PLL travado a E83_FSYS_HZ e e83_flash_biu_init feito; libera programa e apagamento. */
void e83_nvm_flash_init(int clock_ok) E83_NOEXCEPT;

/* Mesmas declaracoes do nvm_log.h (o noexcept faz parte do tipo em C++17). */
bool e83_nvm_port_read(uint32_t off, void *dst, uint32_t len) E83_NOEXCEPT;
bool e83_nvm_port_program(uint32_t off, const void *src, uint32_t len) E83_NOEXCEPT;
bool e83_nvm_port_erase_start(uint8_t blk) E83_NOEXCEPT;
int8_t e83_nvm_port_erase_poll(void) E83_NOEXCEPT;
/* true se apagar e possivel: PLL travado e E83_NVM_ERASE_VERIFIED = 1 no build. */
bool e83_nvm_port_erase_enabled(void) E83_NOEXCEPT;

/* Diagnostico: leituras com erro de ECC, operacoes que estouraram o tempo, operacoes com PEG = 0. */
struct e83_nvm_flash_diag {
    uint32_t ecc_faults;
    uint32_t timeouts;
    uint32_t peg_failures;
};
extern volatile struct e83_nvm_flash_diag e83_nvm_flash_diag;

/* crt0.S: copia nwords (>= 1) palavras; 0 = ok, 1 = alguma leitura deu DSI. Chamar com MSR[EE] = 1. */
uint32_t e83_nvm_safe_copy(const volatile uint32_t *src, uint32_t *dst, uint32_t nwords) E83_NOEXCEPT;

#ifdef __cplusplus
}
#endif
