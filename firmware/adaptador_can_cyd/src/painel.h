/* Tela e toque do CYD, numa tarefa propria no nucleo 0. Ela so le g_estado e deixa pedidos em g_pedido: quem mexe no CAN e
 * sempre o loop(). Nada daqui escreve na serial, que e do protocolo com o PC. */
#pragma once
#include <atomic>
#include <stdint.h>

#include "diagnostico.h"

enum class Modo : uint32_t { Parado, Testando, Medindo };
enum class Pedido : uint32_t { Nenhum, Testar, Medir, Parar };

struct Estado {
    std::atomic<Modo> modo{Modo::Parado};
    std::atomic<Diag> diag{Diag::Nenhum};
    std::atomic<uint32_t> taxa{0u};                 /* 0 = canal fechado */
    std::atomic<uint32_t> tx{0u}, rx{0u}, tec{0u}, rec{0u}, bus_off{0u};
    std::atomic<uint32_t> testes[4] = {}, bons[4] = {};
    std::atomic<uint32_t> resta_s{0u};
    std::atomic<uint32_t> luz{128u};
};

extern Estado g_estado;
extern std::atomic<Pedido> g_pedido;

void painel_inicia();

#ifdef E83_CAPTURA
extern std::atomic<bool> g_captura;          /* devolve pela serial a imagem lida do painel */
extern std::atomic<int32_t> g_toque_falso;   /* x * 1000 + y */
#endif
