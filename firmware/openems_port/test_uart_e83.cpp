// Teste de host do driver UART contra um modelo do eSCI A. Enderecos e mascaras sao os do MPC5565 RM cap. 20,
// escritos aqui de novo de proposito (nada vem do driver).
#include <cstdio>
#include <cstdlib>

#include "hal/uart.h"
#include "intc.h"
#include "uart.h"

namespace {
constexpr uint32_t kCr1 = 0xFFFB0000u, kCr2 = 0xFFFB0004u, kDr = 0xFFFB0006u, kSr = 0xFFFB0008u;
constexpr uint32_t kTdre = 0x80000000u, kRdrf = 0x20000000u, kOr = 0x08000000u, kFe = 0x02000000u;
constexpr uint32_t kTie = 0x80u, kRie = 0x20u, kTe = 0x08u, kRe = 0x04u;

struct Esci {
    uint32_t cr1 = 0x00040000u, sr = 0xC0000000u;   // reset: TDRE e TC em 1
    uint16_t cr2 = 0x2000u, dr_rx = 0u, pcr_tx = 0u, pcr_rx = 0u;
    uint8_t sent[600] = {};
    unsigned n_sent = 0u, writes = 0u, lost = 0u;
    bool tx_busy = false;                            // dado no DR ainda nao transferido
    uint32_t vector = 0u, priority = 0u;
    e83_isr_t isr = nullptr;
    int irq_off = 0;
} m;
unsigned g_checks = 0u;

#define CHECK(c) do { ++g_checks; if (!(c)) { std::printf("FALHOU linha %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

bool irq_pending() {
    return ((m.cr1 & kTie) && (m.sr & kTdre)) || ((m.cr1 & kRie) && (m.sr & (kRdrf | kOr)));
}
void run_irqs() {   // interrupcao de nivel: repete enquanto a causa existir
    for (int i = 0; m.isr != nullptr && irq_pending(); ++i) { CHECK(i < 2000); m.isr(); }
}
void tx_shift() {   // o registrador de deslocamento pega o dado: TDRE volta a 1
    if (m.tx_busy) { m.tx_busy = false; m.sr |= kTdre; }
}
[[maybe_unused]] void line_idle() { for (int i = 0; i < 600; ++i) { run_irqs(); tx_shift(); } run_irqs(); }
[[maybe_unused]] void receive(uint8_t b, uint32_t extra = 0u) {
    if (m.sr & kRdrf) { m.sr |= kOr; ++m.lost; return; }
    m.dr_rx = b;
    m.sr |= kRdrf | extra;
}
}  // namespace

extern "C" {
uint32_t e83_test_uart_rd32(uint32_t a) {
    CHECK(a == kCr1 || a == kSr);
    return a == kCr1 ? m.cr1 : m.sr;
}
uint16_t e83_test_uart_rd16(uint32_t a) { CHECK(a == kDr); return m.dr_rx; }
void e83_test_uart_wr32(uint32_t a, uint32_t v) {
    ++m.writes;
    CHECK(a == kCr1 || a == kSr);
    if (a == kCr1) { m.cr1 = v; } else { m.sr &= ~v; }
}
void e83_test_uart_wr16(uint32_t a, uint16_t v) {
    ++m.writes;
    if (a == kDr) {
        CHECK(!(m.sr & kTdre));                      // TDRE limpo antes do dado
        CHECK(!m.tx_busy);                           // nunca por cima de um dado pendente
        CHECK((m.cr1 & kTe) && m.n_sent < sizeof(m.sent));
        m.sent[m.n_sent++] = static_cast<uint8_t>(v);
        m.tx_busy = true;
    } else if (a == kCr2) { m.cr2 = v;
    } else if (a == 0xC3F900F2u) { m.pcr_tx = v;
    } else { CHECK(a == 0xC3F900F4u); m.pcr_rx = v; }
}
uint32_t e83_test_uart_irq_save(void) { ++m.irq_off; return 0u; }
void e83_test_uart_irq_restore(uint32_t) { --m.irq_off; }
int32_t e83_intc_install(uint32_t vector, e83_isr_t isr, uint32_t priority) {
    m.vector = vector; m.isr = isr; m.priority = priority;
    return E83_INTC_OK;
}
}

