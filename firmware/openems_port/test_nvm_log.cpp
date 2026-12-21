// Teste de host do log de registros da NVM (nvm_log.h) contra uma Flash falsa com as regras do MPC5565:
//   - programa so doublewords apagados, 8..32 B alinhados, sem cruzar pagina de 32 B; reprogramar e violacao;
//   - apaga por bloco, em varios polls; ler ou programar durante o apagamento e violacao (RWW: os dois blocos
//     estao na mesma particao);
//   - doubleword "rasgado" (gravacao ou apagamento interrompido): ler da erro, como o ECC nao corrigivel.
// Queda de energia: depois de k operacoes (programa, inicio de apagamento ou poll) a Flash rasga a operacao em curso
// e para de responder. O teste remonta e confere: cada id tem o ultimo valor gravado com Ok ou, se era o id em
// gravacao, o valor novo; nunca lixo, nunca perda. Depois continua gravando para ver que o log se recupera.
// Roda no PC (x86) e, se houver, no qemu-ppc (big-endian).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "nvm_log.h"

using e83::nvm::Log;
using e83::nvm::Status;

namespace {

constexpr uint32_t kB = 4096u;          // blocos pequenos: muitas compactacoes por teste
constexpr uint32_t kReserve = 1024u;
constexpr uint8_t kIds = 6u;

struct Fake {
    uint8_t mem[2 * kB];
    uint8_t st[2 * kB / 8];   // 0 apagado, 1 programado, 2 rasgado
    long ops_left = -1;        // -1: sem queda
    bool transient = false;    // true: na operacao k a gravacao falha (PEG = 0, rasgada) mas a Flash continua viva
    bool silent = false;       // com transient: a gravacao rasga mas responde OK (so a conferencia por leitura pega)
    bool dead = false;
    int erase_blk = -1;
    int polls_left = 0;
    unsigned torn_sel = 0;
    unsigned violations = 0;
    unsigned long ops = 0;

    void wipe() {
        std::memset(mem, 0xFF, sizeof mem);
        std::memset(st, 0, sizeof st);
        ops_left = -1; transient = false; silent = false; dead = false; erase_blk = -1; polls_left = 0; violations = 0; ops = 0;
    }
    void tear_block(int b) {
        for (uint32_t d = 0; d < kB / 8; ++d) { st[b * kB / 8 + d] = 2; }
    }
    // true se a queda acontece nesta operacao.
    bool tick() {
        ++ops;
        if (ops_left == 0) { ops_left = -1; if (!transient) { dead = true; } return true; }
        if (ops_left > 0) { --ops_left; }
        return false;
    }
} g;

unsigned long g_viol_total = 0;   // nao zera no wipe: para o teste cedo se o log estiver errado

void viol(const char* what, uint32_t off) {
    ++g.violations;
    if (++g_viol_total <= 5) { std::printf("VIOLACAO: %s em 0x%x\n", what, off); }
}

}  // namespace

extern "C" bool e83_nvm_port_read(uint32_t off, void* dst, uint32_t len) noexcept {
    if (g.dead) { return false; }
    if (g.erase_blk >= 0) { viol("leitura durante apagamento", off); return false; }
    if (off % 8 || len % 8 || off + len > 2 * kB) { viol("leitura desalinhada", off); return false; }
    for (uint32_t d = off / 8; d < (off + len) / 8; ++d) { if (g.st[d] == 2) { return false; } }
    std::memcpy(dst, g.mem + off, len);
    return true;
}

