/* Leitura do comando P (protocolo.h) em poucas palavras, para a tela. Mesma ordem de explain() em tools/can_port.py. */
#pragma once
#include <stdint.h>

enum class Diag : uint32_t { Nenhum, Ok, Controlador, Queda, Lento, Trocados, RxSolto, TxSolto, Ocupado, Estranho };

constexpr uint32_t quatro(const bool *r) { return uint32_t(r[0]) << 3 | uint32_t(r[1]) << 2 | uint32_t(r[2]) << 1 | uint32_t(r[3]); }

constexpr Diag diagnostico(const bool (&r)[10])
{
    if (!r[0]) { return Diag::Controlador; }
    if (quatro(r + 1) == 0b1010u) { return r[9] ? Diag::Queda : Diag::Lento; }
    if (quatro(r + 5) == 0b1010u) { return Diag::Trocados; }
    if (quatro(r + 1) == 0b1100u) { return Diag::RxSolto; }
    if (quatro(r + 1) == 0b1111u) { return Diag::TxSolto; }
    if (quatro(r + 1) == 0b0000u) { return Diag::Ocupado; }
    return Diag::Estranho;
}

struct Texto { const char *a, *b; };

constexpr Texto texto(Diag d)
{
    switch (d) {
    case Diag::Nenhum:      return {"", ""};
    case Diag::Ok:          return {"Transceiver funcionando", ""};
    case Diag::Controlador: return {"ESP32 falhou sozinho", "Nao depende dos fios"};
    case Diag::Queda:       return {"Transceiver solta o sinal", "Ver 3V3, GND e capacitor do modulo"};
    case Diag::Lento:       return {"So funciona devagar", "Ver terminacao CANH-CANL e modulo"};
    case Diag::Trocados:    return {"CTX e CRX trocados", "CTX no GPIO22, CRX no GPIO27"};
    case Diag::RxSolto:     return {"Nada comanda o GPIO27", "Ver CRX, 3V3 e GND"};
    case Diag::TxSolto:     return {"GPIO27 ignora o GPIO22", "Ver CTX e curto CANH-CANL"};
    case Diag::Ocupado:     return {"CRX sempre em baixo", "Barramento ocupado ou defeito"};
    case Diag::Estranho:    return {"Leitura inesperada", "Conferir todos os fios"};
    }
    return {"", ""};
}
