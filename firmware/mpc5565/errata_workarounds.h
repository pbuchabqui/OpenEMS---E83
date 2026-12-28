/* Workarounds de software para as erratas do MPC5565 (mascara REVA, MPC5565ACE).
 * Fonte: https://www.nxp.com/docs/en/errata/MPC5565ACE.pdf
 * Cruzamento com o projeto: docs/errata_mpc5565.md
 *
 * Este header e o indice do que o firmware/tools ja aplicam. Inclua-o em modulos
 * novos que toquem Flash, BAM, PLL, CAN ou eTPU para herdar as checagens em
 * tempo de compilacao. Nada aqui roda no chip sozinho.
 *
 * Convencao de status:
 *   SW     = contorno em software (este repo)
 *   HW     = exige hardware / procedimento de bancada
 *   N/A    = condicao nao ocorre com a configuracao atual
 */
#pragma once

#include "clock.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- e605: Flash program/erase minimo 25 MHz --------------------------------
 * Workaround: so liberar gravacao/apagamento depois do FMPLL travado em
 * E83_FSYS_HZ (>= 48 MHz no clock.h; alvo 80 MHz). Ver flash_nvm.c /
 * bam_flasher.c (e83_*_init(clock_ok)).
 */
#define E83_ERRATA_E605_FLASH_MIN_HZ 25000000u
E83_STATIC_ASSERT((E83_FSYS_HZ) >= E83_ERRATA_E605_FLASH_MIN_HZ,
                  "e605: E83_FSYS_HZ abaixo de 25 MHz — program/erase de Flash proibido");

/* ---- e2181: PREDIV != 0 pode falhar o lock do FMPLL -------------------------
 * Workaround: PREDIV = 0 sempre (clock.h: E83_PLL_PREDIV).
 */
E83_STATIC_ASSERT((E83_PLL_PREDIV) == 0u, "e2181: PREDIV deve ser 0 no MPC5565 REVA");

/* ---- e1111: LOLF pode setar ao mudar MFD ------------------------------------
 * Workaround: em clock.c, apos LOCK, limpar SYNSR[LOLF] (w1c) antes de LOLRE.
 */

/* ---- e1538: SRAM e 80 KB (nao 64 KB) ----------------------------------------
 * Workaround: crt0 inicializa ECC em toda a faixa (SRAM_ECC_ITERS em boot_defs.h).
 * Endereco base 0x4000_0000, tamanho 0x14000.
 */
#define E83_SRAM_BASE        0x40000000u
#define E83_SRAM_SIZE        0x00014000u   /* 80 KB */

/* ---- e1722: BAM nao pode usar os ultimos 16 bytes da SRAM -------------------
 * Workaround: carga BAM limitada a (fim da SRAM - 16). Imagens de bancada usam
 * linker de 16 KB; tools/bam_load.py rejeita acima do teto e documenta o limite
 * absoluto de 80 KB - 16.
 */
#define E83_BAM_SRAM_TAIL_RESERVE 16u
#define E83_BAM_LOAD_MAX_ABS \
    ((E83_SRAM_SIZE) > (E83_BAM_SRAM_TAIL_RESERVE) \
         ? ((E83_SRAM_SIZE) - (E83_BAM_SRAM_TAIL_RESERVE)) \
         : 0u)

/* ---- e224: bit VLE no campo LENGTH do BAM -----------------------------------
 * Workaround: imagens Book E -> MSB do LENGTH = 0. bam_load.py forca VLE=0.
 */
#define E83_BAM_LENGTH_VLE_BIT 0x80000000u

/* ---- e2279: RXD_A deve ficar em nivel alto no boot CAN ----------------------
 * Workaround: hardware — pull-up externo ~10 kOhm em eSCI RXD_A durante boot CAN.
 * Documentado em bam_load.py e docs/bancada.md. Sem contorno so em software.
 */

/* ---- e2075: blocos de 128 KB com endurance 1.000 ciclos ---------------------
 * Workaround: NVM em L4/L5 (64 KB). Ver nvm_layout.h / flash_nvm.h.
 */

/* ---- e2424: troca de clock do FlexCAN CPI -----------------------------------
 * Workaround: can_e83.cpp so muda clock com o modulo parado.
 */

/* ---- e1964: RXIMR do CAN C precisa de CAN A em freeze -----------------------
 * Workaround: driver so aceita FlexCAN A/B em tempo de compilacao.
 */

/* ---- e1741 / e652: eQADC calibracao ----------------------------------------
 * Workaround: sample >= 64 ciclos no canal 25%; calibrar com 25% e 75% (nao 50%).
 */

/* ---- e644 (2477): eTPU MISSCNT em dentes fisicos sequenciais ----------------
 * Workaround NXP: definir ERRATA_2477 na imagem eTPU. Com roda 60-2 a condicao
 * tipica nao se aplica (so 2 dentes faltantes). Validar angulo na bancada.
 * Ver etpu_e83_cfg.h e docs/errata_mpc5565.md.
 */

/* ---- e1528: saidas podem ir a nivel alto no power-up ------------------------
 * Workaround: HW/procedimento — cargas (bicos, bobinas, reles) desconectadas
 * ate o firmware estar seguro. HAL inerte nao coloca pinos em estado seguro.
 */

/* ---- e1031: cache invalidate aborta com IRQ mascarada -----------------------
 * N/A enquanto a cache do e200z6 permanecer desligada (crt0).
 */

/* Resumo legivel para logs de build / documentacao gerada. */
#define E83_ERRATA_SW_SUMMARY \
    "e605(pll>=25MHz) e2181(PREDIV=0) e1111(LOLF clr) e1538(80KB ECC) " \
    "e1722(BAM-16B) e224(BookE) e2075(NVM 64KB) e2424(CAN clk) e1964(no CANC)"

#ifdef __cplusplus
}
#endif
