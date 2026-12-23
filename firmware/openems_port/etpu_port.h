#pragma once
/*
 * Extras do adaptador eTPU da E83 fora do contrato do OpenEMS (diagnostico de bancada).
 */
#include <cstdint>

extern "C" {

// Prime no estilo MS42 (etpu_port.cpp, ecu_sched_fire_prime_pulse).
struct E83PrimeDiag {
    uint32_t fired;      // pulsos disparados
    uint32_t refused;    // pedido recusado: sem meio sincronismo, FULL_SYNC, prime ativo, polaridade, mascara vazia
    uint32_t backstop;   // pulso terminado pela retaguarda (ecu_sched_watchdog_poll) e nao pelo eMIOS
    uint32_t skipped;    // pedidos de bancada ignorados (pads nao confirmados, teste de saidas)
    uint8_t last_mask;   // cilindros do ultimo prime (bit c = cilindro c do OpenEMS)
    uint8_t active_mask; // cilindros com o injetor aberto agora
};
void e83_prime_diag(E83PrimeDiag* out);
// Significado do nivel do came na falha (e83::port::PrimeCamLevel: 0 = desconhecido -> os 4; 1 = alto e PHASE_A;
// 2 = alto e PHASE_B). Padrao kPrimeCamLevel do etpu_port.cpp; so mudar com o came medido (came de nivel).
void e83_prime_set_cam_level(uint8_t level);

// Dentes para o sensors_on_tooth do OpenEMS: enable uma vez, depois do sensors_init; tick a cada 1 ms
// (e83_tick_hook).
void e83_sensor_teeth_enable(void);
void e83_sensor_teeth_tick(void);

}  // extern "C"
