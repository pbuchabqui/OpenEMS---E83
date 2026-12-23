/*
 * Simulacao no host: embreagem acionada durante o corte de desaceleracao. Usa o codigo real do corte e da medida de
 * queda (fuel_calc.cpp com o patch 0010), com os dentes entregues por misfire_on_tooth num tick de 1 ms e o corte
 * decidido a cada 2 ms com a rotacao do ultimo dente, como na E83. Uso: ./run.sh
 *
 * CRITERIO, fixado antes de rodar: a saida por queda (C) vale a pena se, com algum valor, (1) reduzir as mortes ou
 * subir em 50 rpm ou mais a rotacao minima media dos casos em que o corte atual (B) cai abaixo da lenta, e (2) perder
 * menos tempo de corte que a alternativa simples (D, rotacoes de entrada e saida mais altas) que de a mesma minima.
 *
 * Referencias: A sem corte (o melhor possivel); B corte atual (T = 0); C antecedencia T; D T = 0 com entrada e saida
 * elevadas. Modelo: virabrequim com inercia J so do motor depois da embreagem (antes, a rotacao e imposta pela
 * transmissao); compressao por cilindro; atrito Td x (0,7 + 0,3 x rpm/850); com a borboleta fechada o ar por ciclo e
 * inversamente proporcional a rotacao, com atraso de coletor de 0,15 s, mais uma reserva de lenta abaixo de 850 rpm;
 * cada cilindro so queima se a injecao, `lead` graus antes do PMS, ja era sem corte; a primeira queima apos o corte
 * vale `first` (filme de parede vazio). Morre abaixo de 400 rpm.
 *
 * Limites: parametros inventados dentro de faixas plausiveis, sem dado de motor; o controle de lenta e a borboleta
 * reais nao sao simulados. Serve para comparar as quatro opcoes, nao para calibrar.
 */
#include "drv/ckp.h"
#include "engine/calibration.h"
#include "engine/engine_config.h"
#include "engine/fuel_calc.h"
#include "engine/misfire_detect.h"
#include "engine/oem_cal.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

// Contadores de diagnostico que o main define.
uint32_t g_dbg_rev_limit_trips = 0u, g_dbg_rev_limit_rpm_x10 = 0u, g_dbg_rev_limit_rpm_max = 0u;

using namespace ems::engine;

