/* Protocolo do adaptador com o PC (tools/can_port.py), em linhas terminadas em '\r', no estilo do slcan. Sem hardware:
 * tambem compila no PC (sim_cyd.cpp).
 *   V            -> VE83CAN1       versao
 *   B<bit/s>     -> vazio | ?      escolhe a taxa (canal fechado)
 *   O | C        -> vazio | ?      abre | fecha
 *   tIIILdd..    -> z | BEL | ?    envia quadro padrao; BEL = fila cheia (sem '\r')
 *   A            -> A<n n n n>     autoteste em 200, 250, 400 e 500 kbit/s: 1 = passou (canal fechado)
 *   L<0..255>    -> vazio | ?      brilho da tela
 *   P            -> P<n x 10>      diagnostico dos pinos (canal fechado): controlador sozinho, por dentro do chip; nivel lido no
 *                                  RX com TX alto e baixo, com pull-up e depois com pull-down; o mesmo com os pinos trocados; e
 *                                  1 se o RX volta ao repouso no meio de um dominante
 * Quadro recebido chega como tIIILdd.. a qualquer momento, sempre numa linha inteira.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

struct Quadro {
    uint32_t id;
    uint8_t dlc;
    uint8_t data[8];
};

struct Placa {
    virtual bool abre(uint32_t taxa) = 0;
    virtual void fecha() = 0;
    virtual bool envia(const Quadro &q) = 0;
    virtual bool autoteste(uint32_t taxa) = 0;
    virtual void pinos(bool r[10]) = 0;
    virtual void luz(uint8_t v) = 0;
    virtual void escreve(const char *p, size_t n) = 0;
};

constexpr uint32_t kTaxas[4] = {200000u, 250000u, 400000u, 500000u};

class Protocolo {
public:
    explicit Protocolo(Placa &p) : p_(p) {}

    void recebe(char c)
    {
        if (c != '\r') {
            if (n_ < sizeof l_) { l_[n_] = c; }
            if (n_ < 255u) { ++n_; }
            return;
        }
        const size_t n = n_;
        n_ = 0u;
        if (n == 0u) { return; }
        if (n > sizeof l_) { recusa(); return; }
        linha(n);
    }

    void quadro(const Quadro &q)
    {
        char s[4u + 1u + 16u + 1u];
        size_t n = 0u;
        s[n++] = 't';
        for (int i = 8; i >= 0; i -= 4) { s[n++] = hex((q.id >> i) & 0xFu); }
        const uint8_t dlc = q.dlc > 8u ? 8u : q.dlc;
        s[n++] = hex(dlc);
        for (uint8_t i = 0u; i < dlc; ++i) {
            s[n++] = hex(q.data[i] >> 4);
            s[n++] = hex(q.data[i] & 0xFu);
        }
        s[n++] = '\r';
        p_.escreve(s, n);
    }

    bool aberto() const { return aberto_; }

private:
    static char hex(uint32_t v) { return "0123456789ABCDEF"[v]; }
    static int valor(char c)
    {
        if (c >= '0' && c <= '9') { return c - '0'; }
        if (c >= 'A' && c <= 'F') { return c - 'A' + 10; }
        return -1;
    }
    void recusa() { p_.escreve("?\r", 2u); }
    void aceita(bool ok) { if (ok) { p_.escreve("\r", 1u); } else { recusa(); } }

    void linha(size_t n)
    {
        switch (l_[0]) {
        case 'V': p_.escreve("VE83CAN1\r", 9u); return;
        case 'C':
            p_.fecha();
            aberto_ = false;
            aceita(true);
            return;
        case 'O':
            if (!aberto_ && taxa_ != 0u) { aberto_ = p_.abre(taxa_); aceita(aberto_); } else { recusa(); }
            return;
        case 'B': {
            uint32_t v = 0u;
            for (size_t i = 1u; i < n && i < 9u; ++i) { v = v * 10u + uint32_t(l_[i] - '0'); }
            bool ok = false;
            for (uint32_t t : kTaxas) { ok = ok || t == v; }
            if (ok && !aberto_) { taxa_ = v; aceita(true); } else { recusa(); }
            return;
        }
        case 'A': {
            if (aberto_) { recusa(); return; }
            char s[6] = {'A'};
            for (size_t i = 0u; i < 4u; ++i) { s[1u + i] = p_.autoteste(kTaxas[i]) ? '1' : '0'; }
            s[5] = '\r';
            p_.escreve(s, 6u);
            return;
        }
        case 'P': {
            if (aberto_) { recusa(); return; }
            bool r[10] = {};
            p_.pinos(r);
            char s[12] = {'P'};
            for (size_t i = 0u; i < 10u; ++i) { s[1u + i] = r[i] ? '1' : '0'; }
            s[11] = '\r';
            p_.escreve(s, 12u);
            return;
        }
        case 'L': {
            uint32_t v = 0u;
            bool ok = n >= 2u && n <= 4u;
            for (size_t i = 1u; ok && i < n; ++i) { ok = l_[i] >= '0' && l_[i] <= '9'; v = v * 10u + uint32_t(l_[i] - '0'); }
            ok = ok && v <= 255u;
            if (ok) { p_.luz(uint8_t(v)); }
            aceita(ok);
            return;
        }
        case 't': envia(n); return;
        default: recusa();
        }
    }

    void envia(size_t n)
    {
        Quadro q{};
        int v[21];
        bool ok = aberto_ && n >= 5u;
        for (size_t i = 1u; i < n; ++i) { v[i - 1u] = valor(l_[i]); ok = ok && v[i - 1u] >= 0; }
        if (!ok || v[0] > 7 || v[3] > 8 || n != 5u + 2u * size_t(v[3])) { recusa(); return; }
        q.id = uint32_t(v[0] << 8 | v[1] << 4 | v[2]);
        q.dlc = uint8_t(v[3]);
        for (uint8_t i = 0u; i < q.dlc; ++i) { q.data[i] = uint8_t(v[4 + 2 * i] << 4 | v[5 + 2 * i]); }
        if (p_.envia(q)) { p_.escreve("z\r", 2u); } else { p_.escreve("\a", 1u); }
    }

    Placa &p_;
    char l_[21];
    size_t n_ = 0u;
    uint32_t taxa_ = 0u;
    bool aberto_ = false;
};