int main() {
    using namespace ems::hal;
    uint8_t b = 0u;
#if E83_UART_PADS_VERIFIED
    // Sem o PLL nada e tocado.
    e83_uart_clock_ok(0);
    uart0_init(115200u); uart0_enable_rx();
    CHECK(!uart0_tx_push(1u) && uart0_tx_free() == 0u && m.writes == 0u && m.isr == nullptr);

    e83_uart_clock_ok(1);
    uart0_init(115200u);
    CHECK((m.cr1 >> 16) == 43u);                     // 80 MHz / (16 x 115200) = 43,4
    CHECK((m.cr1 & 0xFFFFu) == kTe && m.cr2 == 0u);
    CHECK(m.pcr_tx == 0x040Cu && m.pcr_rx == 0x0403u);
    CHECK(m.vector == 146u && m.isr != nullptr && m.priority > 0u && m.priority < 12u);
    uart0_init(38400u);
    CHECK((m.cr1 >> 16) == 130u);                    // 130,2
    uart0_init(9600u);
    CHECK((m.cr1 >> 16) == 521u);                    // 520,8 arredonda para cima
    uart0_init(115200u);
    uart0_enable_rx();
    CHECK((m.cr1 & 0xFFFFu) == (kTe | kRe | kRie) && (m.cr1 >> 16) == 43u);
    CHECK(!irq_pending());                           // TDRE em 1 sem TIE nao interrompe

    // Varios bytes em ordem, um por TDRE.
    CHECK(uart0_tx_free() == 255u);
    for (int i = 0; i < 5; ++i) { CHECK(uart0_tx_push(static_cast<uint8_t>(10 + i))); }
    CHECK(uart0_tx_free() == 250u);
    line_idle();
    CHECK(m.n_sent == 5u && m.sent[0] == 10u && m.sent[4] == 14u);
    CHECK(!(m.cr1 & kTie) && (m.sr & kTdre) && uart0_tx_free() == 255u);
    // Depois de esvaziar, retoma.
    CHECK(uart0_tx_push(99u));
    line_idle();
    CHECK(m.n_sent == 6u && m.sent[5] == 99u);
    // Anel de TX cheio e volta do indice.
    int pushed = 0;
    while (uart0_tx_push(static_cast<uint8_t>(pushed))) { ++pushed; }
    CHECK(pushed == 255 && uart0_tx_free() == 0u);
    m.cr1 &= ~kTie;                                  // alguem desligou: o poll religa
    uart0_tx_poll_nb(16u);
    line_idle();
    CHECK(m.n_sent == 261u && m.sent[6] == 0u && m.sent[260] == 254u);
    uart0_tx_poll_nb(16u);
    CHECK(!(m.cr1 & kTie));

    // Recepcao.
    CHECK(!uart0_rx_pop(b));
    receive(0xA5u); run_irqs();
    CHECK(uart0_rx_pop(b) && b == 0xA5u && !uart0_rx_pop(b));
    CHECK(!(m.sr & kRdrf) && (m.sr & kTdre));        // limpar RX nao limpa TDRE
    receive(1u); receive(2u);                        // estouro
    run_irqs();
    CHECK(!(m.sr & (kRdrf | kOr)) && uart0_rx_pop(b) && b == 1u && !uart0_rx_pop(b));
    m.sr |= kOr; run_irqs();                         // OR sozinho: limpa e nao inventa byte
    CHECK(!(m.sr & kOr) && !uart0_rx_pop(b));
    receive(7u, kFe); run_irqs();
    CHECK(!(m.sr & (kRdrf | kFe)) && uart0_rx_pop(b) && b == 7u);
    for (int i = 0; i < 200; ++i) { receive(static_cast<uint8_t>(i)); run_irqs(); }
    int got = 0;
    while (uart0_rx_pop(b)) { CHECK(b == static_cast<uint8_t>(got)); ++got; }
    CHECK(got == 127);
    receive(55u); run_irqs();
    CHECK(uart0_rx_pop(b) && b == 55u);
    // RX e TX na mesma interrupcao.
    CHECK(uart0_tx_push(3u)); receive(4u); run_irqs();
    CHECK(uart0_rx_pop(b) && b == 4u && m.sent[m.n_sent - 1u] == 3u);
    CHECK(m.irq_off == 0);
    std::printf("uart (portao 1): %u verificacoes OK\n", g_checks);
#else
    e83_uart_clock_ok(1);
    uart0_init(115200u); uart0_enable_rx(); uart0_tx_poll_nb(16u); uart0_poll_rx(16u);
    CHECK(!uart0_tx_push(1u) && !uart0_rx_pop(b) && uart0_tx_free() == 0u);
    CHECK(m.writes == 0u && m.isr == nullptr);
    std::printf("uart (portao 0): %u verificacoes OK\n", g_checks);
#endif
    return 0;
}
