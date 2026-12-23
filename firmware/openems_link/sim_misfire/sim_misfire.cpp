/*
 * Simulacao no host do detector de falha de ignicao (misfire_detect.cpp com o patch 0009). Uso: ./run.sh [limiar]
 *
 * Modelo: virabrequim com inercia J (0,2 kg.m2, so o motor) integrado em passos de 0,25 grau; por cilindro,
 * combustao em meio seno nos 180 graus apos o PMS (media dos quatro = carga, em Nm indicados) e compressao e
 * expansao de amplitude 30 + 0,6 x carga Nm; carga resistente proporcional a rotacao ao quadrado; a falha remove
 * so a combustao. Roda 60-2 com erro fixo por dente (graus) e dente da falha dividido por 3, como o CKP publica.
 * jitter = desvio da forca de cada combustao; ramp = torque liquido como fracao da carga (+ acelera).
 * Sementes fixas: a mesma entrada da a mesma saida.
 *
 * Saidas: mapa rpm x carga da falha persistente de cada cilindro; rodadas sem falha com algum evento e com DTC;
 * falhas detectadas que nao chegaram a DTC.
 *
 * Limites: compara limiares DENTRO DO MODELO. Nao le dados gravados de motor, entao sozinho nao calibra o limiar.
 * Sem inercia do veiculo, torcao do virabrequim, inercia alternativa nem falha durante aceleracao.
 */
#include "drv/ckp.h"
#include "engine/engine_config.h"
#include "engine/misfire_detect.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
extern "C" uint8_t ecu_sched_get_ign_inhibit_mask(void) { return 0; }
extern "C" uint8_t ecu_sched_get_inj_inhibit_mask(void) { return 0; }
// O detector repassa os dentes para o corte de desaceleração, que este simulador não usa.
namespace ems::engine { void fuel_decel_fall_on_tooth(bool, uint16_t, uint32_t) noexcept {} }

struct Case {
    double rpm = 2000, load = 60 /*Nm indicados medios*/, comp = 60 /*Nm compressao*/, jitter = 0.05 /*sigma combustao*/;
    double tooth_err = 0.2 /*graus*/, ramp = 0 /*fracao de torque liquido (+acel, -desacel)*/, J = 0.2;
    int bad = -1, cycles = 120;
    unsigned trig = 0;
};
struct Res { unsigned ev[4]; double rpm_end; bool dtc; };

