/* Ver boot_can_stream.h. NAO executado em chip. */
#include "boot_can_stream.h"
#include "boot_proto.h"
#include "hal/can.h"

using ems::hal::CanFrame;

namespace {
uint8_t s_rx_buf[8];
uint32_t s_rx_len, s_rx_i;

uint8_t s_tx_buf[8];
uint32_t s_tx_len;

void tx_flush()
{
    if (s_tx_len == 0u) { return; }
    CanFrame f{};
    f.id = E83_BOOTCAN_RSP_ID;
    f.extended = false;
    f.dlc = static_cast<uint8_t>(s_tx_len);
    for (uint32_t i = 0u; i < s_tx_len; ++i) { f.data[i] = s_tx_buf[i]; }
    /* Fila de 1 so quadro de TX no driver (can0_tx recusa com um pendente, can_e83.cpp): tenta ate sair, o
     * chamador (bootloader.cpp) ja kicka o watchdog entre bytes, igual ao bam_flasher_main.c com a UART. */
    while (!ems::hal::can0_tx(f)) { /* espera o quadro anterior esvaziar */ }
    s_tx_len = 0u;
}
}  // namespace

extern "C" void e83_bootcan_init(void)
{
    s_rx_len = s_rx_i = 0u;
    s_tx_len = 0u;
    ems::hal::can0_init();
}

extern "C" bool e83_bootcan_rx_pop(uint8_t *b)
{
    if (s_rx_i == s_rx_len) {
        CanFrame f;
        for (;;) {
            if (!ems::hal::can0_rx_pop(f)) { return false; }
            if (f.id != E83_BOOTCAN_CMD_ID || f.extended) { continue; }   /* nao e deste protocolo: descarta */
            break;
        }
        s_rx_len = f.dlc > 8u ? 8u : f.dlc;
        s_rx_i = 0u;
        for (uint32_t i = 0u; i < s_rx_len; ++i) { s_rx_buf[i] = f.data[i]; }
        if (s_rx_len == 0u) { return false; }   /* quadro de 0 B: nada a entregar desta vez */
    }
    *b = s_rx_buf[s_rx_i++];
    return true;
}

extern "C" void e83_bootcan_tx_push(uint8_t b)
{
    s_tx_buf[s_tx_len++] = b;
    if (s_tx_len == 8u) { tx_flush(); }
}

extern "C" void e83_bootcan_tx_kick(void) { tx_flush(); }
