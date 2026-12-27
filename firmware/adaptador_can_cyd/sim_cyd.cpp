/* protocolo.h no PC, para test_can_port.py: serial e CAN sao sockets. Uso: sim_cyd <fd serial> <fd can> [lixo]
 * lixo: comeca como um ESP32 reiniciado, com texto de boot e surdo por 300 ms. */
#include <cstdlib>
#include <cstring>

#include <linux/can.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "src/diagnostico.h"
#include "src/protocolo.h"

constexpr bool kQueda[10] = {1, 1, 0, 1, 0, 1, 0, 0, 0, 1}, kLento[10] = {1, 1, 0, 1, 0}, kTxSolto[10] = {1, 1, 1, 1, 1, 1, 1},
               kTrocados[10] = {1, 1, 1, 0, 0, 1, 0, 1, 0};
static_assert(diagnostico(kQueda) == Diag::Queda && diagnostico(kLento) == Diag::Lento &&
              diagnostico(kTxSolto) == Diag::TxSolto && diagnostico(kTrocados) == Diag::Trocados, "diagnostico da tela");

struct Sim : Placa {
    int serial, can;
    uint32_t taxa = 0u;
    bool abre(uint32_t t) override { taxa = t; return true; }
    void fecha() override { taxa = 0u; }
    bool autoteste(uint32_t t) override { return t != 400000u; }
    void pinos(bool r[10]) override { r[0] = r[1] = r[3] = true; }
    void luz(uint8_t) override {}
    void escreve(const char *p, size_t n) override
    {
        if (send(serial, p, n, MSG_NOSIGNAL) != ssize_t(n)) { std::exit(0); }
    }
    bool envia(const Quadro &q) override
    {
        can_frame c{};
        c.can_id = q.id;
        c.can_dlc = q.dlc;
        c.__pad = uint8_t(taxa / 10000u);   /* para o teste ver a taxa em uso */
        std::memcpy(c.data, q.data, 8u);
        return send(can, &c, sizeof c, MSG_DONTWAIT | MSG_NOSIGNAL) == ssize_t(sizeof c);
    }
};

int main(int argc, char **argv)
{
    if (argc < 3) { return 2; }
    Sim s;
    s.serial = std::atoi(argv[1]);
    s.can = std::atoi(argv[2]);
    Protocolo p(s);
    char b[256];
    if (argc > 3) {
        const char boot[] = "ets Jul 29 2019\r\nrst:0x1 (POWERON)\r\nVE83\r\nt12";
        s.escreve(boot, sizeof boot - 1u);
        usleep(300000);
        while (recv(s.serial, b, sizeof b, MSG_DONTWAIT) > 0) {}
    }
    for (;;) {
        pollfd f[2] = {{s.serial, POLLIN, 0}, {s.can, POLLIN, 0}};
        poll(f, 2, -1);
        if (f[1].revents != 0) {   /* antes da serial: o quadro chega antes da confirmacao de envio */
            can_frame c;
            if (recv(s.can, &c, sizeof c, MSG_DONTWAIT) != ssize_t(sizeof c)) { return 0; }
            Quadro q{c.can_id, c.can_dlc, {}};
            std::memcpy(q.data, c.data, 8u);
            if (p.aberto()) { p.quadro(q); }
        }
        if (f[0].revents != 0) {
            const ssize_t n = recv(s.serial, b, sizeof b, MSG_DONTWAIT);
            if (n <= 0) { return 0; }
            for (ssize_t i = 0; i < n; ++i) { p.recebe(b[i]); }
        }
    }
}
