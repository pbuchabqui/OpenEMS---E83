/* Ver bancada.h. Parte testavel no host (test_bancada.c): texto do relatorio e serial por espera ativa. */
#include "bancada.h"

#include "uart.h"   /* E83_UART_PADS_VERIFIED */

/* eSCI A (RM Tabela 20-2); os mesmos valores do uart.c. */
#define kCr1 0xFFFB0000u
#define kCr2 0xFFFB0004u
#define kDr 0xFFFB0006u
#define kSr 0xFFFB0008u
#define kCr1Te (1u << 3)
#define kSrTdre 0x80000000u
#define kSrTc 0x40000000u
#define kPcrTxAddr (0xC3F90040u + 2u * 89u)
#define kPcrTx 0x040Cu
/* Um byte no divisor 78 leva 12480 ciclos; o limite e folgado e nao depende da frequencia. */
#define kTxTimeoutCycles 200000u

#ifdef E83_HOST_TEST
uint32_t e83_test_bancada_rd32(uint32_t a);
void e83_test_bancada_wr32(uint32_t a, uint32_t v);
void e83_test_bancada_wr16(uint32_t a, uint16_t v);
uint32_t e83_test_bancada_cycles(void);
#define rd32(a) e83_test_bancada_rd32(a)
#define wr32(a, v) e83_test_bancada_wr32((a), (v))
#define wr16(a, v) e83_test_bancada_wr16((a), (v))
#define cycles() e83_test_bancada_cycles()
#else
static uint32_t rd32(uint32_t a) { return *(volatile uint32_t *)a; }
static void wr32(uint32_t a, uint32_t v) { *(volatile uint32_t *)a = v; }
static void wr16(uint32_t a, uint16_t v) { *(volatile uint16_t *)a = v; }
static uint32_t cycles(void)
{
    uint32_t v;
    __asm__ volatile("mfspr %0, 268" : "=r"(v));   /* TBL: conta no clock do sistema */
    return v;
}
#endif

static void wait_sr(uint32_t flag)
{
    const uint32_t start = cycles();
    while ((rd32(kSr) & flag) == 0u && cycles() - start < kTxTimeoutCycles) {
    }
}

void e83_bancada_early_init(void)
{
    if (E83_UART_PADS_VERIFIED == 0) {
        return;
    }
    wr16(kCr2, 0u);   /* o BAM sai deixando CR2[MDIS] = 1 */
    wr32(kCr1, (E83_BANCADA_EARLY_SBR << 16) | kCr1Te);
    wr16(kPcrTxAddr, kPcrTx);
}

void e83_bancada_early_write(const char *s, size_t len)
{
    if (E83_UART_PADS_VERIFIED == 0) {
        return;
    }
    for (size_t i = 0u; i < len; ++i) {
        wait_sr(kSrTdre);                        /* estourado o prazo, escreve assim mesmo */
        wr32(kSr, kSrTdre | kSrTc);              /* limpar antes do dado (RM 20.4.4.2) */
        wr16(kDr, (uint8_t)s[i]);
    }
    wait_sr(kSrTc);                              /* o ultimo byte saiu: o PLL pode mudar o baud */
}

struct out {
    char *p;
    size_t n, len;
};

static void put(struct out *o, char c)
{
    if (o->len + 1u < o->n) {
        o->p[o->len++] = c;
    }
}

static void put_str(struct out *o, const char *s)
{
    while (*s != '\0') {
        put(o, *s++);
    }
}

static void put_hex(struct out *o, const char *name, uint32_t v)
{
    put_str(o, name);
    for (int shift = 28; shift >= 0; shift -= 4) {
        put(o, "0123456789ABCDEF"[(v >> shift) & 0xFu]);
    }
}

size_t e83_bancada_report(char *buf, size_t n, const struct e83_bancada_status *s)
{
    struct out o = {buf, n, 0u};
    if (n == 0u) {
        return 0u;
    }
    put_str(&o, "E83 bancada");
    put_hex(&o, " midr=", s->midr);
    put_hex(&o, " rsr=", s->rsr);
    put_hex(&o, " wrs=", s->wrs);
    put_hex(&o, " synsr=", s->synsr);
    put_hex(&o, " xtal_build=", s->xtal_hz);
    put_hex(&o, " seq=", s->seq);
    put_str(&o, " clk=");
    if (s->clock_err == E83_BANCADA_CLOCK_PENDING) {
        put_str(&o, "vou_ligar_o_pll");
    } else if (s->clock_err == 0) {
        put_str(&o, "ok");
    } else if (s->clock_err == -1) {
        put_str(&o, "modo_nao_cristal");
    } else {
        put_str(&o, "pll_nao_travou");
    }
    put_str(&o, s->sbc != 0u ? " sbc=atendido" : " sbc=NAO_atendido");
    put_str(&o, "\r\n");
    buf[o.len] = '\0';
    return o.len;
}
