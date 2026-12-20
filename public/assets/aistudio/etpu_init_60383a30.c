/*
 * etpu_init.c - Inicializacao do Coprocessador eTPU_A (1a Geracao) no MPC5565
 * Baseado na biblioteca oficial NXP AN4907 (Engine Control eTPU Library)
 *
 * Funcoes integradas no conjunto enxuto (~9.2 KB dos 12 KB de SCM do MPC5565):
 * - CRANK : Roda fonica 60-2, geracao de TCR2 (EAC) e sincronismo angular
 * - CAM   : Sensor de fase para ciclo completo de 720 graus
 * - FUEL  : 4 canais de injecao sequencial PFI (angulo TCR2 + tempo TCR1)
 * - SPARK : 4 canais de ignicao individual (dwell TCR1 + avanco TCR2)
 * - KNOCK : 1 canal interno gerando janela angular (10 a 60 deg DPMS) para o eQADC
 */

#include <stdint.h>
#include "etpu_util.h"
#include "etpu_set.h"       /* Gerado pelo NXP eTPU Function Selector com alvo "eTPU" (1a geracao!) */
#include "etpu_crank.h"
#include "etpu_cam.h"
#include "etpu_fuel.h"
#include "etpu_spark.h"
#include "etpu_knock.h"

/* ============================================================================
 * 1. MAPEAMENTO DE CANAIS DO eTPU_A (0..31)
 *    NOTA: Substitua os numeros abaixo pelos canais fisicos levantados na
 *    matriz de continuidade da sua placa GM ACDelco E83!
 * ============================================================================ */
#define ETPU_CH_CRANK       0   /* Entrada CKP 60-2 condicionada */
#define ETPU_CH_CAM         1   /* Entrada CMP (fase comando) condicionada */

#define ETPU_CH_FUEL_1      2   /* Injetor Cilindro 1 */
#define ETPU_CH_FUEL_2      3   /* Injetor Cilindro 2 */
#define ETPU_CH_FUEL_3      4   /* Injetor Cilindro 3 */
#define ETPU_CH_FUEL_4      5   /* Injetor Cilindro 4 */

#define ETPU_CH_SPARK_1     6   /* Bobina Cilindro 1 */
#define ETPU_CH_SPARK_2     7   /* Bobina Cilindro 2 */
#define ETPU_CH_SPARK_3     8   /* Bobina Cilindro 3 */
#define ETPU_CH_SPARK_4     9   /* Bobina Cilindro 4 */

#define ETPU_CH_KNOCK       10  /* Canal interno (sem pino externo) -> gatilho eQADC */

/* ============================================================================
 * 2. CONFIGURACAO GLOBAL DO MODULO eTPU_A (MPC5565 @ 80 MHz)
 *    TCR1 = 80 MHz / 80 = 1.0 MHz (1 tick = 1.0 us exato)
 * ============================================================================ */
static struct etpu_config_t my_etpu_config = {
    /* MCR: Global Time Base Enable desabilitado durante o setup */
    .mcr = FS_ETPU_VIS_OFF | FS_ETPU_MISC_DISABLE,

    /* MISC: Assinatura de verificacao do microcodigo */
    .misc = FS_ETPU_MISC,

    /* ECR_A: Prescaler TCR1 = 80 (para f_sys = 80 MHz -> 1 tick = 1 us) */
    .ecr_a = FS_ETPU_PRIORITY_PASSING_ENABLE
           | FS_ETPU_CHAN_FILTER_3SAMPLE
           | FS_ETPU_FILTER_CLOCK_DIV2
           | FS_ETPU_TCR2_FILTER_BYPASS
           | FS_ETPU_TCR2_MODE_GATED_DIV8
           | FS_ETPU_TCR1_PRESCALER(80),

    /* TBCR_A: TCR1 pelo clock do sistema; TCR2 dirigido pelo EAC (Angle Clock) */
    .tbcr_a = FS_ETPU_TCR2CTL_RISE
            | FS_ETPU_TCR1CS_DIV2
            | FS_ETPU_ANGLE_MODE_ENABLE
            | FS_ETPU_TCR1CTL_DIV2,

    /* STAC_A: Barramento angular compartilhado */
    .stac_a = 0x00000000,

    /* eTPU_B nao existe no MPC5565 (apenas eTPU_A) */
    .ecr_b  = 0,
    .tbcr_b = 0,
    .stac_b = 0
};

/* ============================================================================
 * 3. INSTANCIAS E CONFIGURACOES DAS FUNCOES AN4907
 * ============================================================================ */

