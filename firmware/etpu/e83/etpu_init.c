/*
 * etpu_init.c - Inicializacao do eTPU_A (1a geracao) do MPC5565 na GM ACDelco E83
 *
 * Reescrito em 2026-12-20 a partir do demo oficial AN4908
 * (MPC5674F_EngineControlDemo_CodeWarrior10.6/Sources/etpu_gct.c, M. Brejl, 2014)
 * e conferido campo a campo contra os headers AN4907 v1.2 deste diretorio.
 * O demo e para eTPU2 (MPC5674F); as diferencas para o eTPU1 estao marcadas [eTPU1].
 *
 * Imagem do microcodigo: AN4907SW/eTPU_Dev_CodeWarrior10.2.2/EngineControlSet/
 *   "ETPU configuration"/cpu/etpu_set.h  (FS_ETPU_ARCHITECTURE ETPU, 9172 B de 12288)
 *   e os etpu_*_auto.h da mesma pasta. NAO usar a pasta "ETPU2 configuration" nem o
 *   eTPU Function Selector (Set 2, API diferente).
 *
 * Funcoes usadas: CRANK (60-2), CAM, FUEL x4, SPARK x4, KNOCK x1 (gatilho do eQADC).
 * Ordem de ignicao 1-3-4-2.
 *
 * NAO TESTADO EM HARDWARE NEM COMPILADO: os canais abaixo dependem da matriz de
 * continuidade da E83 (plano, Fase 1.4).
 */

#include <stdint.h>
#include "etpu_util.h"      /* fs_etpu_init, fs_timer_start, mascaras (etpu_util 3.2) */
#include "etpu_set.h"       /* eTPU1: etpu_code[], etpu_globals[], FS_ETPU_MISC, FS_ETPU_ENTRY_TABLE */
#include "etpu_crank.h"
#include "etpu_cam.h"
#include "etpu_fuel.h"
#include "etpu_spark.h"
#include "etpu_knock.h"

/* ============================================================================
 * 0. Enderecos do eTPU no MPC5565 (RM Rev. 1.0, Tabela 1-3)
 *    Equivalente ao mpc5674f_vars.h do demo. O etpu_util.c declara estes simbolos
 *    como extern. Defina-os em UM so arquivo do projeto, que e este.
 * ============================================================================ */
struct eTPU_struct *eTPU   = (struct eTPU_struct *)0xC3FC0000; /* registradores */
uint32_t fs_etpu_code_start     = 0xC3FD0000;  /* SCM, 12 KB (0xC3FD_0000-0xC3FD_2FFF) */
uint32_t fs_etpu_data_ram_start = 0xC3FC8000;  /* SDM, 2,5 KB */
uint32_t fs_etpu_data_ram_end   = 0xC3FC89FC;  /* ultima palavra: 0xC3FC8000 + 0xA00 - 4 */
uint32_t fs_etpu_data_ram_ext   = 0xC3FCC000;  /* espelho da SDM com extensao de sinal */
uint32_t *fs_free_param;                       /* 1o parametro livre na SDM (extern no etpu_util.h) */

/* ============================================================================
 * 1. Base de tempo e conversoes
 *    [eTPU1] TCR1 = f_sys / 2 / TCR1P. TCR1CS_DIV1 so existe no eTPU2.
 *    A 80 MHz com prescaler 1: TCR1 = 40 MHz (25 ns/tick). O contador de 24 bits
 *    da a volta em 0,42 s: o maior tempo programavel (timeout, dwell) e bem menor.
 *    Se mudar o clock (112/132 MHz), mude SYS_FREQ_HZ e confira os limites.
 * ============================================================================ */
#define SYS_FREQ_HZ           80000000UL
/* O clock vem do FMPLL (firmware/mpc5565/clock.h): o build reprova se os dois divergirem. */
#include "clock.h"
_Static_assert(SYS_FREQ_HZ == (E83_FSYS_HZ), "SYS_FREQ_HZ do eTPU difere de E83_FSYS_HZ do FMPLL (clock.h)");
#define TCR1_PRESCALER        1UL
#define TCR1_FREQ_HZ          (SYS_FREQ_HZ / 2UL / TCR1_PRESCALER)

