/* Teste de host da parte pura da imagem de bancada: relatorio e serial por espera ativa. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bancada.h"

#define CHECK(c) do { if (!(c)) { printf("FALHA linha %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static uint32_t s_cycles, s_sr;
static int s_writes, s_pcr_writes;
static uint32_t s_cr1, s_cr2 = 0xFFFFu;
static char s_tx[256];
static size_t s_tx_len;

uint32_t e83_test_bancada_rd32(uint32_t a) { return a == 0xFFFB0008u ? s_sr : 0u; }
void e83_test_bancada_wr32(uint32_t a, uint32_t v) { ++s_writes; if (a == 0xFFFB0000u) { s_cr1 = v; } }
void e83_test_bancada_wr16(uint32_t a, uint16_t v)
{
    ++s_writes;
    if (a == 0xFFFB0004u) { s_cr2 = v; }
    if (a == 0xC3F900F2u) { CHECK(v == 0x040Cu); ++s_pcr_writes; }
    if (a == 0xFFFB0006u && s_tx_len < sizeof s_tx) { s_tx[s_tx_len++] = (char)v; }
}
uint32_t e83_test_bancada_cycles(void) { return s_cycles += 1000u; }

int main(void)
{
    struct e83_bancada_status s = {E83_BANCADA_MAGIC, 0x55650010u, 0x80000000u, 0u, 0xE8u, 8000000u,
                                   E83_BANCADA_CLOCK_PENDING, 0u, 0u};
    char line[192];
    size_t len = e83_bancada_report(line, sizeof line, &s);
    CHECK(strcmp(line, "E83 bancada midr=55650010 rsr=80000000 wrs=00000000 synsr=000000E8 xtal_build=007A1200"
                       " seq=00000000 clk=vou_ligar_o_pll sbc=NAO_atendido\r\n") == 0);
    CHECK(len == strlen(line));
    s.clock_err = 0; s.sbc = 1u;
    e83_bancada_report(line, sizeof line, &s);
    CHECK(strstr(line, "clk=ok sbc=atendido\r\n") != NULL);
    s.clock_err = -1; e83_bancada_report(line, sizeof line, &s); CHECK(strstr(line, "clk=modo_nao_cristal") != NULL);
    s.clock_err = -2; e83_bancada_report(line, sizeof line, &s); CHECK(strstr(line, "clk=pll_nao_travou") != NULL);
    /* buffer curto: corta sem passar do fim */
    memset(line, 'x', sizeof line);
    CHECK(e83_bancada_report(line, 10u, &s) == 9u && line[9] == '\0' && line[10] == 'x');
    CHECK(e83_bancada_report(line, 0u, &s) == 0u && line[0] == 'E');

    e83_bancada_early_init();
#if E83_UART_PADS_VERIFIED
    CHECK(s_cr2 == 0u && s_cr1 == ((78u << 16) | 8u) && s_pcr_writes == 1);
    s_sr = 0u;                                   /* TDRE e TC nunca sobem: tem de terminar pelo prazo */
    e83_bancada_early_write("abc", 3u);
    CHECK(s_tx_len == 3u && memcmp(s_tx, "abc", 3u) == 0);
    CHECK(s_cycles >= 4u * 200000u && s_cycles < 6u * 200000u);
    s_sr = 0xC0000000u; s_cycles = 0u;
    e83_bancada_early_write("de", 2u);
    CHECK(s_tx_len == 5u && s_cycles < 20000u);
#else
    e83_bancada_early_write("abc", 3u);
    CHECK(s_writes == 0 && s_tx_len == 0u && s_cr2 == 0xFFFFu && s_pcr_writes == 0 && s_cr1 == 0u);
#endif
    printf("test_bancada (pads=%d): OK\n", E83_UART_PADS_VERIFIED);
    return 0;
}