extern "C" bool e83_nvm_port_program(uint32_t off, const void* src, uint32_t len) noexcept {
    if (g.dead) { return false; }
    if (g.erase_blk >= 0) { viol("programa durante apagamento", off); return false; }
    if (off % 8 || len % 8 || len == 0 || len > 32 || off / 32 != (off + len - 1) / 32 || off + len > 2 * kB) {
        viol("programa fora da pagina/alinhamento", off); return false;
    }
    for (uint32_t d = off / 8; d < (off + len) / 8; ++d) { if (g.st[d] != 0) { viol("reprograma", d * 8); return false; } }
    const uint32_t n = len / 8;
    const uint8_t* p = static_cast<const uint8_t*>(src);
    if (g.tick()) {
        if (g.silent && (g.torn_sel & 2u)) {
            // Falha silenciosa legivel: responde OK, mas um byte ficou sem programar (continua 0xFF).
            for (uint32_t i = 0; i < len; ++i) { g.mem[off + i] &= p[i]; }
            for (uint32_t d = off / 8; d < off / 8 + n; ++d) { g.st[d] = 1; }
            for (uint32_t i = 0; i < len; ++i) { if (p[i] != 0xFF) { g.mem[off + i] = 0xFF; break; } }
            return true;
        }
        // Rasga: os primeiros t doublewords gravados, o t-esimo rasgado, o resto apagado. Na falha silenciosa
        // responde OK mesmo assim.
        const uint32_t t = g.torn_sel % n;
        for (uint32_t i = 0; i < t; ++i) {
            std::memcpy(g.mem + off + i * 8, p + i * 8, 8);
            g.st[off / 8 + i] = 1;
        }
        g.st[off / 8 + t] = 2;
        return g.silent;
    }
    for (uint32_t i = 0; i < len; ++i) { g.mem[off + i] &= static_cast<const uint8_t*>(src)[i]; }
    for (uint32_t d = off / 8; d < off / 8 + n; ++d) { g.st[d] = 1; }
    return true;
}

extern "C" bool e83_nvm_port_erase_start(uint8_t blk) noexcept {
    if (g.dead) { return false; }
    if (g.erase_blk >= 0 || blk > 1) { viol("apagamento invalido", blk); return false; }
    if (g.tick()) { if (g.dead) { g.tear_block(blk); } return false; }
    g.erase_blk = blk;
    g.polls_left = 3;
    return true;
}

extern "C" int8_t e83_nvm_port_erase_poll() noexcept {
    if (g.dead) { return 0; }
    if (g.erase_blk < 0) { viol("poll sem apagamento", 0); return -1; }
    if (g.tick()) {   // queda: bloco rasgado; falha transitoria: apagamento termina com PEG = 0
        g.tear_block(g.erase_blk); g.erase_blk = -1; return g.dead ? 0 : -1;
    }
    if (--g.polls_left > 0) { return 0; }
    std::memset(g.mem + g.erase_blk * kB, 0xFF, kB);
    std::memset(g.st + g.erase_blk * kB / 8, 0, kB / 8);
    g.erase_blk = -1;
    return 1;
}