#define USEC2TCR1(x)          ((uint32_t)((uint64_t)TCR1_FREQ_HZ * (uint64_t)(x) / 1000000ULL))
#define MSEC2TCR1(x)          ((uint32_t)((uint64_t)TCR1_FREQ_HZ * (uint64_t)(x) / 1000ULL))
#define UFRACT24(x)           ((uint32_t)((x) * 0xFFFFFF))

#define TEETH_TILL_GAP        58
#define TEETH_IN_GAP          2
#define TEETH_PER_CYCLE       120                                      /* 720 graus */
#define TCR2_TICKS_PER_TOOTH  100
#define TCR2_TICKS_PER_CYCLE  (TEETH_PER_CYCLE * TCR2_TICKS_PER_TOOTH)  /* 12000 = 720 graus */
/* Angulo em graus -> ticks de TCR2 (0,06 grau/tick). Aceita negativo (int24 nos campos relativos). */
#define DEG2TCR2(x)           ((int32_t)((x) * TCR2_TICKS_PER_CYCLE / 720))

/* PMS de compressao de cada cilindro, ordem 1-3-4-2 (igual ao demo) */
#define TDC1_DEG    0
#define TDC3_DEG  180
#define TDC4_DEG  360
#define TDC2_DEG  540

/* Entry table base para o ECR (definido no etpu_gct.h do demo; nao existe no etpu_util.h 3.2) */
#ifndef FS_ETPU_ENTRY_TABLE_ADDR
#define FS_ETPU_ENTRY_TABLE_ADDR  (((FS_ETPU_ENTRY_TABLE) >> 11) & 0x1F)
#endif

/* ============================================================================
 * 2. Canais do eTPU_A
 *    Restricoes de hardware, verificadas em tempo de compilacao abaixo:
 *     - CRANK no canal 0: unico com a logica de angulo (EAC) no eTPU1 (RM 17.1).
 *     - KNOCK em 26..31: unicos roteaveis ao eQADC (RM Tabela 6-132, SIU_ETISR).
 *       30 -> CFIFO0 (TSEL0 = 0b01). O canal TEM pino fisico: confira o que o pad
 *       aciona na E83 antes de ligar um PWM de 50 % nele.
 *    Os demais sao provisorios ate a matriz de continuidade (Fase 1.4).
 * ============================================================================ */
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

#if ETPU_CH_CRANK != 0
#error "[eTPU1] CRANK com angle mode so funciona no canal 0"
#endif
#if (ETPU_CH_KNOCK < 26) || (ETPU_CH_KNOCK > 31)
#error "KNOCK precisa estar em eTPUA[26..31] para disparar o eQADC (RM Tabela 6-132)"
#endif
#ifndef E83_PINOUT_CONFIRMADO
#warning "etpu_init.c: canais de CAM/FUEL/SPARK provisorios; defina E83_PINOUT_CONFIRMADO apos a Fase 1.4"
#endif

/* 4 numeros de canal num uint32 (1 por byte), formato de link_cam/link_1..4 */
#define LINK4(a, b, c, d)  (((uint32_t)(a) << 0) | ((uint32_t)(b) << 8) | \
                            ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

/* Interrupcoes ao nucleo: CRANK (sincronismo/erros), CAM (log), KNOCK (fim de janela).
   FUEL/SPARK nao geram IRQ nesta configuracao. Sem DMA, sem output disable. */
#define ETPU_CIE_A   ((1UL << ETPU_CH_CRANK) | (1UL << ETPU_CH_CAM) | (1UL << ETPU_CH_KNOCK))
#define ETPU_DTRE_A  0x00000000UL
#define ETPU_ODIS_A  0x00000000UL
#define ETPU_OPOL_A  0x00000000UL

/* ============================================================================
 * 3. Configuracao global (struct etpu_config_t, 10 campos, nesta ordem)
 * ============================================================================ */
