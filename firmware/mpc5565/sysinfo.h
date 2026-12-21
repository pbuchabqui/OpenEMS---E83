/* Identificacao do chip e causa do ultimo reset (MPC5565, GM ACDelco E83). NAO executado em chip.
 * Fontes: MPC5565 RM Rev. 1.0, 6.3.1.1 (SIU_MIDR, Fig. 6-2, Tabela 6-6), 4.3.1.1 (SIU_RSR, Tabela 4-2) e
 * 4.4.2.3.5; e200z6 CORE Rev. 0, Tabela 2-17 (TSR[WRS]).
 */
#pragma once
#include <stdint.h>
#include "clock.h"

#ifdef __cplusplus
extern "C" {
#endif

#define E83_SIU_MIDR_ADDR 0xC3F90004u
#define E83_SIU_RSR_ADDR  0xC3F9000Cu
#define E83_MIDR_PARTNUM(m) ((m) >> 16)          /* 0x5565 no MPC5565 */

/* SIU_RSR (bit n = 1 << (31 - n)). */
#define E83_RSR_PORS 0x80000000u
#define E83_RSR_ERS  0x40000000u
#define E83_RSR_LLRS 0x20000000u
#define E83_RSR_LCRS 0x10000000u
#define E83_RSR_WDRS 0x08000000u                  /* watchdog OU reset do depurador: separar pelo TSR[WRS] */
#define E83_RSR_CRS  0x04000000u
#define E83_RSR_SSRS 0x00020000u
#define E83_RSR_SERF 0x00010000u

/* chip_idcode do OpenEMS (hal/system.h): aqui devolve o SIU_MIDR cru. ATENCAO: no STM32 o comando 'i' manda o
 * DBGMCU_IDCODE, com REV_ID nos bits 31:16; na E83 os bits 31:16 sao o PARTNUM (0x5565), e a revisao da mascara
 * esta nos bits 7:0 (MASKNUM_MAJOR/MINOR). Uma ferramenta de bancada que decodifique REV_ID le errado. */
uint32_t chip_idcode(void) E83_NOEXCEPT;

/* Causa do reset, capturada uma vez por e83_reset_cause_capture() (chamar no inicio do main, antes de ligar o
 * watchdog). rsr = SIU_RSR cru; wrs = TSR[WRS] (0b10 = o watchdog reiniciou; WDRS com wrs = 0 = depurador). */
struct e83_reset_cause {
    uint32_t rsr;
    uint8_t wrs;
};
extern volatile struct e83_reset_cause e83_last_reset;
void e83_reset_cause_capture(void);

#ifdef __cplusplus
}
#endif
