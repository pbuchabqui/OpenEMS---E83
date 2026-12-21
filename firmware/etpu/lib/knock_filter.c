/*
 * knock_filter.c - Processamento Digital de Detonacao (Cilindro 86 mm)
 * Arquitetura: NXP MPC5565 (e200z6) - Ponto Fixo Q15 com Remocao Dinamica de Offset DC
 *
 * Parametros:
 * - Diametro do cilindro (Bore): 86.0 mm
 * - Frequencia central (f0):     6.662 Hz (2o modo harmonico de ressonancia acustica)
 * - Taxa de amostragem (Fs):     50.000 Hz (Ts = 20 us, disparado pelo eTPU KNOCK)
 * - Largura de banda (BW):       ~1.900 Hz (Q = 3.5)
 */

#include <stdint.h>

/* Coeficientes Q15 para f0 = 6662 Hz @ Fs = 50 kHz (Q = 3.5) */
#define KNOCK_B0   3515
#define KNOCK_B2  -3515
#define KNOCK_A1  -39173
#define KNOCK_A2   25737

typedef struct {
    int32_t x1;
    int32_t x2;
    int32_t y1;
    int32_t y2;
} knock_biquad_t;

/**
 * Processa as amostras de 12 bits capturadas pelo eQADC + eDMA durante a janela angular
 * e retorna a energia media retificada normalizada pelo numero de amostras.
 */
uint32_t knock_process_window(const uint16_t *adc_buf, uint16_t len)
{
    if (len == 0) {
        return 0;
    }

    /* 1. Calcula o offset DC medio da propria janela para eliminar ringing inicial */
    uint32_t dc_sum = 0;
    for (uint16_t i = 0; i < len; i++) {
        dc_sum += adc_buf[i];
    }
    int32_t dc_offset = (int32_t)(dc_sum / len);

    knock_biquad_t st = {0, 0, 0, 0};
    uint64_t energy_sum = 0;

    for (uint16_t i = 0; i < len; i++) {
        int32_t x0 = (int32_t)adc_buf[i] - dc_offset;

        /* 2. Equacao IIR Biquad Q15 com saturacao de seguranca */
        int64_t acc = (int64_t)KNOCK_B0 * x0
                    + (int64_t)KNOCK_B2 * st.x2
                    - (int64_t)KNOCK_A1 * st.y1
                    - (int64_t)KNOCK_A2 * st.y2;

        int32_t y0 = (int32_t)(acc >> 15);
        if (y0 > 32767)  y0 = 32767;
        if (y0 < -32768) y0 = -32768;

        st.x2 = st.x1;
        st.x1 = x0;
        st.y2 = st.y1;
        st.y1 = y0;

        uint32_t abs_y = (y0 < 0) ? (uint32_t)(-y0) : (uint32_t)y0;
        energy_sum += abs_y;
    }

    return (uint32_t)(energy_sum / len);
}
