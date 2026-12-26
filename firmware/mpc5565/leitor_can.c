/* CAN do leitor (leitor.h), sobre o fluxo do boot_can_stream. */
#include "boot_can_stream.h"
#include "leitor.h"
#include "timebase.h"

bool e83_can_tx_idle(void);   /* can_e83.h e so C++ */

static uint32_t s_pending;

static bool can_rx(uint8_t *b)
{
    e83_bootcan_service();
    return e83_bootcan_rx_pop(b);
}

/* O fluxo descartaria o quadro calado depois de 100 ms, a cada quadro: com o PC desligado, uma resposta de 1 KB
 * prenderia a imagem por 13 s. Aqui a primeira espera vencida encerra a resposta. */
static bool can_tx(uint8_t b)
{
    if (s_pending == 0u) {
        const uint64_t t0 = e83_tb_read();
        while (!e83_can_tx_idle()) {
            e83_leitor_service();
            e83_bootcan_service();
            if (e83_tb_read() - t0 > 100ull * E83_TB_PER_MS) { return false; }
        }
    }
    s_pending = (s_pending + 1u) % 8u;
    e83_bootcan_tx_push(b);
    return true;
}

static void can_flush(void)
{
    s_pending = 0u;
    e83_bootcan_tx_kick();
}

const struct e83_leitor_link e83_leitor_can = { can_rx, can_tx, can_flush };
