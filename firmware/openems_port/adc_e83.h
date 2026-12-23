/* ADC do OpenEMS (hal/adc.h) sobre o eQADC do MPC5565. NAO executado em chip.
 * Fontes: MPC5565 RM Rev. 1.0, cap. 18; erratas em docs/errata_mpc5565.md.
 *
 * Sem eDMA e sem interrupcao: quatro pares CFIFO/RFIFO (1 a 4) de ate 4 comandos cada, um ADC por par. Cada dente
 * colhe a varredura anterior e dispara a proxima. O CFIFO0 fica livre para o knock.
 * HOJE so vale a varredura de 10 ms: o adaptador do eTPU ainda nao chama sensors_on_tooth, entao
 * adc_trigger_on_tooth nunca roda (e o OpenEMS nao atualiza MAP nem TPS). Quando rodar, a amostra sai logo depois
 * do dente; no STM32 sai no meio do periodo.
 *
 * [BANCADA] a matriz de pinos da E83 nao existe: os numeros AN abaixo sao PROVISORIOS. Com
 * E83_ADC_PINS_VERIFIED = 0 o driver nao toca no eQADC e informa falha de ADC ao OpenEMS.
 */
#pragma once
#include <stdint.h>

#ifndef E83_ADC_PINS_VERIFIED
#define E83_ADC_PINS_VERIFIED 0
#endif

#ifndef E83_AN_MAP
#define E83_AN_MAP        0
#define E83_AN_MAF_V      1
#define E83_AN_TPS        2
#define E83_AN_KNOCK      3
#define E83_AN_APP1       4
#define E83_AN_APP2       5
#define E83_AN_ETB_TPS1   6
#define E83_AN_ETB_TPS2   7
#define E83_AN_CLT        8
#define E83_AN_IAT        9
#define E83_AN_FUEL_PRESS 10
#define E83_AN_OIL_PRESS  11
#define E83_AN_VBATT      16
#endif

#ifdef E83_HOST_TEST
uint32_t e83_test_adc_rd(uint32_t addr);
void e83_test_adc_wr(uint32_t addr, uint32_t v);
void e83_test_adc_wr16(uint32_t addr, uint16_t v);
#endif