struct etpu_config_t my_etpu_config =
{
  /* mcr: bases de tempo paradas durante a inicializacao (GTBE = 0); MISC desligado */
  FS_ETPU_GLOBAL_TIMEBASE_DISABLE
  | FS_ETPU_MISC_DISABLE,

  /* misc */
  FS_ETPU_MISC,

  /* ecr_a: os bits baixos sao o ETB (base da tabela de entrada). Nao por prescaler aqui. */
  FS_ETPU_ENTRY_TABLE_ADDR
  | FS_ETPU_CHAN_FILTER_2SAMPLE
  | FS_ETPU_FILTER_CLOCK_DIV2
  | FS_ETPU_PRIORITY_PASSING_ENABLE
  | FS_ETPU_ENGINE_ENABLE,

  /* tbcr_a */
  FS_ETPU_TCRCLK_MODE_2SAMPLE
  | FS_ETPU_TCRCLK_INPUT_DIV2CLOCK
  | FS_ETPU_TCR1CS_DIV2                  /* [eTPU1] unica fonte: f_sys/2 */
  | FS_ETPU_TCR1CTL_DIV2
  | FS_ETPU_TCR1_PRESCALER(TCR1_PRESCALER)
  | FS_ETPU_TCR2CTL_FALL                 /* como no demo; conferir com a borda ativa do CKP */
  | FS_ETPU_TCR2_PRESCALER(1)
  | FS_ETPU_ANGLE_MODE_ENABLE,           /* [eTPU1] AM = 1, canal 0. _CH1/_CH2 sao eTPU2 */

  /* stacr_a: STAC desligado (nao ha segundo eTPU para compartilhar base de tempo) */
  0,

  /* ecr_b / tbcr_b / stacr_b: nao ha eTPU_B no MPC5565. Com MDIS_B = 1 o fs_etpu_init
     nao escreve TBCR_B/REDCR_B. */
  FS_ETPU_ENGINE_DISABLE,
  0,
  0,

  /* wdtr_a / wdtr_b: watchdog de thread, so eTPU2; o fs_etpu_init (eTPU1) nao os usa */
  0,
  0
};

/* ============================================================================
 * 4. CRANK - roda 60-2 (valores do demo AN4908, adaptados de 36-1 para 60-2)
 * ============================================================================ */
struct crank_instance_t crank_instance =
{
  ETPU_CH_CRANK,                          /* chan_num */
  FS_ETPU_PRIORITY_HIGH,                  /* priority */
  FS_ETPU_CRANK_FM0_USE_TRANS_FALLING,    /* polarity: conferir no sinal condicionado */
  TEETH_TILL_GAP,                         /* teeth_till_gap */
  TEETH_IN_GAP,                           /* teeth_in_gap (1..3) */
  TEETH_PER_CYCLE,                        /* teeth_per_cycle */
  TCR2_TICKS_PER_TOOTH,                   /* tcr2_ticks_per_tooth (1..1024) */
  0,                                      /* tcr2_ticks_per_add_tooth: sem dente adicional */
  FS_ETPU_CRANK_FM1_TOOTH_PERIODS_LOG_ON, /* log_tooth_periods */
  LINK4(ETPU_CH_CAM, ETPU_CH_CAM, ETPU_CH_CAM, ETPU_CH_CAM),              /* link_cam */
  LINK4(ETPU_CH_SPARK_1, ETPU_CH_SPARK_2, ETPU_CH_SPARK_3, ETPU_CH_SPARK_4), /* link_1 */
  LINK4(ETPU_CH_FUEL_1, ETPU_CH_FUEL_2, ETPU_CH_FUEL_3, ETPU_CH_FUEL_4),     /* link_2 */
  /* link_3/link_4: byte 0 = canal 0 = o proprio CRANK, entao bytes sem uso NAO podem ser 0.
     KNOCK recebe o aviso de stall; os bytes restantes repetem canais ja avisados. */
  LINK4(ETPU_CH_KNOCK, ETPU_CH_KNOCK, ETPU_CH_KNOCK, ETPU_CH_KNOCK),        /* link_3 */
  LINK4(ETPU_CH_CAM, ETPU_CH_CAM, ETPU_CH_CAM, ETPU_CH_CAM),                /* link_4 */
  0,                                      /* cpba: alocacao automatica (etpu_crank.c) */
  0                                       /* cpba_tooth_period_log: 120 x 4 B, automatica */
};