/* --- CRANK (Roda 60-2, Ciclo 720 graus, 100 ticks/dente = 0.06 deg/tick) --- */
static struct crank_instance_t crank_inst = {
    .chan_num            = ETPU_CH_CRANK,
    .priority            = FS_ETPU_PRIORITY_HIGH,
    .polarity            = FS_ETPU_CRANK_FM0_USE_TRANS_RISING,
    .teeth_till_gap      = 58,
    .teeth_in_gap        = 2,
    .teeth_per_cycle     = 120,
    .tcr2_ticks_per_tooth= 100,
    .log_tooth_period    = 1,
    .link_cam            = (1UL << ETPU_CH_CAM),
    .link_1              = (1UL << ETPU_CH_FUEL_1)  | (1UL << ETPU_CH_FUEL_2)
                         | (1UL << ETPU_CH_FUEL_3)  | (1UL << ETPU_CH_FUEL_4),
    .link_2              = (1UL << ETPU_CH_SPARK_1) | (1UL << ETPU_CH_SPARK_2)
                         | (1UL << ETPU_CH_SPARK_3) | (1UL << ETPU_CH_SPARK_4),
    .link_3              = (1UL << ETPU_CH_KNOCK),
    .link_4              = 0,
    .cpba                = 0,
    .cpba_tooth_period_log = 0
};

static struct crank_config_t crank_cfg = {
    .blank_time              = 50,        /* 50 us de filtro anti-ruido */
    .blank_teeth             = 2,
    .gap_ratio               = 0x018000,  /* 1.5x */
    .win_ratio_normal        = 0x008000,  /* +/- 50% */
    .win_ratio_across_gap    = 0x00C000,  /* +/- 75% na falha */
    .win_ratio_after_gap     = 0x00A000,  /* +/- 62.5% */
    .win_ratio_after_timeout = 0x00C000,
    .first_tooth_timeout     = 500000     /* 500 ms (~120 RPM min) */
};

/* --- CAM (Sensor de Fase) --- */
static struct cam_instance_t cam_inst = {
    .chan_num       = ETPU_CH_CAM,
    .priority       = FS_ETPU_PRIORITY_MIDDLE,
    .polarity       = FS_ETPU_CAM_FM0_USE_TRANS_RISING,
    .log_size       = 4,
    .cpba           = 0,
    .cpba_log       = 0
};

static struct cam_config_t cam_cfg = {
    .mode           = FS_ETPU_CAM_SYNC_CRANK,
    .angle_window_start = 0,
    .angle_window_width = 72000 /* Janela completa (ajuste apos medir fase real na E83) */
};

/* --- FUEL (4 Injetores Sequenciais, Ordem de Ignicao 1-3-4-2) --- */
/* Angulos TDC em ticks TCR2 (12000 ticks = 720 deg -> 180 deg = 3000 ticks) */
static struct fuel_instance_t fuel_inst[4] = {
    { .chan_num = ETPU_CH_FUEL_1, .priority = FS_ETPU_PRIORITY_MIDDLE, .polarity = FS_ETPU_FUEL_FM0_ACTIVE_LOW, .tdc_angle = 0 },
    { .chan_num = ETPU_CH_FUEL_3, .priority = FS_ETPU_PRIORITY_MIDDLE, .polarity = FS_ETPU_FUEL_FM0_ACTIVE_LOW, .tdc_angle = 3000 },
    { .chan_num = ETPU_CH_FUEL_4, .priority = FS_ETPU_PRIORITY_MIDDLE, .polarity = FS_ETPU_FUEL_FM0_ACTIVE_LOW, .tdc_angle = 6000 },
    { .chan_num = ETPU_CH_FUEL_2, .priority = FS_ETPU_PRIORITY_MIDDLE, .polarity = FS_ETPU_FUEL_FM0_ACTIVE_LOW, .tdc_angle = 9000 }
};

static struct fuel_config_t fuel_cfg = {
    .mode                = FS_ETPU_FUEL_STOP_ANGLE, /* End-of-Injection (EOI) fixo por angulo */
    .angle_normal_end    = 36000,   /* Fim de injecao padrao antes da abertura de admissao */
    .angle_stop          = 50000,
    .angle_offset_recalc = 500,
    .injection_time      = 0,       /* Inicia desligado (0 us) */
    .compensation_time   = 850,     /* Dead-time inicial (~850 us @ 14V) */
    .minimum_injection_time = 200,
    .minimum_off_time    = 200
};

/* --- SPARK (4 Bobinas Individuais, Ordem 1-3-4-2) --- */
static struct spark_instance_t spark_inst[4] = {
    { .chan_num = ETPU_CH_SPARK_1, .priority = FS_ETPU_PRIORITY_HIGH, .polarity = FS_ETPU_SPARK_FM0_ACTIVE_HIGH, .tdc_angle = 0 },
    { .chan_num = ETPU_CH_SPARK_3, .priority = FS_ETPU_PRIORITY_HIGH, .polarity = FS_ETPU_SPARK_FM0_ACTIVE_HIGH, .tdc_angle = 3000 },
    { .chan_num = ETPU_CH_SPARK_4, .priority = FS_ETPU_PRIORITY_HIGH, .polarity = FS_ETPU_SPARK_FM0_ACTIVE_HIGH, .tdc_angle = 6000 },
    { .chan_num = ETPU_CH_SPARK_2, .priority = FS_ETPU_PRIORITY_HIGH, .polarity = FS_ETPU_SPARK_FM0_ACTIVE_HIGH, .tdc_angle = 9000 }
};

