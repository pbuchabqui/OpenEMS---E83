// Modelo de host das janelas de dente da funcao CRANK do eTPU numa roda 60-2, alimentado com rotacao de partida.
//
// E um modelo de comportamento, escrito a partir da AN4907 e da leitura da funcao da NXP, para escolher as razoes de
// etpu_e83_cfg.h. NAO e o microcodigo: o que roda no chip nao e exercitado aqui, e a amplitude real da partida deste
// motor nao foi medida.
//
// Regras modeladas. P e o periodo de referencia (o ultimo dente; depois da falha, o periodo da falha / 3). A borda
// so e vista com a janela aberta; a primeira vista e o dente.
//   contando:           janela P(1 -/+ normal)
//   atraves da falha:   abre em P(1 - normal), fecha em P(3 + atraves)
//   depois da falha:    P(1 -/+ depois_falha)
//   sem dente, contando: entra um dente virtual um P adiante; o seguinte usa P(1 -/+ depois_timeout); outra falta = stall
//   sem dente no dente antes da falha, na falha ou depois dela: perde o sincronismo
//   falha: periodo x gap_ratio > periodo anterior (e o inverso no dente seguinte, ao confirmar a primeira)
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "etpu_e83_cfg.h"

namespace {

struct Ratios { double gap, normal, across, after_gap, after_timeout; };
constexpr Ratios kCfg{CRANK_GAP_RATIO, CRANK_WIN_RATIO_NORMAL, CRANK_WIN_RATIO_ACROSS_GAP,
                      CRANK_WIN_RATIO_AFTER_GAP, CRANK_WIN_RATIO_AFTER_TIMEOUT};

struct Edge { double t; int index; };   // index: 1..58 contado da falha; 0 = ruido

// --- Rotacao -------------------------------------------------------------------------------------------------------
// Energia potencial das 4 compressoes (mola de gas, taxa 10:1, expoente 1,3), periodo de 180 graus, 0..1.
double cylinder_work(double deg_from_tdc) {
    const double v = 1.0 + 9.0 * 0.5 * (1.0 - std::cos(deg_from_tdc * M_PI / 180.0));   // volume / volume morto
    // trabalho sobre o gas do ponto morto inferior (volume 10, pressao 1) ate v, menos o do carter
    return 10.0 * (std::pow(10.0 / v, 0.3) - 1.0) / 0.3 - (10.0 - v);
}
double compression_exact(double deg) {
    double x = std::fmod(deg, 180.0);
    if (x < 0.0) { x += 180.0; }
    const double u = cylinder_work(x) + cylinder_work(x - 180.0);   // um expande, outro comprime
    const double top = cylinder_work(0.0) + cylinder_work(-180.0);
    const double bottom = cylinder_work(90.0) + cylinder_work(-90.0);
    return (u - bottom) / (top - bottom);   // 1 no PMS (rotacao minima), 0 no meio do curso
}

double compression_shape(double deg) {   // tabela de 0,25 grau: a conta exata pesa nas varreduras
    static const std::vector<double> table = [] {
        std::vector<double> v(720u);
        for (size_t i = 0u; i < v.size(); ++i) { v[i] = compression_exact(0.25 * static_cast<double>(i)); }
        return v;
    }();
    double x = std::fmod(deg, 180.0);
    if (x < 0.0) { x += 180.0; }
    return table[static_cast<size_t>(x * 4.0) % 720u];
}

struct Profile {
    double rpm = 250.0;        // rotacao maxima do ciclo de partida
    double q = 1.0;            // rotacao minima / maxima
    bool gas = true;           // false = senoide
    double phase = 0.0;        // PMS em relacao a falha, graus
    double rest_deg = 0.0;     // saida do repouso: graus ate a rotacao plena
    double fire_at = -1.0;     // primeira combustao: angulo em que comeca a acelerar
    double fire_rpm = 0.0;     // ...ate esta rotacao em 180 graus
    double jitter = 0.0;       // erro de borda, fracao do periodo
    int noise_rev = -1;        // volta que recebe uma borda falsa (-1 = nenhuma)
};

double speed(const Profile& p, double deg) {   // graus/s
    const double top = p.rpm * 6.0, low = top * p.q;
    double w;
    if (p.gas) {
        const double s = compression_shape(deg - p.phase);
        w = std::sqrt(top * top - s * (top * top - low * low));
    } else {
        const double mean = 0.5 * (top + low), amp = 0.5 * (top - low);
        w = mean - amp * std::cos(2.0 * (deg - p.phase) * M_PI / 180.0);
    }
    if (p.fire_at >= 0.0 && deg > p.fire_at) {
        const double x = std::fmin(1.0, (deg - p.fire_at) / 180.0);
        const double k = 0.5 * (1.0 - std::cos(x * M_PI));   // fire_at e um PMS: o pistao mal se move no inicio
        const double target = p.fire_rpm * 6.0;
        w = std::sqrt(w * w + k * (target * target));
    }
    if (p.rest_deg > 0.0 && deg < p.rest_deg) { w *= std::sqrt((deg + 2.0) / (p.rest_deg + 2.0)); }
    return w;
}

unsigned g_seed = 1u;
double uniform() {   // deterministico
    g_seed = g_seed * 1103515245u + 12345u;
    return static_cast<double>((g_seed >> 8) & 0xFFFFu) / 65536.0;
}

// Bordas de `revs` voltas a partir do angulo start_deg (0 = primeiro dente depois da falha).
std::vector<Edge> make_edges(const Profile& p, double start_deg, int revs, unsigned seed) {
    g_seed = seed;
    std::vector<Edge> out;
    double t = 0.0, deg = 0.0;
    const double step = 0.25;
    double last_period = 0.0, last_t = 0.0;
    const int total = revs * 1440;
    int noise_slot = -1;
    for (int i = 0; i < total; ++i) {
        const double wheel = std::fmod(start_deg + deg, 360.0);
        const int step_in_rev = i % 1440;
        if (step_in_rev == 0) { noise_slot = (i / 1440 == p.noise_rev) ? static_cast<int>(uniform() * 1440.0) : -1; }
        const double next = deg + step;
        const double dt = step / speed(p, deg + 0.5 * step);
        if (step_in_rev == noise_slot) { out.push_back({t + dt * uniform(), 0}); }
        // dente quando o angulo da roda cruza um multiplo de 6; os dois ultimos da volta faltam.
        const double a = wheel, b = wheel + step;
        const double k = std::ceil(a / 6.0 - 1e-9);
        if (k * 6.0 < b - 1e-9) {
            const int tooth = static_cast<int>(k) % 60;
            if (tooth < 58) {
                double te = t + (k * 6.0 - a) / step * dt;
                if (last_t > 0.0) { last_period = te - last_t; }
                last_t = te;
                te += p.jitter * last_period * (2.0 * uniform() - 1.0);
                out.push_back({te, tooth + 1});
            }
        }
        t += dt;
        deg = next;
    }
    return out;
}

// --- CRANK ---------------------------------------------------------------------------------------------------------
struct Result {
    bool synced = false;
    int lost = 0;          // perdas de sincronismo depois de achado
    int miscounted = 0;    // dentes aceitos com contagem errada
    bool ok() const { return synced && lost == 0 && miscounted == 0; }
};

enum class St { BLANK, FIRST, SECOND, TEST_GAP, VERIFY, COUNTING, COUNTING_TIMEOUT, BEFORE_GAP, AFTER_GAP };

Result run(const Ratios& r, const std::vector<Edge>& edges) {
    Result res;
    St st = St::BLANK;
    double last = 0.0, period = 0.0, open = 0.0, close = 1e9, blank_until = -1.0;
    int blank_teeth = 5, count = 0;
    size_t i = 0u;
    auto window = [&](double around, double ratio) { open = around - ratio * period; close = around + ratio * period; };
    auto across = [&]() { open = last + period * (1.0 - r.normal); close = last + period * (3.0 + r.across); };
    auto reset = [&](double now) { st = St::FIRST; open = now; close = 1e9; };
    auto lose = [&](double now) { if (res.synced) { ++res.lost; } reset(now); };
    while (i < edges.size()) {
        const Edge& e = edges[i];
        if (e.t > close) {   // janela fechou sem dente
            const double now = close;
            switch (st) {
            case St::COUNTING:
                st = St::COUNTING_TIMEOUT;
                last += period;
                ++count;
                if (count == 57) { st = St::BEFORE_GAP; }
                window(last + period, r.after_timeout);
                break;
            case St::SECOND: case St::TEST_GAP: case St::VERIFY: reset(now); break;
            default: lose(now); break;
            }
            continue;
        }
        ++i;
        if (st == St::BLANK) {
            if (blank_until < 0.0) { blank_until = e.t + 0.010; continue; }
            if (e.t < blank_until) { continue; }
            if (--blank_teeth <= 0) { reset(e.t); }
            continue;
        }
        if (e.t < open) { continue; }   // antes da janela: o canal nao ve
        const double t = e.t, d = t - last;
        last = t;
        switch (st) {
        case St::FIRST:
            st = St::SECOND; open = t; close = t + 0.050;
            break;
        case St::SECOND:
            period = d; st = St::TEST_GAP; open = t; close = t + period * (3.0 + r.across);
            break;
        case St::TEST_GAP:
            if (r.gap * d > period) { st = St::VERIFY; period = d; window(t + d / 3.0, 0.0);
                                      open = t + d / 3.0 * (1.0 - r.after_gap); close = t + d / 3.0 * (1.0 + r.after_gap); }
            else { period = d; across(); }
            break;
        case St::VERIFY:
            if (r.gap * period > d) {
                st = St::COUNTING; period = d; count = 2; res.synced = true;
                if (e.index != count) { ++res.miscounted; }
                window(t + d, r.normal);
            } else { st = St::TEST_GAP; period = d; across(); }
            break;
        case St::COUNTING_TIMEOUT:
        case St::COUNTING:
            period = d; ++count;
            if (e.index != count) { ++res.miscounted; }
            st = (count == 57) ? St::BEFORE_GAP : St::COUNTING;
            window(t + d, r.normal);
            break;
        case St::BEFORE_GAP:
            period = d; ++count;
            if (e.index != count) { ++res.miscounted; }
            st = St::AFTER_GAP; across();
            break;
        case St::AFTER_GAP:
            if (r.gap * d > period) {
                period = d / 3.0; count = 1;
                if (e.index != count) { ++res.miscounted; }
                st = St::COUNTING_TIMEOUT;
                open = t + period * (1.0 - r.after_gap); close = t + period * (1.0 + r.after_gap);
            } else { lose(t); }
            break;
        case St::BLANK: break;
        }
    }
    return res;
}

// --- Envelopes -----------------------------------------------------------------------------------------------------
struct Tally { int cases = 0, bad = 0; };

// Partida em regime: q e formato dados, todas as posicoes do PMS em relacao a falha.
Tally steady(const Ratios& r, double q, bool gas, double jitter) {
    Tally y;
    for (int ph = 0; ph < 180; ph += 2) {
        Profile p; p.q = q; p.gas = gas; p.phase = ph; p.jitter = jitter;
        for (double start : {17.0, 131.0, 250.0}) {
            ++y.cases;
            if (!run(r, make_edges(p, start, 8, 7u + static_cast<unsigned>(ph))).ok()) { ++y.bad; }
        }
    }
    return y;
}
// Saida do repouso, e depois a primeira combustao.
Tally start_up(const Ratios& r, double q, bool gas, double fire_rpm, double jitter) {
    Tally y;
    for (int ph = 0; ph < 180; ph += 6) {
        for (int start = 0; start < 360; start += 30) {
            Profile p; p.q = q; p.gas = gas; p.phase = ph; p.jitter = jitter; p.rest_deg = 270.0;
            if (fire_rpm > 0.0) { p.fire_at = 1800.0 + ph; p.fire_rpm = fire_rpm; }
            ++y.cases;
            if (!run(r, make_edges(p, start, 8, 11u + static_cast<unsigned>(start))).ok()) { ++y.bad; }
        }
    }
    return y;
}
// Uma borda falsa numa volta qualquer depois de achado o sincronismo, rotacao quase lisa: quantas falham.
Tally noisy(const Ratios& r) {
    Tally y;
    for (int s = 0; s < 400; ++s) {
        Profile p; p.q = 0.8; p.noise_rev = 3 + s % 4; p.phase = s % 180;
        ++y.cases;
        if (!run(r, make_edges(p, 17.0, 8, 1000u + static_cast<unsigned>(s))).ok()) { ++y.bad; }
    }
    return y;
}

double lowest_q(const Ratios& r, bool gas, double jitter) {   // menor q sem falha, descendo de 1
    double best = 1.01;
    for (int k = 100; k >= 15; k -= 5) {
        if (steady(r, k / 100.0, gas, jitter).bad != 0) { break; }
        best = k / 100.0;
    }
    return best;
}

void report(const char* name, const Ratios& r) {
    const Tally n = noisy(r);
    int rest = 0, fire = 0, hard = 0, rest_n = 0, fire_n = 0;
    for (double q : {0.6, 0.5, 0.4}) {
        const Tally a = start_up(r, q, true, 0.0, 0.02), b = start_up(r, q, true, 700.0, 0.02);
        hard += start_up(r, q, true, 1000.0, 0.02).bad;
        rest += a.bad; rest_n += a.cases; fire += b.bad; fire_n += b.cases;
    }
    std::printf("  repouso %d/%d, combustao 700 %d/%d, 1000 %d falham |", rest, rest_n, fire, fire_n, hard);
    std::printf("%-10s normal %.2f atraves %.2f depois %.2f timeout %.2f | q min: senoide %.2f, compressao %.2f, "
                "compressao+2%% %.2f | ruido: %d/%d falham\n",
                name, r.normal, r.across, r.after_gap, r.after_timeout, lowest_q(r, false, 0.0),
                lowest_q(r, true, 0.0), lowest_q(r, true, 0.02), n.bad, n.cases);
}

// Envelope que as razoes configuradas precisam cumprir. Devolve quantos criterios falharam.
// Escolha (grade em argv "grid <normal>"): entre os conjuntos sem falha na saida do repouso e na primeira combustao,
// a menor rotacao minima tolerada; empate, menos ruido. 0,95 atraves da falha ganharia um passo de 2 % e ficaria a
// 0,05 do teto, por isso 0,9. O limite de ruido foi fixado depois de ver o resultado: serve so contra regressao.
int envelope(const Ratios& r, bool print) {
    int failed = 0;
    auto need = [&](bool ok, const char* what) {
        if (!ok) { ++failed; if (print) { std::printf("FALHOU: %s\n", what); } }
    };
    need(r.across < 1.0, "atraves da falha abaixo de 1 (senao o segundo dente cabe na janela)");
    // CRANK_Window recebe a razao como fract24 com sinal; a janela atraves da falha usa a multiplicacao sem sinal.
    need(r.normal <= 0.5 && r.after_gap <= 0.5 && r.after_timeout <= 0.5, "normal, depois da falha e timeout ate 0,5");
    need(r.normal + r.after_timeout <= 1.0, "normal + depois de timeout <= 1 (senao um dente atrasado vira o seguinte)");
    const double slowest = 60.0 / (50.0 * 60.0) * TCR1_FREQ_HZ;   // ticks por dente a 50 rpm
    need((3.0 + r.across) * slowest < 8388608.0, "janela da falha cabe no TCR1 a 50 rpm");
    // Rotacao minima em fracao da maxima, com 2% de erro de borda.
    need(steady(r, 0.50, true, 0.02).bad == 0, "regime, compressao");
    need(steady(r, 0.40, false, 0.02).bad == 0, "regime, senoide");
    for (double q : {0.6, 0.5}) {
        need(start_up(r, q, true, 0.0, 0.02).bad == 0, "saida do repouso");
        need(start_up(r, q, true, 700.0, 0.02).bad == 0, "primeira combustao (700 rpm)");
        need(start_up(r, q, true, 1000.0, 0.02).bad == 0, "primeira combustao forte (1000 rpm)");
    }
    const Tally n = noisy(r);
    if (print) { std::printf("  uma borda falsa: %d/%d partidas falham\n", n.bad, n.cases); }
    need(n.bad * 100 <= n.cases * 36, "rejeicao a ruido: no maximo 36% das bordas falsas derrubam");
    return failed;
}

}  // namespace

