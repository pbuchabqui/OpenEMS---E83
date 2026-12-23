/* Imagem minima de bancada (roda da SRAM, carregada pelo BAM). NAO executada em chip.
 *
 * O que faz: identifica o chip e a causa do reset, manda um primeiro relatorio pela eSCI A ANTES de ligar o PLL
 * (assim um cristal ou PLLCFG errado nao deixa a placa muda), sobe o PLL, passa a serial para 115200, devolve o
 * eco do que receber e repete o relatorio a cada segundo.
 * O que NAO faz: nao le nem escreve a Flash (pela censura ela pode estar desabilitada), nao liga eTPU, ADC, CAN
 * nem saida nenhuma, e nao atende o watchdog externo (gancho e83_sbc_service vazio).
 * A serial continua atras de E83_UART_PADS_VERIFIED: com 0 a imagem fica muda e o estado so se le na struct
 * e83_bancada_status (endereco impresso pelo build_bancada.sh).
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define E83_BANCADA_MAGIC 0xE83BA9CDu
#define E83_BANCADA_CLOCK_PENDING 1          /* o PLL ainda nao foi ligado (os outros valores sao os do clock.h) */

/* Divisor da serial antes do PLL: baud = fsys / 1248, praticamente a taxa em que o BAM acabou de falar
 * (fsys / 1250), sem depender do valor do cristal. */
#define E83_BANCADA_EARLY_SBR 78u

struct e83_bancada_status {
    uint32_t magic;
    uint32_t midr;       /* SIU_MIDR */
    uint32_t rsr;        /* SIU_RSR da entrada no main */
    uint32_t wrs;        /* TSR[WRS] da entrada no main */
    uint32_t synsr;      /* FMPLL_SYNSR: antes do PLL e, depois, atualizado */
    uint32_t xtal_hz;    /* cristal COM QUE A IMAGEM FOI COMPILADA, nao o medido */
    int32_t clock_err;
    uint32_t sbc;        /* 1 = e83_sbc_service atende o watchdog externo */
    uint32_t seq;        /* relatorios emitidos */
};

/* Linha de relatorio terminada em "\r\n". Devolve o numero de caracteres (sem o NUL), no maximo n - 1. */
size_t e83_bancada_report(char *buf, size_t n, const struct e83_bancada_status *s);

/* Serial por espera ativa, sem interrupcao e com limite em ciclos: usada antes do PLL e se ele falhar. Sem
 * E83_UART_PADS_VERIFIED nao escreve registrador nenhum. */
void e83_bancada_early_init(void);
void e83_bancada_early_write(const char *s, size_t len);