struct crank_config_t crank_config =
{
  TEETH_TILL_GAP + TEETH_IN_GAP, /* teeth_per_sync: 60 = 1 volta entre falhas */
  MSEC2TCR1(10),                 /* blank_time */
  5,                             /* blank_teeth */
  UFRACT24(0.6),                 /* gap_ratio: teste ABA, falha se 0,6*T_falha > T_dente */
  UFRACT24(0.2),                 /* win_ratio_normal */
  UFRACT24(0.5),                 /* win_ratio_across_gap */
  UFRACT24(0.2),                 /* win_ratio_after_gap */
  UFRACT24(0.5),                 /* win_ratio_after_timeout */
  MSEC2TCR1(50)                  /* first_tooth_timeout: ~20 rpm em 60-2 */
};

/* ============================================================================
 * 5. CAM - registra as bordas do sensor de fase. A decisao de fase (720 graus) e do
 *    nucleo: ao ver FS_ETPU_ENG_POS_FIRST_HALF_SYNC, ler o log do CAM e chamar
 *    fs_etpu_crank_set_sync() (ver demo AN4908, main.c). Isso nao esta neste arquivo.
 * ============================================================================ */
#define CAM_LOG_SIZE  8

struct cam_instance_t cam_instance =
{
  ETPU_CH_CAM,            /* chan_num */
  FS_ETPU_PRIORITY_LOW,   /* priority */
  CAM_LOG_SIZE,           /* log_size */
  0,                      /* cpba: automatica */
  0                       /* cpba_log: automatica */
};

struct cam_config_t cam_config =
{
  FS_ETPU_CAM_LOG_BOTH    /* mode: registra as duas bordas */
};

/* ============================================================================
 * 6. FUEL - injecao sequencial PFI
 *    Angulos relativos ao PMS do cilindro, positivos = ANTES do PMS (int24).
 *    Valores de partida para bancada; calibrar no motor.
 * ============================================================================ */
struct fuel_instance_t fuel_1_instance =
  { ETPU_CH_FUEL_1, FS_ETPU_PRIORITY_MIDDLE, FS_ETPU_FUEL_FM0_ACTIVE_HIGH, DEG2TCR2(TDC1_DEG), 0 };
struct fuel_instance_t fuel_2_instance =
  { ETPU_CH_FUEL_2, FS_ETPU_PRIORITY_MIDDLE, FS_ETPU_FUEL_FM0_ACTIVE_HIGH, DEG2TCR2(TDC2_DEG), 0 };
struct fuel_instance_t fuel_3_instance =
  { ETPU_CH_FUEL_3, FS_ETPU_PRIORITY_MIDDLE, FS_ETPU_FUEL_FM0_ACTIVE_HIGH, DEG2TCR2(TDC3_DEG), 0 };
struct fuel_instance_t fuel_4_instance =
  { ETPU_CH_FUEL_4, FS_ETPU_PRIORITY_MIDDLE, FS_ETPU_FUEL_FM0_ACTIVE_HIGH, DEG2TCR2(TDC4_DEG), 0 };
/* Polaridade: ACTIVE_HIGH supoe que o pino do eTPU comanda um driver low-side nao inversor.
   Confirmar na placa; o etpu_init anterior usava ACTIVE_LOW sem justificativa. */

struct fuel_config_t fuel_config =
{
  DEG2TCR2(380),      /* angle_normal_end: fim da injecao ~20 graus antes do PMS de troca
                         (valvula fechada); calibrar */
  DEG2TCR2(300),      /* angle_stop: limite mais tardio do fim da injecao */
  DEG2TCR2(30),       /* angle_offset_recalc */
  0,                  /* injection_time: 0 ate o controle calcular */
  USEC2TCR1(850),     /* compensation_time: tempo morto do injetor @ ~14 V */
  USEC2TCR1(200),     /* injection_time_minimum */
  USEC2TCR1(200),     /* off_time_minimum */
  FS_ETPU_FUEL_GENERATION_DISABLED  /* liberar com fs_etpu_fuel_config() so apos sincronismo */
};

