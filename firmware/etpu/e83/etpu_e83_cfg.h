/*
 * etpu_e83_cfg.h - Base de tempo, roda fonica e canais do eTPU_A da E83 (so macros; C e C++).
 *
 * Fonte unica para o etpu_init.c (configuracao das funcoes) e para o adaptador do OpenEMS
 * (firmware/openems_port/), que converte tempo e angulo com estes mesmos valores.
 */
#ifndef ETPU_E83_CFG_H
#define ETPU_E83_CFG_H

/* O clock vem do FMPLL (firmware/mpc5565/clock.h): o build reprova se os dois divergirem. */
#include "clock.h"

/* ============================================================================
 * 1. Base de tempo e conversoes
 *    [eTPU1] TCR1 = f_sys / 2 / TCR1P. TCR1CS_DIV1 so existe no eTPU2.
 *    A 80 MHz com prescaler 1: TCR1 = 40 MHz (25 ns/tick). O contador de 24 bits
 *    da a volta em 0,42 s: o maior tempo programavel (timeout, dwell) e bem menor.
 *    Se mudar o clock (112/132 MHz), mude SYS_FREQ_HZ e confira os limites.
 * ========================================================================== */
#define SYS_FREQ_HZ           80000000UL
E83_STATIC_ASSERT(SYS_FREQ_HZ == (E83_FSYS_HZ), "SYS_FREQ_HZ do eTPU difere de E83_FSYS_HZ do FMPLL (clock.h)");
#define TCR1_PRESCALER        1UL
#define TCR1_FREQ_HZ          (SYS_FREQ_HZ / 2UL / TCR1_PRESCALER)

#define USEC2TCR1(x)          ((uint32_t)((uint64_t)TCR1_FREQ_HZ * (uint64_t)(x) / 1000000ULL))
#define MSEC2TCR1(x)          ((uint32_t)((uint64_t)TCR1_FREQ_HZ * (uint64_t)(x) / 1000ULL))
#define UFRACT24(x)           ((uint32_t)((x) * 0xFFFFFF))

/* Razoes das janelas do CRANK (fracao do periodo de referencia). Fonte unica para o etpu_init.c e para o modelo
   de partida (openems_port/test_crank_windows.cpp), que documenta a escolha. */
#define CRANK_GAP_RATIO                 0.6
#define CRANK_WIN_RATIO_NORMAL          0.3
#define CRANK_WIN_RATIO_ACROSS_GAP      0.9
#define CRANK_WIN_RATIO_AFTER_GAP       0.4
#define CRANK_WIN_RATIO_AFTER_TIMEOUT   0.5

#define TEETH_TILL_GAP        58
#define TEETH_IN_GAP          2
/* e644 (MISSCNT / antiga 2477): com TEETH_IN_GAP==2 (60-2) a condicao tipica da errata
 * (escritas nao-nulas sequenciais de MISSCNT em dentes fisicos) nao se aplica. Se mudar
 * a roda, rever a imagem eTPU e ERRATA_2477. Validar na bancada 1 volta de TCR2 por volta. */
#define TEETH_PER_CYCLE       120                                      /* 720 graus */
#define TCR2_TICKS_PER_TOOTH  100
#define TCR2_TICKS_PER_CYCLE  (TEETH_PER_CYCLE * TCR2_TICKS_PER_TOOTH)  /* 12000 = 720 graus */
/* Angulo em graus -> ticks de TCR2 (0,06 grau/tick). Aceita negativo (int24 nos campos relativos). */
#define DEG2TCR2(x)           ((int32_t)((x) * TCR2_TICKS_PER_CYCLE / 720))

/* PMS de compressao de cada cilindro, ordem 1-3-4-2 (igual ao demo). Cilindro k aqui = cilindro k-1 do
   OpenEMS (engine_config.h: kFiringOrder {0,2,3,1}, cyl_tdc_deg = posicao x 180). */
#define TDC1_DEG    0
#define TDC3_DEG  180
#define TDC4_DEG  360
#define TDC2_DEG  540

/* ============================================================================
 * 2. Canais do eTPU_A
 *    Restricoes de hardware, verificadas em tempo de compilacao no etpu_init.c:
 *     - CRANK no canal 0: unico com a logica de angulo (EAC) no eTPU1 (RM 17.1).
 *     - KNOCK em 26..31: unicos roteaveis ao eQADC (RM Tabela 6-132, SIU_ETISR).
 *       30 -> CFIFO0 (TSEL0 = 0b01). O canal TEM pino fisico: confira o que o pad
 *       aciona na E83 antes de ligar um PWM de 50 % nele.
 *    Os demais sao provisorios ate a matriz de continuidade (Fase 1.4).
 * ========================================================================== */
#define ETPU_CH_CRANK     0
#define ETPU_CH_CAM       1

#define ETPU_CH_FUEL_1    2
#define ETPU_CH_FUEL_2    3
#define ETPU_CH_FUEL_3    4
#define ETPU_CH_FUEL_4    5

#define ETPU_CH_SPARK_1   6
#define ETPU_CH_SPARK_2   7
#define ETPU_CH_SPARK_3   8
#define ETPU_CH_SPARK_4   9

#define ETPU_CH_KNOCK     30

/* Fonte do INTC do canal n do eTPU_A: 68 + n (RM do MPC5565, Tabela 10-9: 68 = ETPU_CISR_A[CIS0],
   69 = CIS1, ..., 82 = CIS14). */
#define ETPU_A_INTC_SOURCE(ch)  (68u + (unsigned)(ch))

#endif /* ETPU_E83_CFG_H */