static Res run(const Case& c, unsigned seed = 1) {
    ems::engine::cfg::g_eng_cfg.trigger_tooth0_engine_deg = c.trig;
    ems::engine::misfire_init();
    std::mt19937 g(seed);
    std::normal_distribution<double> n(0.0, 1.0);
    std::uniform_real_distribution<double> u(-1.0, 1.0);
    double terr[60];
    for (double& e : terr) e = c.tooth_err * u(g);
    const double w0 = c.rpm * M_PI / 30.0;
    double w = w0, t = 0.0, t_prev = 0.0, gain[4] = {1, 1, 1, 1};
    bool have_prev = false;
    const double dth = 0.25;                      // graus
    const int per_tooth = 24, per_cycle = 2880;
    const int settle = 30;
    for (int cyc = 0; cyc < c.cycles + settle; ++cyc) {
        for (int i = 0; i < per_cycle; ++i) {
            const double ang = c.trig + i * dth;   // angulo de motor
            double tq = 0.0;
            for (int cyl = 0; cyl < 4; ++cyl) {
                const double rel = std::fmod(ang - ems::engine::cfg::cyl_tdc_deg(cyl) + 2880.0, 720.0);
                if (rel < dth) gain[cyl] = 1.0 + c.jitter * n(g);   // sorteia a forca no PMS do cilindro
                const double s = std::sin(rel * M_PI / 180.0);
                // combustao: meio seno em 0..180; media de cada cilindro em 720 graus = load/4
                const bool misfire = c.bad == cyl && cyc >= settle;
                if (rel < 180.0 && !misfire) tq += gain[cyl] * c.load * (M_PI / 2.0) * s;
                if (rel >= 540.0) tq += c.comp * std::sin((rel - 540.0) * M_PI / 180.0) * -1.0;  // compressao
                if (rel < 180.0) tq += c.comp * s;                                               // devolve
            }
            const double ramp = cyc >= settle ? c.ramp : 0.0;
            const double dw = (tq - c.load * ((w / w0) * (w / w0) - ramp)) / c.J;
            if (ramp != 0 && (w < 500.0 * M_PI / 30.0 || w > 7500.0 * M_PI / 30.0)) goto fim;
            const double dtime = dth * M_PI / 180.0 / w;
            w += dw * dtime;
            if (w < 20.0) w = 20.0;
            t += dtime;
            if ((i + 1) % per_tooth == 0) {
                const int pos = ((i + 1) / per_tooth) % 120;   // posicao do dente que fecha o intervalo
                const int ti = pos % 60;
                if (ti >= 58) continue;
                // erro do dente: desloca o instante da borda
                const double edge = t + terr[ti] * M_PI / 180.0 / w;
                if (have_prev && cyc >= settle) {
                    ems::drv::CkpSwSnapshot s{};
                    s.state = ems::drv::SyncState::FULL_SYNC;
                    s.tooth_index = ti;
                    s.phase_A = pos < 60;
                    const double p = (edge - t_prev) / (ti == 0 ? 3.0 : 1.0);
                    s.tooth_period_ns = static_cast<uint32_t>(p * 1e9);
                    ems::drv::misfire_on_tooth(s);
                }
                t_prev = edge;
                have_prev = true;
            }
        }
    }
fim:
    Res r{};
    for (int k = 0; k < 4; ++k) r.ev[k] = ems::engine::misfire_get_event_count(k);
    r.rpm_end = w * 30.0 / M_PI;
    for (int k = 0; k < 4; ++k) r.dtc |= ems::engine::misfire_fault_active(k);
    return r;
}
// 0 = nada; 1 = so o cilindro certo; 2 = culpou outro
static int verdict(const Case& c, const Res& r) {
    bool other = false, hit = false;
    for (int k = 0; k < 4; ++k) if (r.ev[k]) { if (k == c.bad) hit = true; else other = true; }
    return other ? 2 : (hit ? 1 : 0);
}
int main() {
    const unsigned trigs[] = {0, 90, 174, 330, 420, 660, 702};
    printf("limiar %lld por mil\n", static_cast<long long>(ems::engine::kMisfireDropPermille));
    printf("deteccao (C = certo nos 4 cilindros e %zu offsets do dente 0; . = nada; p = parcial; X = culpou outro)\n rpm\\carga Nm:", sizeof(trigs) / sizeof(trigs[0]));
    const double loads[] = {15, 40, 80, 150};
    for (double l : loads) printf("%6.0f", l);
    printf("\n");
    for (double rpm : {700., 900., 1200., 2000., 3000., 4000., 5000., 6500.}) {
        printf("%10.0f    ", rpm);
        for (double l : loads) {
            int ok = 0, wrong = 0, total = 0;
            for (unsigned tr : trigs)
                for (int bad = 0; bad < 4; ++bad) {
                    Case c; c.rpm = rpm; c.load = l; c.comp = 30 + l * 0.6; c.bad = bad; c.trig = tr; c.cycles = 60;
                    const int v = verdict(c, run(c, 7 + bad));
                    ok += v == 1; wrong += v == 2; ++total;
                }
            printf("%6s", wrong ? "X" : ok == total ? "C" : ok == 0 ? "." : "p");
        }
        printf("\n");
    }
    // sem falha: nada pode aparecer
    int runs = 0, fp = 0, dtc = 0, fp5 = 0, fpfast = 0, miss = 0, tot = 0;
    for (double rpm : {700., 900., 1200., 2000., 3000., 5000., 6500.})
        for (double l : loads)
            for (double jit : {0.05, 0.10})
                for (double ramp : {0.0, 0.5, -0.5})
                    for (unsigned tr : {0u, 174u, 420u})
                        for (double te : {0.2, 1.0}) {
                            Case c; c.rpm = rpm; c.load = l; c.comp = 30 + l * 0.6; c.jitter = jit; c.ramp = ramp; c.trig = tr; c.tooth_err = te;
                            c.cycles = ramp == 0 ? 120 : 30;
                            const Res r = run(c, 100 + runs);
                            ++runs;
                            if (r.ev[0] + r.ev[1] + r.ev[2] + r.ev[3]) {
                                ++fp;
                                dtc += r.dtc; fp5 += jit < 0.07; fpfast += rpm > 800;
                                if (fp < 0) printf("  FALSO rpm %.0f carga %.0f jit %.2f ramp %.1f trig %u err %.1f: %u %u %u %u\n", rpm, l, jit, ramp, tr, te, r.ev[0], r.ev[1], r.ev[2], r.ev[3]);
                            }
                        }
    printf("sem falha: %d rodadas, %d com evento (%d com jitter 5%%, %d acima de 800 rpm, %d com DTC)\n", runs, fp, fp5, fpfast, dtc);
    for (double rpm : {700., 900., 1200., 2000., 3000.})
        for (double l : loads)
            for (int bad = 0; bad < 4; ++bad) {
                Case c; c.rpm = rpm; c.load = l; c.comp = 30 + l * 0.6; c.bad = bad; c.cycles = 100;
                const Res r = run(c, 7 + bad);
                if (verdict(c, r) == 1) { ++tot; miss += !r.dtc; }
            }
    printf("com falha persistente detectada: %d casos, %d sem DTC\n", tot, miss);
}