static struct spark_config_t spark_cfg = {
    .dwell_time_min      = 1000,    /* 1.0 ms minimo */
    .dwell_time_max      = 5000,    /* 5.0 ms protecao termica da bobina */
    .multi_pulse_count   = 0,       /* Centelha unica */
    .multi_on_time       = 0,
    .multi_off_time      = 0,
    .recalc_offset_angle = 1000,    /* Recalcula dwell 60 graus antes do disparo */
    .dwell_time          = 3000,    /* 3.0 ms dwell nominal */
    .end_angle           = 167      /* ~10 graus APMS inicial (10 / 0.06 = 167 ticks) */
};

/* --- KNOCK (Janela Angular de Detonacao para os 4 Cilindros -> Trigger eQADC) --- */
/* 4 janelas de combustao: 10 deg DPMS (+167 ticks) ate 60 deg DPMS (largura = 833 ticks) */
static struct knock_window_config_t knock_windows[4] = {
    { .start_angle = 0    + 167, .width_angle = 833 }, /* Cilindro 1 */
    { .start_angle = 3000 + 167, .width_angle = 833 }, /* Cilindro 3 */
    { .start_angle = 6000 + 167, .width_angle = 833 }, /* Cilindro 4 */
    { .start_angle = 9000 + 167, .width_angle = 833 }  /* Cilindro 2 */
};

static struct knock_instance_t knock_inst = {
    .chan_num     = ETPU_CH_KNOCK,
    .priority     = FS_ETPU_PRIORITY_MIDDLE,
    .polarity     = FS_ETPU_KNOCK_FM0_ACTIVE_HIGH,
    .tdc_angle    = 0,
    .cpba         = 0,
    .cpba_windows = 0
};

static struct knock_config_t knock_cfg = {
    .mode                  = FS_ETPU_KNOCK_FM1_TRIGGER_MODE, /* Gera pulso de trigger para eQADC */
    .window_count          = 4,
    .p_knock_window_config = knock_windows,
    .trigger_period        = 20,  /* 20 ticks TCR1 = 20 us -> Fs = 50 kHz exato no eQADC */
    .irq_dma_options       = FS_ETPU_KNOCK_IRQ_AT_WINDOW_END /* Interrompe CPU no fim da janela */
};

/* ============================================================================
 * 4. ROTINA PRINCIPAL DE INICIALIZACAO DO eTPU_A
 * ============================================================================ */
int32_t e83_etpu_init(void)
{
    int32_t err;

    /* Verifica se o tamanho do microcodigo cabe nos 12 KB de SCM do MPC5565 */
    if (sizeof(etpu_code) > (12U * 1024U)) {
        return -1; /* Erro: microcodigo excede 12 KB SCM do MPC5565 */
    }

    /* 1. Carrega microcodigo na SCM e limpa Parameter RAM (SDM) */
    err = fs_etpu_init(my_etpu_config,
                       (uint32_t *)etpu_code, sizeof(etpu_code),
                       (uint32_t *)etpu_globals, sizeof(etpu_globals));
    if (err != FS_ETPU_ERROR_NONE) {
        return err;
    }

    /* 2. Inicializa CRANK (60-2) e CAM */
    err = fs_etpu_crank_init(&crank_inst, &crank_cfg);
    if (err != FS_ETPU_ERROR_NONE) return err;

    err = fs_etpu_cam_init(&cam_inst, &cam_cfg);
    if (err != FS_ETPU_ERROR_NONE) return err;

    /* 3. Inicializa os 4 canais FUEL */
    for (int i = 0; i < 4; i++) {
        err = fs_etpu_fuel_init(&fuel_inst[i], &fuel_cfg);
        if (err != FS_ETPU_ERROR_NONE) return err;
    }

    /* 4. Inicializa os 4 canais SPARK */
    for (int i = 0; i < 4; i++) {
        err = fs_etpu_spark_init(&spark_inst[i], &spark_cfg);
        if (err != FS_ETPU_ERROR_NONE) return err;
    }

    /* 5. Inicializa canal KNOCK (janela angular -> trigger eQADC @ 50 kHz) */
    err = fs_etpu_knock_init(&knock_inst, &knock_cfg);
    if (err != FS_ETPU_ERROR_NONE) return err;

    /* 6. Libera Global Time Base Enable (GTBE) -> inicia TCR1 e TCR2 simultaneamente */
    fs_timer_start();

    return FS_ETPU_ERROR_NONE;
}
