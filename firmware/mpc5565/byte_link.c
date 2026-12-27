/* Ver byte_link.h. */
#include "byte_link.h"

#include "timebase.h"

bool e83_link_rx_wait(const struct e83_byte_link *l, uint8_t *b, uint64_t timeout)
{
    const uint64_t t0 = e83_tb_read();
    while (!l->rx(b)) {
        e83_link_service();
        if (e83_tb_read() - t0 > timeout) { return false; }
    }
    return true;
}

void e83_link_reject(const struct e83_byte_link *l)
{
    const uint64_t t0 = e83_tb_read();
    uint8_t b;
    while (e83_tb_read() - t0 < 1000ull * E83_TB_PER_MS && e83_link_rx_wait(l, &b, 50ull * E83_TB_PER_MS)) {}
    (void)l->tx('F');
    l->flush();
}