namespace {
constexpr double kIdle = 850.0, kStall = 400.0;
constexpr double kRad = M_PI / 180.0;

struct Case {
    double J = 0.18, Td = 30, reserve = 0.4, first = 1.0, press_rpm = 2000, press_delay = 0.0;
    int lead = 540;
    double gear_rate = 200.0;    // queda engatada, rpm/s
    double osc_rpm = 0, osc_hz = 0;
    bool clutch = true;          // false: fica engatado ate end_rpm
    double end_rpm = 900.0;
    bool free_from_start = false;
};
struct Var { bool cut = true; uint8_t look = 0; int raise = 0; };
struct Res {
    double min_rpm = 1e9, cut_s = 0.0, first_exit_rpm = 0.0, idle_end = 0.0;
    bool dead = false;
    int entries = 0, exits = 0;
};

Res run(const Case& c, const Var& v) {
    static const uint32_t base_entry = decel_cut_entry_rpm_x10, base_exit = decel_cut_exit_rpm_x10;
    decel_cut_entry_rpm_x10 = base_entry + v.raise * 10;
    decel_cut_exit_rpm_x10 = base_exit + v.raise * 10;
    oem_decel_fall_lookahead_ms10 = v.look;
    fuel_decel_fall_on_tooth(false, 0u, 0u);
    fuel_decel_cut_reset();
    misfire_init();

    constexpr double kGear = 4.0;                                  // s engatado antes da embreagem
    const double start = c.press_rpm + c.gear_rate * kGear;
    double rpm = c.free_from_start ? c.press_rpm : start;
    double w = rpm * M_PI / 30.0, t = 0.0, ang = 0.0, p = kIdle / rpm;
    double next_tick = 0.001, next_calc = 0.002, t_edge = 0.0, last_rpm = rpm, after = 0.0;
    bool cut = false, injected[4] = {true, true, true, true}, queued[4] = {true, true, true, true}, weak[4] = {false, false, false, false};
    std::vector<ems::drv::CkpSwSnapshot> pending;
    double terr[60];
    for (int i = 0; i < 60; ++i) terr[i] = 0.3 * ((i * 7) % 11 - 5) / 5.0;
    Res r;
    int ideg = 0;
    while (true) {
        const bool clutch_in = c.free_from_start || (c.clutch && t >= kGear + c.press_delay);
        double tq = 0.0;
        for (int cyl = 0; cyl < 4; ++cyl) {
            const int tdc = cfg::cyl_tdc_deg(cyl);
            const int rel = (ideg - tdc + 1440) % 720;
            // No PMS de combustao vale o que foi decidido `lead` graus antes; a decisao do ciclo seguinte e tomada
            // depois (nesta ordem, para lead = 720 cair no proprio PMS).
            if (rel == 0) { injected[cyl] = queued[cyl]; if (!injected[cyl]) weak[cyl] = true; }
            if (rel == (720 - c.lead % 720) % 720) queued[cyl] = !cut;
            const double s = std::sin(rel * kRad);
            if (rel < 180 && injected[cyl]) tq += (weak[cyl] ? c.first : 1.0) * c.Td * p * (M_PI / 2.0) * s;
            if (rel < 180) tq += 30.0 * s;
            if (rel >= 540) tq -= 30.0 * std::sin((rel - 540) * kRad);
            if (rel == 180 && injected[cyl]) weak[cyl] = false;
        }
        const double dt = kRad / w;
        if (clutch_in) {
            const double drag = c.Td * (0.7 + 0.3 * rpm / kIdle);
            w += (tq - drag) / c.J * dt;
            after += dt;
        } else {
            const double mean = start - c.gear_rate * t + c.osc_rpm * std::sin(2.0 * M_PI * c.osc_hz * t);
            w = mean * M_PI / 30.0;
        }
        if (w < 1.0) w = 1.0;
        rpm = w * 30.0 / M_PI;
        double p_ss = kIdle / rpm;
        if (rpm < kIdle) p_ss *= 1.0 + std::min(c.reserve, 3.0 * (kIdle - rpm) / kIdle);
        p += (std::min(p_ss, 2.5) - p) * std::min(1.0, dt / 0.15);
        t += dt;
        if (cut) r.cut_s += dt;
        if (clutch_in) r.min_rpm = std::min(r.min_rpm, rpm);

        ang += 1.0;
        ideg = (ideg + 1) % 720;
        const int in_rev = ideg % 360;
        if (in_rev % 6 == 0) {
            const int ti = in_rev / 6;
            if (ti < 58) {
                const double edge = t + terr[ti] * kRad / w;
                if (t_edge > 0.0) {
                    ems::drv::CkpSwSnapshot s{};
                    s.state = ems::drv::SyncState::FULL_SYNC;
                    s.tooth_index = static_cast<uint16_t>(ti);
                    s.phase_A = ideg < 360;
                    s.tooth_period_ns = static_cast<uint32_t>((edge - t_edge) / (ti == 0 ? 3.0 : 1.0) * 1e9);
                    pending.push_back(s);
                }
                t_edge = edge;
            }
        }
        if (t >= next_tick) {
            next_tick += 0.001;
            for (const auto& s : pending) {
                ems::drv::misfire_on_tooth(s);
                last_rpm = 1e9 / s.tooth_period_ns;
            }
            pending.clear();
        }
        if (t >= next_calc) {
            next_calc += 0.002;
            if (v.cut) {
                fuel_decel_cut_notify_time(static_cast<uint32_t>(t * 1000.0));
                const bool now = fuel_decel_cut_update(static_cast<uint32_t>(last_rpm * 10.0), 0u, 800);
                if (now && !cut) ++r.entries;
                if (!now && cut) { if (++r.exits == 1) r.first_exit_rpm = last_rpm; }
                cut = now;
                misfire_set_all_inhibit(cut);
            }
        }
        if (rpm < kStall && clutch_in) { r.dead = true; r.min_rpm = 0.0; break; }
        if (clutch_in && after > 3.0) break;
        if (!clutch_in && !c.clutch && start - c.gear_rate * t < c.end_rpm) break;
    }
    r.idle_end = rpm;
    misfire_set_all_inhibit(false);
    decel_cut_entry_rpm_x10 = base_entry;
    decel_cut_exit_rpm_x10 = base_exit;
    return r;
}

struct Name { const char* name; Var v; };
const Name kVars[] = {
    {"A  sem corte", {false, 0, 0}},      {"B  corte atual", {true, 0, 0}},
    {"C  T=100 ms", {true, 10, 0}},       {"C  T=200 ms", {true, 20, 0}},
    {"C  T=300 ms", {true, 30, 0}},       {"C  T=400 ms", {true, 40, 0}},
    {"C  T=500 ms", {true, 50, 0}},       {"D  +100 rpm", {true, 0, 100}},
    {"D  +200 rpm", {true, 0, 200}},      {"D  +300 rpm", {true, 0, 300}},
};
}  // namespace