int main(int argc, char** argv) {
    Profile check; check.q = 0.4;
    if (speed(check, 0.0) >= speed(check, 90.0) || std::fabs(speed(check, 0.0) / speed(check, 90.0) - 0.4) > 0.001) {
        std::printf("FALHOU: a rotacao minima tem de cair no PMS\n");
        return 1;
    }
    if (argc == 3) {   // grade: a regra de escolha esta no comentario de envelope()
        for (double n : {std::atof(argv[2])}) {
            for (double a : {0.5, 0.7, 0.8, 0.9, 0.95}) {
                for (double g : {0.2, 0.3, 0.4, 0.5}) {
                    const Ratios r{CRANK_GAP_RATIO, n, a, g, 0.5};
                    double gas = 1.01, sine = 1.01;
                    for (int k = 90; k >= 20; k -= 2) { if (steady(r, k / 100.0, true, 0.02).bad) { break; } gas = k / 100.0; }
                    for (int k = 90; k >= 20; k -= 2) { if (steady(r, k / 100.0, false, 0.02).bad) { break; } sine = k / 100.0; }
                    int rest = 0, f7 = 0, f10 = 0;
                    for (double q : {0.6, 0.5}) {
                        rest += start_up(r, q, true, 0.0, 0.02).bad;
                        f7 += start_up(r, q, true, 700.0, 0.02).bad;
                        f10 += start_up(r, q, true, 1000.0, 0.02).bad;
                    }
                    std::printf("n %.2f a %.2f g %.2f | q gas %.2f sen %.2f | rep %d f700 %d f1000 %d | ruido %d\n",
                                n, a, g, gas, sine, rest, f7, f10, noisy(r).bad);
                    std::fflush(stdout);
                }
            }
        }
        return 0;
    }
    if (argc > 4) {   // exploracao: normal atraves depois timeout
        const Ratios r{CRANK_GAP_RATIO, std::atof(argv[1]), std::atof(argv[2]), std::atof(argv[3]), std::atof(argv[4])};
        report("tentativa", r);
        return 0;
    }
    if (envelope(kCfg, true) != 0) { return 1; }
    // O proprio envelope tem de reprovar as razoes do demo, senao nao mede nada.
    if (envelope({0.6, 0.2, 0.5, 0.2, 0.5}, false) == 0) { std::printf("FALHOU: envelope aceita o demo\n"); return 1; }
    std::printf("janelas do CRANK (normal %.2f, atraves %.2f, depois %.2f, timeout %.2f): OK no modelo\n",
                kCfg.normal, kCfg.across, kCfg.after_gap, kCfg.after_timeout);
    return 0;
}
