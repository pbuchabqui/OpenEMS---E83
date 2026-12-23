/* main da imagem de bancada (bancada.h). NAO executado em chip. */
#include "bancada.h"
#include "clock.h"
#include "intc.h"
#include "sysinfo.h"
#include "timebase.h"
#include "uart.h"
#include "watchdog.h"

#define FMPLL_SYNSR (*(volatile const uint32_t *)0xC3F80004u)

/* [BANCADA] watchdog externo (SBC): substituir quando o CI e o sinal forem conhecidos; devolver 1. Chamado em
 * todas as voltas do laco; quem implementar controla o proprio periodo. Atencao: o relatorio por espera ativa (antes
 * do PLL, ou sem ele) ocupa cerca de 145 ms com cristal de 8 MHz sem chamar o gancho. */
__attribute__((weak)) int e83_sbc_service(void) { return 0; }

volatile struct e83_bancada_status e83_bancada_status;

static char s_line[192];

static size_t format_line(void)
{
    const struct e83_bancada_status copy = e83_bancada_status;
    return e83_bancada_report(s_line, sizeof s_line, &copy);
}

int main(void)
{
    /* A causa do reset antes de qualquer escrita no TSR. Depois o kick: no boot serial o BAM ja ligou o
       watchdog do nucleo. */
    e83_reset_cause_capture();
    e83_wdt_kick();

    e83_bancada_status.magic = E83_BANCADA_MAGIC;
    e83_bancada_status.midr = chip_idcode();
    e83_bancada_status.rsr = e83_last_reset.rsr;
    e83_bancada_status.wrs = e83_last_reset.wrs;
    e83_bancada_status.synsr = FMPLL_SYNSR;
    e83_bancada_status.xtal_hz = E83_XTAL_HZ;
    e83_bancada_status.clock_err = E83_BANCADA_CLOCK_PENDING;
    e83_bancada_status.sbc = (uint32_t)e83_sbc_service();

    e83_bancada_early_init();
    e83_bancada_early_write(s_line, format_line());

    e83_wdt_kick();
    e83_bancada_status.clock_err = e83_clock_init();
    const int clock_ok = e83_bancada_status.clock_err == E83_CLOCK_OK;
    e83_wdt_start(E83_WDT_N_BOOT);   /* janela longa: nada aqui passa de um segundo sem kick */
    if (clock_ok) {
        e83_uart_clock_ok(1);
        e83_uart_init(115200u);
        e83_uart_enable_rx();
        e83_irq_enable();
    }

    uint64_t next = e83_tb_read();
    for (;;) {
        e83_wdt_kick();
        e83_bancada_status.sbc = (uint32_t)e83_sbc_service();
        uint8_t byte;
        while (clock_ok && e83_uart_rx_pop(&byte)) {
            (void)e83_uart_tx_push(byte);   /* eco: o teste de ida e volta da etapa 4 do roteiro */
            next = e83_tb_read() + E83_FSYS_HZ;   /* relatorio adiado: no meio do eco ele estragaria o teste */
        }
        if (e83_tb_read() < next) {
            continue;
        }
        next += E83_FSYS_HZ;                /* 1 s com o PLL; mais longo sem ele */
        e83_bancada_status.seq += 1u;
        e83_bancada_status.synsr = FMPLL_SYNSR;
        const size_t len = format_line();
        if (clock_ok) {
            for (size_t i = 0u; i < len; ++i) {
                (void)e83_uart_tx_push((uint8_t)s_line[i]);
            }
        } else {
            e83_bancada_early_write(s_line, len);
        }
    }
}
