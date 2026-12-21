/* Onde fica a NVM na Flash do MPC5565 (GM ACDelco E83) e por que. Header puro (C e C++), sem acesso a registrador.
 * Fontes: MPC5565 RM Rev. 1.0, 13.3.2 (FLASH_MCR, LMLR, SLMLR, LMSR), 13.4.2.2-13.4.2.4 (RWW, gravacao,
 * apagamento) e Tabela 13-3 (particoes); MPC5565 Data Sheet Rev. 3, Tabela 14 (tempos) e Tabela 15 (ciclos);
 * adendo do RM Rev. 2 (erro de ECC nao corrigivel na leitura -> IVOR1/IVOR2).
 *
 * Decisao: dois blocos de 64 KB do espaco baixo, L4 (A) e L5 (B), formando um log de registros com troca A/B.
 *   - Ciclos: 16/48/64 KB aguentam 100 mil ciclos; os de 128 KB so 1000 garantidos (DS Tabela 15). Por isso nao
 *     o espaco alto, que dispensaria mexer no linker.
 *   - RWW (RM 13.4.2.2): durante gravar/apagar so outras particoes podem ser lidas. L4 e L5 formam a particao 2;
 *     o codigo foi para o M0 (0x0004_0000) e L0 so guarda o RCHW (o linker confere). Logo a CPU busca e le
 *     constantes normalmente com a NVM ocupada; so a propria NVM (blocos A e B) fica ilegivel ate o fim.
 *   - Tamanho: as paginas de calibracao do OpenEMS somam ~3,3 KB (a maior tem 800 B) e o setor adaptativo
 *     ~0,7 KB. O contrato do STM32 (13 setores de 8 KB, trailer em 8160) nao se aplica: aqui cada gravacao e um
 *     registro anexado (so programa, nunca reprograma um doubleword), e a compactacao copia o ultimo registro de
 *     cada id para o outro bloco antes de apagar o antigo.
 *   - Tempos (DS Tabela 14): doubleword 10 us tipico, 500 us max; apagar 64 KB 415 ms tipico, 5 s max. O
 *     apagamento passa da janela do watchdog em marcha (0,84 s): tem de ser maquina de estados nao bloqueante,
 *     ou dar kick (nvm_burn_service_hook) enquanto espera. Nao contar com a janela longa do boot. O flush
 *     adaptativo do OpenEMS so roda com o motor parado.
 *   - Torn write: uma queda de energia no meio de uma gravacao deixa doublewords com ECC invalido. Ler um deles
 *     gera IVOR1 com MSR[EE]=0 (o crt0 liga ME antes do main) ou IVOR2 com EE=1 (adendo do RM Rev. 2); os dois
 *     hoje vao para o e83_trap (reset), e sem leitura protegida o boot seguinte entraria em laco de reset.
 *     O IVOR1 do e200z6 e impreciso (CSRR0 "best effort", DEAR inalterado: CORE Tabela 5-9), entao nao da para
 *     retomar. O IVOR2 e preciso (SRR0 = a instrucao de load, ESR[XTE]: CORE Tabela 5-10). A leitura protegida
 *     roda com EE=1, e o tratador do IVOR2 so pula a instrucao se SRR0 estiver dentro da rotina de leitura da NVM
 *     (o resto vai para o e83_trap).
 *   - Ler um doubleword apagado da 0xFF sem erro de ECC: o fim do log depende disso. O RM nao diz isso com
 *     todas as letras [nao verificado no RM]; e o que a emulacao de EEPROM da NXP para MPC55xx pressupoe.
 *     Confirmar na bancada.
 *   - BAM: ele procura o RCHW no inicio de cada um dos seis blocos do espaco baixo (RM Tabela 4-10), comecando
 *     por L0. O cabecalho do bloco da NVM nunca tem 0x5A no byte 1 (E83_NVM_BLOCK_MAGIC), para nao parecer RCHW.
 */
#pragma once
#include <stdint.h>

#define E83_FLASH_BASE        0x00000000u
#define E83_FLASH_REG_BASE    0xC3F88000u      /* RM 13.2 */
#define E83_FLASH_CODE_BASE   0x00040000u      /* M0: inicio do codigo (linker) */

#define E83_NVM_BLOCK_A       0x00020000u      /* L4 */
#define E83_NVM_BLOCK_B       0x00030000u      /* L5 */
#define E83_NVM_BLOCK_SIZE    0x00010000u      /* 64 KB */
#define E83_NVM_LSEL_A        (1u << 4)        /* LMSR[LSEL]/LMLR[LLOCK]: LLOCK0 = bloco em array base + 0 */
#define E83_NVM_LSEL_B        (1u << 5)
#define E83_NVM_DW            8u               /* doubleword: menor unidade de programa (ECC de 64 bits) */
#define E83_NVM_PAGE          32u              /* ate 4 doublewords por sequencia de programa (RM 13.4.2.3) */

/* Cabecalho de bloco: 'E83N' como palavra big-endian -> bytes 45 38 33 4E; byte 1 = 0x38, nunca 0x5A. */
#define E83_NVM_BLOCK_MAGIC   0x4538334Eu

/* Senhas de destrava (RM Tabelas 13-7 e 13-9). */
#define E83_FLASH_LMLR_PASSWORD  0xA1A11111u
#define E83_FLASH_SLMLR_PASSWORD 0xC3C33333u

#ifdef __cplusplus
#define E83_NVM_SA static_assert
#else
#define E83_NVM_SA _Static_assert
#endif
E83_NVM_SA(E83_NVM_BLOCK_B == E83_NVM_BLOCK_A + E83_NVM_BLOCK_SIZE, "A e B contiguos");
E83_NVM_SA(E83_NVM_BLOCK_A == 0x00020000u && E83_NVM_BLOCK_B == 0x00030000u, "L4/L5 da RM Tabela 13-3");
E83_NVM_SA(E83_NVM_BLOCK_B + E83_NVM_BLOCK_SIZE == E83_FLASH_CODE_BASE, "NVM termina onde o codigo comeca (M0)");
E83_NVM_SA(((E83_NVM_BLOCK_MAGIC >> 16) & 0xFFu) != 0x5Au, "cabecalho do bloco pareceria um RCHW para o BAM");
E83_NVM_SA((E83_NVM_BLOCK_SIZE % E83_NVM_PAGE) == 0u, "bloco em paginas inteiras");