/* ============================================================================
 * 7. SPARK - bobina individual por cilindro
 * ============================================================================ */
struct spark_instance_t spark_1_instance =
  { ETPU_CH_SPARK_1, FS_ETPU_PRIORITY_MIDDLE, FS_ETPU_SPARK_FM0_ACTIVE_HIGH, DEG2TCR2(TDC1_DEG), 0, 0 };
struct spark_instance_t spark_2_instance =
  { ETPU_CH_SPARK_2, FS_ETPU_PRIORITY_MIDDLE, FS_ETPU_SPARK_FM0_ACTIVE_HIGH, DEG2TCR2(TDC2_DEG), 0, 0 };
struct spark_instance_t spark_3_instance =
  { ETPU_CH_SPARK_3, FS_ETPU_PRIORITY_MIDDLE, FS_ETPU_SPARK_FM0_ACTIVE_HIGH, DEG2TCR2(TDC3_DEG), 0, 0 };
struct spark_instance_t spark_4_instance =
  { ETPU_CH_SPARK_4, FS_ETPU_PRIORITY_MIDDLE, FS_ETPU_SPARK_FM0_ACTIVE_HIGH, DEG2TCR2(TDC4_DEG), 0, 0 };

struct single_spark_config_t single_spark_config[1] =
{
  {
    DEG2TCR2(10),       /* end_angle: centelha 10 graus antes do PMS (positivo = antes) */
    USEC2TCR1(3000),    /* dwell_time nominal */
    0                   /* multi_pulse_count: centelha unica */
  }
};

struct spark_config_t spark_config =
{
  DEG2TCR2(60),       /* angle_offset_recalc */
  USEC2TCR1(1000),    /* dwell_time_min */
  USEC2TCR1(5000),    /* dwell_time_max: protecao termica da bobina */
  USEC2TCR1(100),     /* multi_on_time (sem efeito com multi_pulse_count = 0) */
  USEC2TCR1(100),     /* multi_off_time */
  1,                  /* spark_count: 1 centelha por ciclo de 720 graus */
  &single_spark_config[0],
  FS_ETPU_SPARK_GENERATION_DISABLED /* sem dwell antes do sincronismo; liberar pelo nucleo */
};

/* ============================================================================
 * 8. KNOCK - 1 canal, 4 janelas (1 por cilindro), modo gatilho a 50 kHz
 *    Janela de 10 a 60 graus DEPOIS do PMS: relativo a tdc_angle = 0, inicio =
 *    -(PMS_k + 10) (negativo = depois do PMS) e largura de 50 graus.
 *    O microcodigo (etpuc_knock.c, KNOCK_ScheduleStartAngle_NoReturn) calcula
 *    inicio_abs = tdc_angle_actual - angle_start e percorre o vetor EM ORDEM, somando
 *    um ciclo so depois da ultima janela. Por isso as janelas ficam em ordem crescente
 *    de tempo (-10, -190, -370, -550 graus) e NAO devem ser reduzidas a +/-360.
 * ============================================================================ */
struct knock_instance_t knock_instance =
{
  ETPU_CH_KNOCK,                  /* chan_num */
  FS_ETPU_PRIORITY_MIDDLE,        /* priority */
  FS_ETPU_KNOCK_FM0_ACTIVE_HIGH,  /* polarity: casar com a borda de gatilho da CFIFO0 */
  DEG2TCR2(0),                    /* tdc_angle */
  0,                              /* cpba: automatica */
  0                               /* cpba_windows: automatica */
};

