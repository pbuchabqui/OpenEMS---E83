// Teste de host da camada pura do adaptador eTPU (etpu_port_math.h). Roda no PC (x86) e, se houver, no
// qemu-ppc (big-endian, 32 bits, como o e200z6). Saida: uma linha por falha e o total.
#include <cstdio>

#include "etpu_port_math.h"

using namespace e83::port;

static int g_fail = 0;
static int g_pass = 0;
#define EXPECT_EQ(a, b)                                                                                     \
    do {                                                                                                    \
        const long long va = static_cast<long long>(a), vb = static_cast<long long>(b);                     \
        if (va == vb) { ++g_pass; } else { ++g_fail; std::printf("FALHA %s:%d: %s = %lld, esperado %lld\n", \
                                                                 __FILE__, __LINE__, #a, va, vb); }         \
    } while (0)

int main() {
    // Tempo: razoes exatas e limites.
    EXPECT_EQ(tb_to_sched(32u), 25u);
    EXPECT_EQ(tb_to_sched(80000000ull), 62500000u);              // 1 s
    EXPECT_EQ(tb_to_sched((1ull << 37) + 32u) - tb_to_sched(1ull << 37), 25u);  // continua depois de 2^32 do TB
    EXPECT_EQ(sched_to_tcr1(62500u), 40000u);                    // 1 ms
    EXPECT_EQ(sched_to_tcr1(25u), 16u);
    EXPECT_EQ(sched_to_tcr1(0xFFFFFFFFu), kTcr1Max);             // satura em 24 bits, sem estouro de 32
    EXPECT_EQ(sched_to_tcr1(26214399u), 16777215u);              // maior valor exato (~0,42 s)
    EXPECT_EQ(sched_to_tcr1(26214400u), kTcr1Max);
    EXPECT_EQ(us_to_tcr1(1000u), 40000u);
    EXPECT_EQ(us_to_tcr1(0xFFFFFFFFu), kTcr1Max);
    EXPECT_EQ(tcr1_to_ns(40000u), 1000000u);
    EXPECT_EQ(tcr1_to_ns(kTcr1Max), 419430375u);                 // cabe em 32 bits
    EXPECT_EQ(rpm_x10_from_tooth_tcr1(40000u), 10000u);          // 1000 rpm
    EXPECT_EQ(rpm_x10_from_tooth_tcr1(5000u), 80000u);           // 8000 rpm
    EXPECT_EQ(rpm_x10_from_tooth_tcr1(0u), 0u);
    EXPECT_EQ(rpm_x10_from_tooth_tcr1(kTcr1Max), 23u);           // ~2,4 rpm, sem divisao por zero
    EXPECT_EQ(rpm_x10_from_cycle_sched(7500000u), 10000u);       // 1000 rpm: 720 graus = 120 ms
    EXPECT_EQ(rpm_x10_from_cycle_sched(0u), 0u);
    EXPECT_EQ(rpm_x10_from_cycle_sched(1u), 0xFFFFFFFFu);         // 7,5e10 nao cabe: satura

    // Teto do dwell (tempo-limite do SPARK): 1,4 x o pedido, folga minima de 2 ms, limite de 9 ms.
    EXPECT_EQ(dwell_max_tcr1(0u), 80000u);                        // sem pedido: so a folga
    EXPECT_EQ(dwell_max_tcr1(us_to_tcr1(1000u)), 120000u);        // 1 ms -> 3 ms (folga)
    EXPECT_EQ(dwell_max_tcr1(us_to_tcr1(5000u)), 280000u);        // 5 ms -> 7 ms (empate)
    EXPECT_EQ(dwell_max_tcr1(us_to_tcr1(6300u)), 352800u);        // 6,3 ms -> 8,82 ms (proporcional)
    EXPECT_EQ(dwell_max_tcr1(us_to_tcr1(6500u)), 360000u);        // 9,1 ms -> limite de 9 ms
    EXPECT_EQ(dwell_max_tcr1(us_to_tcr1(8000u)), 360000u);        // teto do OpenEMS -> 9 ms
    EXPECT_EQ(dwell_max_tcr1(us_to_tcr1(10000u)), 360000u);       // acima: limite absoluto
    EXPECT_EQ(dwell_max_tcr1(kTcr1Max), 360000u);                 // sem estouro

    // Angulo.
    EXPECT_EQ(x10_to_tcr2(3600), 6000);                          // 360 graus
    EXPECT_EQ(x10_to_tcr2(7200), 12000);
    EXPECT_EQ(x10_to_tcr2(1), 2);                                // 1,67 -> 2
    EXPECT_EQ(x10_to_tcr2(-1), -2);
    EXPECT_EQ(x10_to_tcr2(-200), -333);                          // -20 graus (avanco minimo do OpenEMS)
    EXPECT_EQ(x10_to_tcr2(600), 1000);                           // 60 graus (avanco maximo)
    EXPECT_EQ(tcr2_to_x10(6000), 3600);
    EXPECT_EQ(tcr2_to_x10(1), 1);                                // 0,6 -> 1
    EXPECT_EQ(tcr2_to_x10(-1), -1);
    for (int32_t x = -7200; x <= 7200; ++x) {                    // ida e volta: erro de no maximo 1 (0,1 grau)
        const int32_t back = tcr2_to_x10(x10_to_tcr2(x));
        if (back - x > 1 || x - back > 1) { EXPECT_EQ(back, x); break; }
    }
    ++g_pass;
    EXPECT_EQ(tooth0_x10(0u, 0), 0);
    EXPECT_EQ(tooth0_x10(636u, 0), 6360);
    EXPECT_EQ(tooth0_x10(0u, -50), 7150);                        // fino negativo da a volta
    EXPECT_EQ(tooth0_x10(719u, 50), 40);
    EXPECT_EQ(output_shift_x10(6360, 6360), 0);
    EXPECT_EQ(output_shift_x10(6365, 6360), 5);
    EXPECT_EQ(output_shift_x10(6355, 6360), -5);
    EXPECT_EQ(output_shift_x10(10, 7190), 20);                   // atravessa 0
    EXPECT_EQ(output_shift_x10(3600, 0), 3600);
    EXPECT_EQ(output_shift_x10(3610, 0), -3590);
    EXPECT_EQ(spark_end_tcr2(100, 0, 0), 167);                   // 10 graus antes do PMS
    EXPECT_EQ(spark_end_tcr2(100, 300, 0), -333);                // retardo maximo de 30 graus: depois do PMS
    EXPECT_EQ(spark_end_tcr2(-200, 300, 0), -833);               // pior caso: -50 graus
    EXPECT_EQ(spark_end_tcr2(100, 0, 3600), 167 - 6000);         // deslocamento de 360: reduzido a (-360, 360]
    EXPECT_EQ(wrap_signed_rev(6000), 6000);
    EXPECT_EQ(wrap_signed_rev(6001), -5999);
    EXPECT_EQ(wrap_signed_rev(-6000), 6000);
    EXPECT_EQ(fuel_end_tcr2(380u, 0), 6333);                     // 380 graus, como o etpu_init.c
    EXPECT_EQ(fuel_end_tcr2(719u, 3600), 5983);                  // 1079 graus -> 359
    EXPECT_EQ(fuel_end_tcr2(0u, -5), 11992);                     // -0,5 grau -> 719,5
    EXPECT_EQ(phase_a_from_tcr2(0, 0), true);
    EXPECT_EQ(phase_a_from_tcr2(5999, 0), true);
    EXPECT_EQ(phase_a_from_tcr2(6000, 0), false);
    EXPECT_EQ(phase_a_from_tcr2(100, 10600), true);              // dente 0 em 636 graus: 6 graus = 90 depois dele
    EXPECT_EQ(phase_a_from_tcr2(10599, 10600), false);
    EXPECT_EQ(cam_edge_x10(0, 0), 0u);
    EXPECT_EQ(cam_edge_x10(1000, 0), 600u);                      // 60 graus depois do dente 0
    EXPECT_EQ(cam_edge_x10(7000, 0), 600u);                      // mesma posicao na outra volta
    EXPECT_EQ(cam_edge_x10(5999, 0), 3599u);
    EXPECT_EQ(cam_edge_x10(100, 10600), 900u);                   // dente 0 em 636 graus, borda em 6: 90 graus depois
    EXPECT_EQ(cam_edge_x10(100, 10600) <= 3599u, true);

    // Multi-spark: carga >= 3 ms, pausa de 1 grau, limite ATDC (18 graus) a partir da faisca principal.
    MsparkPlan m = mspark_plan(2u, 175000u, 18u, 100, 66667u);   // 600 rpm, 2,8 ms pedidos, 10 graus de avanco
    EXPECT_EQ(m.on_tcr1, 120000u);                                // sobe para 3 ms
    EXPECT_EQ(m.off_tcr1, 11111u);                                // 1 grau a 600 rpm
    EXPECT_EQ(m.count, 2u);                                       // 11,8 e 23,6 graus < 28
    m = mspark_plan(3u, 175000u, 18u, 100, 66667u);
    EXPECT_EQ(m.count, 2u);                                       // a 3a (35,4 graus) passaria do limite
    m = mspark_plan(3u, 175000u, 18u, 100, 40000u);               // 1000 rpm
    EXPECT_EQ(m.count, 1u);                                       // 19,0 graus < 28; 38,0 nao
    m = mspark_plan(3u, 175000u, 18u, 50, 40000u);                // retardo de 5 graus: janela 23
    EXPECT_EQ(m.count, 1u);
    m = mspark_plan(3u, 175000u, 18u, 100, 26667u);               // 1500 rpm: 1a extra em 28,0 graus = limite
    EXPECT_EQ(m.count, 0u);
    m = mspark_plan(2u, 250000u, 18u, 100, 66667u);               // 4 ms pedidos: mantidos
    EXPECT_EQ(m.on_tcr1, 160000u);
    EXPECT_EQ(m.count, 1u);                                       // passo de 4,28 ms = 15,4 graus; 2a em 30,8
    EXPECT_EQ(mspark_plan(2u, 175000u, 0u, 100, 66667u).count, 2u);   // limite 0 = 18 (padrao do OpenEMS)
    EXPECT_EQ(mspark_plan(2u, 175000u, 18u, -200, 66667u).count, 0u); // janela negativa
    EXPECT_EQ(mspark_plan(2u, 175000u, 18u, 100, 0u).count, 0u);      // sem periodo de dente
    EXPECT_EQ(mspark_plan(0u, 175000u, 18u, 100, 66667u).count, 0u);
    EXPECT_EQ(mspark_plan(9u, 175000u, 60u, 600, 400000u).count, 3u); // limitado a 3

    // Estado.
    EXPECT_EQ(sync_state_from_eng_pos(0u, false), 0u);
    EXPECT_EQ(sync_state_from_eng_pos(0u, true), 3u);
    EXPECT_EQ(sync_state_from_eng_pos(1u, true), 1u);
    EXPECT_EQ(sync_state_from_eng_pos(2u, false), 4u);
    EXPECT_EQ(sync_state_from_eng_pos(3u, false), 2u);
    EXPECT_EQ(sync_state_from_eng_pos(9u, false), 0u);
    EXPECT_EQ(tooth_index_from_counter(1u), 0u);
    EXPECT_EQ(tooth_index_from_counter(58u), 57u);
    EXPECT_EQ(tooth_index_from_counter(0u), 0u);
    EXPECT_EQ(tooth_index_from_counter(59u), 0u);

    // Came.
    const uint32_t one_rise[] = {kCamLogRising | 1234u};
    const uint32_t one_fall[] = {1234u};
    const uint32_t both[] = {kCamLogRising | 100u, 3100u};       // came de meia lua: sobe e desce na mesma volta
    const uint32_t two_rise[] = {kCamLogRising | 100u, kCamLogRising | 3100u};
    CamResult r = decode_cam_log(one_rise, 1u, false, 0, 0u);
    EXPECT_EQ(static_cast<int>(r.kind), static_cast<int>(CamDecode::kSync));
    EXPECT_EQ(r.tcr2_adjustment, 6000);                          // volta registrada = A; o log fecha no inicio da B
    r = decode_cam_log(one_rise, 1u, false, 0, 1u);
    EXPECT_EQ(r.tcr2_adjustment, 0);                             // came na B: o log fecha no inicio da A
    r = decode_cam_log(one_rise, 1u, false, 10600, 0u);
    EXPECT_EQ(r.tcr2_adjustment, 4600);                          // 10600 + 6000 mod 12000
    r = decode_cam_log(one_fall, 1u, false, 0, 0u);
    EXPECT_EQ(static_cast<int>(r.kind), static_cast<int>(CamDecode::kNoEdge));   // so desce: polaridade errada
    r = decode_cam_log(one_fall, 1u, true, 0, 0u);
    EXPECT_EQ(static_cast<int>(r.kind), static_cast<int>(CamDecode::kSync));
    r = decode_cam_log(both, 2u, false, 0, 0u);
    EXPECT_EQ(static_cast<int>(r.kind), static_cast<int>(CamDecode::kSync));      // 1 subida conta
    r = decode_cam_log(two_rise, 2u, false, 0, 0u);
    EXPECT_EQ(static_cast<int>(r.kind), static_cast<int>(CamDecode::kNoise));
    r = decode_cam_log(one_rise, 0u, false, 0, 0u);
    EXPECT_EQ(static_cast<int>(r.kind), static_cast<int>(CamDecode::kNoEdge));    // log vazio (came ausente)

    // Prime. Admissoes (PMS - 360): cil 3 em 0, cil 1 em 180, cil 0 em 360, cil 2 em 540 graus.
    EXPECT_EQ(prime_group_mask(0), 0x3);       // cil 3 abrindo agora fica fora: 1 (180) e 0 (360)
    EXPECT_EQ(prime_group_mask(10), 0x3);
    EXPECT_EQ(prime_group_mask(1800), 0x5);    // 0 e 2
    EXPECT_EQ(prime_group_mask(5399), 0xC);    // 2 (a 0,1 grau) e 3
    EXPECT_EQ(prime_group_mask(5400), 0xA);    // 3 e 1
    EXPECT_EQ(prime_group_mask(7000), 0xA);    // volta de 720: 3 (a 20 graus) e 1
    EXPECT_EQ(crank_angle_x10(6360, 0u, true), 6360);
    EXPECT_EQ(crank_angle_x10(6360, 0u, false), 2760);
    EXPECT_EQ(crank_angle_x10(6360, 57u, true), 2580);
    EXPECT_EQ(prime_mask(PrimeCamLevel::kUnknown, true, 6360, 0u), 0xF);
    EXPECT_EQ(prime_mask(PrimeCamLevel::kHighIsPhaseA, true, 6360, 0u), 0xA);    // 636 graus: 3 e 1
    EXPECT_EQ(prime_mask(PrimeCamLevel::kHighIsPhaseA, false, 6360, 0u), 0x5);   // 276 graus: 0 e 2
    EXPECT_EQ(prime_mask(PrimeCamLevel::kHighIsPhaseB, true, 6360, 0u), 0x5);
    EXPECT_EQ(prime_mask(PrimeCamLevel::kHighIsPhaseB, false, 6360, 0u), 0xA);

    // Pads do eTPU A (tabelas 6-69..6-86) e enderecos.
    EXPECT_EQ(pad_routes_etpua(116u, 1u, 2u), true);
    EXPECT_EQ(pad_routes_etpua(119u, 1u, 5u), true);
    EXPECT_EQ(pad_routes_etpua(181u, 2u, 2u), true);     // pad do eMIOS 2 com PA = 10
    EXPECT_EQ(pad_routes_etpua(116u, 2u, 2u), false);    // PA = 10 em PCR116 e o ETPUA14
    EXPECT_EQ(pad_routes_etpua(116u, 2u, 14u), true);
    EXPECT_EQ(pad_routes_etpua(126u, 1u, 12u), true);
    EXPECT_EQ(pad_routes_etpua(126u, 2u, 0u), false);
    EXPECT_EQ(pad_routes_etpua(145u, 1u, 31u), true);
    EXPECT_EQ(pad_routes_etpua(179u, 1u, 0u), false);    // PA = 01 ali e o eMIOS
    EXPECT_EQ(pad_routes_etpua(100u, 1u, 0u), false);
    EXPECT_EQ(siu_pcr_offset(114u), 0x124u);
    EXPECT_EQ(siu_pcr_offset(118u), 0x12Cu);
    EXPECT_EQ(siu_pcr_offset(179u), 0x1A6u);
    EXPECT_EQ(siu_gpdo_offset(114u), 0x672u);
    EXPECT_EQ(emios_uc_offset(15u, kEmiosCcr), 0x20Cu);
    EXPECT_EQ(emios_mcr_gpre(kEmiosDiv1us), 0x4F00u);
    EXPECT_EQ(pcr_pa(1u) | kPcrObe, 0x0600u);

    std::printf("test_etpu_port_math: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