int main() {
    // Conferencias do modelo.
    Case m; m.free_from_start = true; m.press_rpm = 850;
    printf("modelo: lenta sem corte termina em %.0f rpm\n", run(m, {false, 0, 0}).idle_end);
    m.press_rpm = 2000; m.clutch = false; m.free_from_start = false; m.end_rpm = 900;
    printf("modelo: engatado, T=0, sai do corte em %.0f rpm\n", run(m, {true, 0, 0}).first_exit_rpm);

    std::vector<Case> cases;
    for (double J : {0.12, 0.18, 0.25})
        for (double Td : {20.0, 35.0, 50.0})
            for (int lead : {360, 540, 720})
                for (double first : {1.0, 0.3})
                    for (double reserve : {0.2, 0.6})
                        for (double rpm : {1250.0, 1400.0, 1600.0, 2000.0, 2500.0})
                            for (double delay : {0.0, 0.017}) {
                                Case c; c.J = J; c.Td = Td; c.lead = lead; c.first = first; c.reserve = reserve;
                                c.press_rpm = rpm; c.press_delay = delay;
                                cases.push_back(c);
                            }
    // Com o corte permanente o motor tem de morrer em todos os casos; senao o corte nao esta cortando.
    for (const Case& c : cases) {
        if (!run(c, {true, 0, -1200}).dead) { printf("FALHA do modelo: corte permanente nao matou (lead %d)\n", c.lead); return 1; }
    }
    printf("modelo: corte permanente mata o motor nos %zu casos\n", cases.size());
    std::vector<double> base, none;
    for (const Case& c : cases) { none.push_back(run(c, kVars[0].v).min_rpm); base.push_back(run(c, kVars[1].v).min_rpm); }
    double lost_base[2] = {0, 0};
    // Tabela por lead. "baixos": B abaixo da lenta (criterio original). "afundam": B 50 rpm ou mais abaixo de A
    // (medida criada DEPOIS de ver a primeira rodada, porque nos baixos A - B era menor que 50 e nada podia passar).
    for (int lead : {0, 360, 540, 720}) {
        int low = 0, deep = 0, total = 0;
        double a_low = 0, b_low = 0;
        for (size_t i = 0; i < cases.size(); ++i) {
            if (lead != 0 && cases[i].lead != lead) continue;
            ++total;
            if (base[i] < kIdle) { ++low; a_low += none[i]; b_low += base[i]; }
            deep += none[i] - base[i] >= 50.0;
        }
        printf("\n%s %d: %d casos; %d baixos (teto do ganho, A - B: %.0f rpm); %d afundam\n", lead ? "lead" : "todos, lead",
               lead, total, low, low ? (a_low - b_low) / low : 0.0, deep);
        printf("%-16s %6s %9s %9s %9s %5s %5s %9s\n", "", "mortes", "min media", "baixos", "afundam", "pior", "< 600", "reentrada");
        for (const Name& n : kVars) {
            int dead = 0, below = 0, re = 0;
            double sum = 0, sum_low = 0, sum_deep = 0, worst = 1e9;
            for (size_t i = 0; i < cases.size(); ++i) {
                if (lead != 0 && cases[i].lead != lead) continue;
                const Res r = run(cases[i], n.v);
                dead += r.dead;
                sum += r.min_rpm;
                worst = std::min(worst, r.min_rpm);
                if (base[i] < kIdle) sum_low += r.min_rpm;
                if (none[i] - base[i] >= 50.0) sum_deep += r.min_rpm;
                below += r.min_rpm < 600.0;
                re += r.entries > 1;
            }
            printf("%-16s %6d %9.0f %9.0f %9.0f %5.0f %5d %9d\n", n.name, dead, sum / total, low ? sum_low / low : 0.0,
                   deep ? sum_deep / deep : 0.0, worst, below, re);
        }
    }
    printf("\n%-16s %14s %14s | %s\n", "", "corte perdido", "corte perdido", "saidas falsas");
    printf("%-16s %14s %14s | %s\n", "", "engatado lento", "frenagem", "(oscilacao)");
    for (const Name& n : kVars) {
        double cut[2];
        for (int k = 0; k < 2; ++k) {
            Case g; g.clutch = false; g.gear_rate = k == 0 ? 200.0 : 1000.0; g.press_rpm = 2500; g.end_rpm = 900;
            cut[k] = run(g, n.v).cut_s;
        }
        if (n.v.cut && n.v.look == 0 && n.v.raise == 0) { lost_base[0] = cut[0]; lost_base[1] = cut[1]; }
        int osc = 0, osc_runs = 0;
        for (double amp : {20.0, 50.0})
            for (double hz : {3.0, 6.0}) {
                for (double mean : {1500.0, 1800.0}) {
                    Case g; g.clutch = false; g.gear_rate = 20.0; g.press_rpm = mean; g.osc_rpm = amp; g.osc_hz = hz;
                    g.end_rpm = mean - 100.0;
                    osc += run(g, n.v).exits;
                    ++osc_runs;
                }
            }
        printf("%-16s", n.name);
        if (n.v.cut) printf(" %12.2f s %12.2f s | %d em %d\n", lost_base[0] - cut[0], lost_base[1] - cut[1], osc, osc_runs);
        else printf(" %14s %14s |\n", "-", "-");
    }
}
