/* Watchdog do nucleo e200z6 do MPC5565 (GM ACDelco E83). NAO executado em chip.
 * Fontes: e200z6 PowerPC Core Reference Manual Rev. 0 (CORE), 2.9.1-2.9.2 (TCR, TSR, Tabela 2-16) e MPC5565 RM
 * Rev. 1.0, 4.4.2.3.5 (reset por watchdog -> SIU_RSR[WDRS]). O MPC5565 nao tem outro watchdog (o SWT e do MPC5674F).
 *
 * Funcionamento (Book E): o watchdog observa um bit do TB, escolhido por TCR[WPEXT||WP] = N (0..63); cada transicao
 * 0 -> 1 desse bit e um "estouro", a cada P = 2^(64-N) ciclos do TB. Depois de um kick (TSR[ENW] = TSR[WIS] = 0):
 *   1o estouro: liga ENW;  2o estouro: liga WIS (interrupcao so com TCR[WIE], aqui desligado);  3o estouro: reset
 *   (TCR[WRC] = 0b10 -> p_resetout_b -> SIU_RSR[WDRS] = 1, TSR[WRS] = 0b10).
 * Logo o reset vem entre 2P e 3P depois do ultimo kick, NAO em P. Os periodos abaixo ja contam isso.
 *
 * O TB conta no clock do sistema (crt0: HID0[SEL_TBCLK] = 0). Com o FMPLL travado em 80 MHz:
 *   N = 36: P = 2^28 = 3,36 s -> reset entre 6,7 e 10,1 s  (boot: init do OpenEMS, como os 10 s do IWDG no STM32)
 *   N = 39: P = 2^25 = 0,42 s -> reset entre 0,84 e 1,26 s (marcha: como os 0,8 s do IWDG no STM32)
 * Sem o FMPLL (clock do reset, 1,5 x cristal) os periodos ficam mais longos na mesma proporcao: continua seguro.
 *
 * TCR[WRC] so pode ser escrito uma vez por reset (CORE Tabela 2-15): depois de e83_wdt_start() o watchdog nao
 * desliga mais. O periodo (WP/WPEXT) pode mudar a qualquer momento: e83_wdt_set_period() da kick antes e depois,
 * porque trocar o bit observado pode produzir uma transicao 0 -> 1 espuria.
 *
 * Regra: kick so do laco principal e do init. NUNCA do e83_tick_hook nem de outra ISR: o tick continua rodando com
 * o laco travado e o kick ali anularia o watchdog (o link_openems.sh confere).
 *
 * Bancada: uma parada no JTAG nao congela o TB (a menos que DBCR0[FT] esteja ligado), entao a placa reinicia
 * parada no depurador. Apagar um bloco da Flash leva ate 5 s (64 KB) ou 7,5 s (128 KB), mais que as duas janelas:
 * a NVM tem de apagar sem bloquear o laco, ou dar kick enquanto espera (nvm_layout.h).
 */
#pragma once
#include <stdint.h>
#include "clock.h"

#ifdef __cplusplus
extern "C" {
#endif

#define E83_WDT_N_BOOT 36u   /* bit do TB observado no boot */
#define E83_WDT_N_RUN  39u   /* bit do TB observado em marcha */

/* Campos do TCR para o bit N (numeracao 32-63 do CORE: bit n = 1 << (63 - n)). Puro, testavel no host. */
#define E83_TCR_WP_SHIFT    30u                     /* WP, bits 32-33 */
#define E83_TCR_WPEXT_SHIFT 17u                     /* WPEXT, bits 43-46 */
#define E83_TCR_WP_MASK     (0x3u << E83_TCR_WP_SHIFT)
#define E83_TCR_WPEXT_MASK  (0xFu << E83_TCR_WPEXT_SHIFT)
#define E83_TCR_WRC_RESET   0x20000000u             /* WRC = 0b10, bits 34-35 */
#define E83_TCR_WIE         0x08000000u             /* bit 36 */
#define E83_TSR_ENW         0x80000000u             /* bit 32, w1c */
#define E83_TSR_WIS         0x40000000u             /* bit 33, w1c */
#define E83_TSR_WRS_SHIFT   28u                     /* WRS, bits 34-35 */

static inline uint32_t e83_tcr_wp_fields(uint32_t n)
{
    return ((n & 0x3u) << E83_TCR_WP_SHIFT) | (((n >> 2) & 0xFu) << E83_TCR_WPEXT_SHIFT);
}

/* Ciclos do TB entre dois estouros (P) para o bit N. */
#define E83_WDT_PERIOD_CYCLES(n) (1ull << (64u - (n)))

/* Liga o watchdog com reset (WRC = 0b10), observando o bit N do TB, e da o primeiro kick. Chamar depois de
 * e83_timebase_init() (que preserva WP e WRC). Uma vez ligado, nao desliga ate o proximo reset. */
void e83_wdt_start(uint32_t n);

/* Troca o bit observado (periodo), com kick antes e depois. */
void e83_wdt_set_period(uint32_t n);

/* Kick: TSR <- ENW | WIS (mascara w1c; nao mexe em DIS nem em WRS). */
void e83_wdt_kick(void);

#ifdef __cplusplus
}
#endif