struct knock_window_config_t knock_window_config[4] =
{
  { DEG2TCR2(-(TDC1_DEG + 10)), DEG2TCR2(50) },   /* cilindro 1 */
  { DEG2TCR2(-(TDC3_DEG + 10)), DEG2TCR2(50) },   /* cilindro 3 */
  { DEG2TCR2(-(TDC4_DEG + 10)), DEG2TCR2(50) },   /* cilindro 4 */
  { DEG2TCR2(-(TDC2_DEG + 10)), DEG2TCR2(50) }    /* cilindro 2 */
};

struct knock_config_t knock_config =
{
  FS_ETPU_KNOCK_FM1_MODE_TRIGGER,   /* mode */
  4,                                /* window_count */
  &knock_window_config[0],          /* p_knock_window_config */
  USEC2TCR1(20),                    /* trigger_period: 20 us = 800 ticks -> Fs = 50 kHz */
  FS_ETPU_KNOCK_IRQ_AT_WINDOW_END   /* irq_dma_options: processar a janela no fim */
};

/* ============================================================================
 * 9. Inicializacao. Retorna 0, ou o codigo de erro + (canal << 16), como no demo.
 *    Chamar com o SIU_PCR dos pinos e o INTC ja configurados; depois chamar
 *    e83_etpu_start().
 * ============================================================================ */
static struct spark_instance_t *const spark_instances[4] =
  { &spark_1_instance, &spark_2_instance, &spark_3_instance, &spark_4_instance };
static struct fuel_instance_t *const fuel_instances[4] =
  { &fuel_1_instance, &fuel_2_instance, &fuel_3_instance, &fuel_4_instance };

int32_t e83_etpu_init(void)
{
  uint32_t err;
  int i;

  /* SDM zerada: facilita a depuracao (o demo faz o mesmo) */
  fs_memset32((uint32_t *)fs_etpu_data_ram_start, 0,
              fs_etpu_data_ram_end - fs_etpu_data_ram_start + 4);

  /* Microcodigo + registradores globais. fs_etpu_init ja retorna
     FS_ETPU_ERROR_CODESIZE se a imagem nao couber na SCM (le MCR.SCMSIZE). */
  err = fs_etpu_init(my_etpu_config,
                     (uint32_t *)etpu_code, sizeof(etpu_code),
                     (uint32_t *)etpu_globals, sizeof(etpu_globals));
  if (err != FS_ETPU_ERROR_NONE) return (int32_t)err;

  err = fs_etpu_crank_init(&crank_instance, &crank_config);
  if (err != FS_ETPU_ERROR_NONE) return (int32_t)(err + (ETPU_CH_CRANK << 16));

  err = fs_etpu_cam_init(&cam_instance, &cam_config);
  if (err != FS_ETPU_ERROR_NONE) return (int32_t)(err + (ETPU_CH_CAM << 16));

  for (i = 0; i < 4; i++)
  {
    err = fs_etpu_spark_init(spark_instances[i], &spark_config);
    if (err != FS_ETPU_ERROR_NONE) return (int32_t)(err + ((uint32_t)spark_instances[i]->chan_num << 16));
  }

  for (i = 0; i < 4; i++)
  {
    err = fs_etpu_fuel_init(fuel_instances[i], &fuel_config);
    if (err != FS_ETPU_ERROR_NONE) return (int32_t)(err + ((uint32_t)fuel_instances[i]->chan_num << 16));
  }

  err = fs_etpu_knock_init(&knock_instance, &knock_config);
  if (err != FS_ETPU_ERROR_NONE) return (int32_t)(err + (ETPU_CH_KNOCK << 16));

  return FS_ETPU_ERROR_NONE;
}

/* Habilita IRQ/DMA/output-disable e da partida sincronizada em TCR1/TCR2 (GTBE = 1).
   Chamar so depois de INTC, eDMA e eQADC (SIU_ETISR.TSEL0 = eTPUA[30]) configurados. */
void e83_etpu_start(void)
{
  fs_etpu_set_interrupt_mask_a(ETPU_CIE_A);
  fs_etpu_set_dma_mask_a(ETPU_DTRE_A);
  fs_etpu_set_output_disable_mask_a(ETPU_ODIS_A, ETPU_OPOL_A);
  fs_timer_start();
}
