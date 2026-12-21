/* Driver do FlexCAN para o contrato can0_* do OpenEMS (hal/can.h) na E83. NAO executado em chip.
 *
 * Fontes: MPC5565 RM Rev. 1.0, cap. 21 (FlexCAN2) e 6.3.1.45/46 (SIU_PCR83/84); errata MPC5565ACE.
 *
 * CAN 2.0B classico a 500 kbps, como o driver do STM32. Sem FIFO no FlexCAN2: a recepcao usa a fila por MBs
 * (MCR[MBFEN], RM 21.4.3.2) em MB0..31, todas com mascara zero (aceita qualquer ID, como o STM32), lida por
 * polling e ordenada pelo time stamp. Um unico MB de transmissao (MB32): can0_tx recusa enquanto ele esta
 * pendente. Bus-off: recuperacao automatica desligada (CR[BOFFREC]); quem pede e o can0_recover().
 *
 * Perdas: so o codigo OVERRUN e contado (um por leitura). Quadros perdidos no SMB com um MB travado nao tem
 * indicacao no chip (RM 21.4.4.3); o driver so trava um MB por vez e libera antes de voltar.
 *
 * Errata: e3407 nao se aplica (nenhum MB com codigo de resposta remota); e1557 so com oscilador fora de
 * tolerancia; e1964 e do FlexCAN C, que o driver recusa em compilacao.
 */
#pragma once
#include <stdint.h>

/* [BANCADA] Portao dos pads: 1 depois de confirmar, na placa, que o transceptor CAN esta em CNTXA/CNRXA (PCR83/84).
 * Com 0 o driver nao toca em registrador nenhum: tx e rx devolvem false e o init conta uma falha. */
#ifndef E83_CAN_PADS_VERIFIED
#define E83_CAN_PADS_VERIFIED 0
#endif
/* Modulo e pads (padrao FlexCAN A). FlexCAN B: 0xFFFC4000, PCR 85 e 86. */
#ifndef E83_CAN_BASE
#define E83_CAN_BASE 0xFFFC0000u
#define E83_CAN_PCR_TX 83u
#define E83_CAN_PCR_RX 84u
#endif

/* O main chama antes do can0_init: sem o FMPLL travado o bit timing esta errado e o driver nao sai de freeze. */
extern "C" void e83_can_clock_ok(int ok) noexcept;

#ifdef E83_HOST_TEST
uint32_t e83_test_can_rd(uint32_t addr);
void e83_test_can_wr(uint32_t addr, uint32_t v);
void e83_test_can_wr16(uint32_t addr, uint16_t v);
#endif