namespace {

int g_fail = 0;
long g_checks = 0;
#define CHECK(c, ...)                                                                                       \
    do {                                                                                                    \
        ++g_checks;                                                                                         \
        if (!(c)) { ++g_fail; if (g_fail <= 20) { std::printf("FALHA %s:%d: ", __FILE__, __LINE__);         \
                                                  std::printf(__VA_ARGS__); std::printf("\n"); } }          \
    } while (0)

struct Rng {
    uint32_t s;
    uint32_t next() { s = s * 1664525u + 1013904223u; return s >> 8; }
};

// Modelo: ultimo valor confirmado de cada id e o valor em gravacao no momento da queda.
struct Model {
    std::vector<uint8_t> ok[kIds];
    int inflight_id = -1;
    std::vector<uint8_t> inflight;
};

uint16_t len_for(uint8_t id, Rng& r) {
    static const uint16_t fixed[kIds] = {40, 300, 8, 123, 200, 0};
    return fixed[id] ? fixed[id] : static_cast<uint16_t>(1 + r.next() % 64);
}

void drain(Log& log) {
    for (int i = 0; i < 200 && log.needs_service() && !g.dead; ++i) { log.service(true); }
}

// Roda passos de gravacao; para quando a Flash morre. Retorna o numero de passos feitos.
int run(Log& log, Model& m, Rng& r, int steps) {
    for (int s = 0; s < steps; ++s) {
        const uint8_t id = static_cast<uint8_t>(r.next() % kIds);
        std::vector<uint8_t> v;
        if (!m.ok[id].empty() && r.next() % 8 == 0) {
            v = m.ok[id];   // regravar igual (sem gasto de Flash)
        } else {
            v.resize(len_for(id, r));
            for (auto& b : v) { b = static_cast<uint8_t>(r.next()); }
        }
        m.inflight_id = id;
        m.inflight = v;
        Status st = log.append(id, v.data(), static_cast<uint16_t>(v.size()));
        if (st == Status::Error && !g.dead) {   // 1a nova tentativa sem compactar: nada pode ir por cima do rasgo
            st = log.append(id, v.data(), static_cast<uint16_t>(v.size()));
        }
        for (int t = 0; t < 3 && (st == Status::NoSpace || st == Status::Busy || st == Status::Error); ++t) {
            drain(log);
            if (g.dead) { return s; }
            st = log.append(id, v.data(), static_cast<uint16_t>(v.size()));
        }
        if (g.dead) { return s; }
        CHECK(st == Status::Ok, "append id %u -> %d (passo %d)", id, static_cast<int>(st), s);
        if (st == Status::Ok) { m.ok[id] = v; }
        m.inflight_id = -1;
        if (r.next() % 4 == 0) { log.service(true); }
        if (g.dead) { return s; }
    }
    return steps;
}

void verify(Log& log, const Model& m, const char* when, long k) {
    if (log.erasing()) { drain(log); }   // ler durante o apagamento responde Busy: termina antes de conferir
    for (uint8_t id = 0; id < kIds; ++id) {
        const bool fly = (m.inflight_id == id);
        std::vector<uint8_t> got;
        bool found = false;
        // Tenta o tamanho confirmado e o do valor em gravacao (o id 5 muda de tamanho).
        const std::vector<uint8_t>* cands[2] = {&m.ok[id], fly ? &m.inflight : nullptr};
        bool match = false;
        for (const auto* c : cands) {
            if (c == nullptr || c->empty()) { continue; }
            got.assign(c->size(), 0);
            const Status st = log.read(id, got.data(), static_cast<uint16_t>(got.size()));
            if (st == Status::Ok) { found = true; if (got == *c) { match = true; break; } }
        }
        if (m.ok[id].empty()) {
            CHECK(!found || match, "%s k=%ld: id %u sem valor confirmado devolve lixo", when, k, id);
        } else {
            CHECK(match, "%s k=%ld: id %u perdeu o valor confirmado (achou=%d)", when, k, id, found);
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    // Passo entre os pontos de queda (1 = todos). No qemu-ppc o link_openems.sh usa uma amostra.
    const unsigned long stride = (argc > 1) ? std::strtoul(argv[1], nullptr, 10) : 1ul;
    // 1. Sem queda: muitas compactacoes, nenhuma violacao, tudo confere; remontar da o mesmo estado.
    g.wipe();
    Model m0;
    Rng r0{12345u};
    {
        Log log(kB, kReserve);
        log.mount();
        CHECK(log.active_block() == 0 && log.generation() == 1u, "Flash virgem formata o bloco A na montagem");
        const int done = run(log, m0, r0, 400);
        CHECK(done == 400, "passos sem queda: %d", done);
        CHECK(log.erase_count() >= 10u, "compactacoes: %u", log.erase_count());
        verify(log, m0, "sem queda", -1);
        Log again(kB, kReserve);
        again.mount();
        verify(again, m0, "remontado", -1);
        CHECK(again.generation() == log.generation(), "geracao apos remontar");
        // Leitura com tamanho errado nao devolve dados.
        uint8_t tmp[39];
        CHECK(again.read(0, tmp, 39) == Status::Ok && std::memcmp(tmp, m0.ok[0].data(), 39) == 0, "prefixo");
        uint8_t big[41];
        CHECK(again.read(0, big, 41) == Status::Missing, "mais que o gravado -> Missing");
        CHECK(again.read(kIds + 1, tmp, 8) == Status::Missing, "id nunca gravado -> Missing");
        CHECK(again.append(e83::nvm::kMaxIds, tmp, 8) == Status::BadArg, "id fora da faixa");
    }
    CHECK(g.violations == 0, "violacoes sem queda: %u", g.violations);
    const unsigned long total_ops = g.ops;
    std::printf("test_nvm_log: %lu operacoes de Flash no roteiro sem queda\n", total_ops);

    // 2. Queda em cada operacao do roteiro, com tres padroes de rasgo.
    unsigned long recovered_runs = 0;
    for (unsigned long k = 0; k < total_ops; k += (stride ? stride : 1ul)) {
        for (unsigned torn = 0; torn < 3; ++torn) {
            if (torn != 0 && k % 7 != 0) { continue; }   // padroes extras numa amostra
            g.wipe();
            g.torn_sel = torn + static_cast<unsigned>(k);
            g.ops_left = static_cast<long>(k);
            Model m;
            Rng r{12345u};
            {
                Log log(kB, kReserve);
                log.mount();
                run(log, m, r, 400);
            }
            CHECK(g.dead, "k=%lu: a queda nao aconteceu", k);
            // Religa: a Flash volta a responder (o rasgo fica), apagamento interrompido acabou.
            g.dead = false;
            g.ops_left = -1;
            g.erase_blk = -1;
            Log log(kB, kReserve);
            log.mount();
            verify(log, m, "apos queda", static_cast<long>(k));
            // Recuperacao: o que estava em gravacao passa a valer como esta no log; continua gravando.
            for (uint8_t id = 0; id < kIds; ++id) {
                if (m.inflight_id == id) {
                    std::vector<uint8_t> v(m.inflight.size());
                    if (log.read(id, v.data(), static_cast<uint16_t>(v.size())) == Status::Ok && v == m.inflight) {
                        m.ok[id] = v;
                    }
                }
            }
            m.inflight_id = -1;
            Rng r2{static_cast<uint32_t>(k * 7919u + torn)};
            const int done = run(log, m, r2, 60);
            CHECK(done == 60, "k=%lu: recuperacao parou em %d", k, done);
            verify(log, m, "recuperado", static_cast<long>(k));
            Log again(kB, kReserve);
            again.mount();
            verify(again, m, "recuperado+remontado", static_cast<long>(k));
            ++recovered_runs;
            if (g_fail > 50 || g_viol_total > 50) {
                std::printf("test_nvm_log: parado cedo em k=%lu: %d falhas, %lu violacoes\n", k, g_fail, g_viol_total);
                return 1;
            }
        }
    }
    CHECK(g_viol_total == 0, "violacoes no total: %lu", g_viol_total);

    // 2b. Falha transitoria de programa ou apagamento (PEG = 0) em cada operacao, sem queda: o log continua na
    // mesma sessao sem reprogramar nada e sem perder valor confirmado.
    for (unsigned long k = 0; k < total_ops; k += (stride ? stride : 1ul)) {
        g.wipe();
        g.torn_sel = static_cast<unsigned>(k);
        g.ops_left = static_cast<long>(k);
        g.transient = true;
        g.silent = (k % 2u) == 1u;
        Model m;
        Rng r{12345u};
        Log log(kB, kReserve);
        log.mount();
        run(log, m, r, 400);
        verify(log, m, "falha transitoria", static_cast<long>(k));
        Log again(kB, kReserve);
        again.mount();
        verify(again, m, "falha transitoria+remontado", static_cast<long>(k));
        if (g_fail > 50 || g_viol_total > 50) {
            std::printf("test_nvm_log: parado cedo em k=%lu: %d falhas, %lu violacoes\n", k, g_fail, g_viol_total);
            return 1;
        }
    }
    CHECK(g_viol_total == 0, "violacoes com falha transitoria: %lu", g_viol_total);

    // 2c. Cabecalho de um registro do meio estragado depois (ECC): os registros seguintes continuam legiveis, e os
    // dados com 0xFF do registro estragado nao sao tomados por fim do log (nada e programado por cima deles).
    g.wipe();
    {
        Log log(kB, kReserve);
        log.mount();
        uint8_t ff[64], x[24], y[40];
        std::memset(ff, 0xFF, sizeof ff);
        std::memset(x, 0x33, sizeof x);
        std::memset(y, 0x44, sizeof y);
        CHECK(log.append(1, ff, 64) == Status::Ok, "grava ff");
        CHECK(log.append(3, x, 24) == Status::Ok, "grava x");
        CHECK(log.append(4, y, 40) == Status::Ok, "grava y");
        g.st[64 / 8] = 2;   // 1o doubleword do cabecalho do registro de ff
        Log again(kB, kReserve);
        again.mount();
        uint8_t got[64];
        CHECK(again.read(3, got, 24) == Status::Ok && std::memcmp(got, x, 24) == 0, "x sobrevive ao cabecalho ruim");
        CHECK(again.read(4, got, 40) == Status::Ok && std::memcmp(got, y, 40) == 0, "y sobrevive ao cabecalho ruim");
        CHECK(again.read(1, got, 64) == Status::Missing, "ff perdido");
        CHECK(again.free_bytes() == 0u && again.needs_service(), "bloco com cabecalho ruim fica cheio");
        CHECK(again.append(5, x, 24) == Status::NoSpace, "nada anexado depois do cabecalho ruim");
        drain(again);
        CHECK(again.append(5, x, 24) == Status::Ok, "grava depois da compactacao");
        CHECK(again.read(4, got, 40) == Status::Ok && std::memcmp(got, y, 40) == 0, "y copiado na compactacao");
    }
    CHECK(g.violations == 0, "violacoes no teste de cabecalho ruim: %u", g.violations);

    // 2e. allow_erase = false: nao comeca apagamento (motor girando), mas um ja comecado termina, e a copia tambem.
    g.wipe();
    {
        Log log(kB, kReserve);
        log.mount();
        uint8_t v[200];
        int n = 0;
        for (; n < 100; ++n) {
            std::memset(v, n, sizeof v);
            if (log.append(4, v, sizeof v) != Status::Ok) { break; }
        }
        CHECK(log.append(4, v, sizeof v) == Status::NoSpace, "bloco cheio");
        const unsigned long ops_before = g.ops;
        for (int i = 0; i < 50; ++i) { log.service(false); }
        CHECK(g.ops == ops_before && g.erase_blk < 0 && log.erase_count() == 0u, "service(false) nao apaga");
        CHECK(log.append(4, v, sizeof v) == Status::NoSpace, "continua sem espaco");
        uint8_t got[200];
        std::memset(v, n - 1, sizeof v);
        CHECK(log.read(4, got, sizeof got) == Status::Ok && std::memcmp(got, v, sizeof v) == 0, "le com bloco cheio");
        log.service(true);
        CHECK(log.erasing(), "service(true) comeca o apagamento");
        CHECK(log.read(4, got, sizeof got) == Status::Busy, "leitura durante apagamento -> Busy");
        CHECK(log.append(4, v, sizeof v) == Status::Busy, "gravacao durante apagamento -> Busy");
        for (int i = 0; i < 50 && log.needs_service(); ++i) { log.service(false); }
        CHECK(!log.needs_service() && log.active_block() == 1, "apagamento e copia terminam com allow_erase = false");
        CHECK(log.read(4, got, sizeof got) == Status::Ok && std::memcmp(got, v, sizeof v) == 0, "copiado");
        CHECK(log.append(4, v, 100) == Status::Ok, "grava depois");
    }
    CHECK(g.violations == 0, "violacoes no teste de allow_erase: %u", g.violations);

    // 2d. Cabecalho legivel mas com um bit trocado (sem erro de ECC): mesmo tratamento do cabecalho ilegivel.
    g.wipe();
    {
        Log log(kB, kReserve);
        log.mount();
        uint8_t ff[64], x[24];
        std::memset(ff, 0xFF, sizeof ff);
        std::memset(x, 0x33, sizeof x);
        CHECK(log.append(1, ff, 64) == Status::Ok, "grava ff");
        CHECK(log.append(3, x, 24) == Status::Ok, "grava x");
        g.mem[64 + 5] ^= 0x01u;   // seq do cabecalho do registro de ff: CRC do cabecalho nao fecha
        Log again(kB, kReserve);
        again.mount();
        uint8_t got[24];
        CHECK(again.read(3, got, 24) == Status::Ok && std::memcmp(got, x, 24) == 0, "x sobrevive ao bit trocado");
        CHECK(again.free_bytes() == 0u, "bit trocado no cabecalho: bloco cheio");
        CHECK(again.append(5, x, 24) == Status::NoSpace, "nada anexado depois do bit trocado");
    }
    CHECK(g.violations == 0, "violacoes no teste de bit trocado: %u", g.violations);

    // 3. Erro de ECC num registro antigo (sem queda): o id fica com a versao anterior, os outros intactos.
    g.wipe();
    {
        Log log(kB, kReserve);
        log.mount();
        uint8_t a[16], b[16];
        std::memset(a, 0x11, sizeof a);
        std::memset(b, 0x22, sizeof b);
        CHECK(log.append(2, a, 16) == Status::Ok, "grava a");
        CHECK(log.append(2, b, 16) == Status::Ok, "grava b");
        // Rasga o 1o doubleword de dados do 2o registro (offset 64 + 32 + 16).
        g.st[(64 + 32 + 16) / 8] = 2;
        Log again(kB, kReserve);
        again.mount();
        uint8_t got[16];
        CHECK(again.read(2, got, 16) == Status::Ok && std::memcmp(got, a, 16) == 0, "volta para a versao anterior");
        CHECK(again.append(2, b, 16) == Status::Ok, "grava de novo depois do rasgo");
        CHECK(again.read(2, got, 16) == Status::Ok && std::memcmp(got, b, 16) == 0, "le a nova");
    }
    CHECK(g.violations == 0, "violacoes no teste de ECC: %u", g.violations);

    std::printf("test_nvm_log: %ld conferencias, %d falhas, %lu religamentos apos queda\n", g_checks, g_fail,
                recovered_runs);
    return g_fail == 0 ? 0 : 1;
}
