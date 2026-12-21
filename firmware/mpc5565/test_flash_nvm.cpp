// Teste de host do driver da NVM (flash_nvm.c, compilado com -DE83_HOST_TEST) contra um modelo do modulo de Flash
// do MPC5565 que impoe a ordem do RM 13.4.2.3/13.4.2.4:
//   - PGM e ERS so com o modulo parado; escrita no array so com PGM (dados da pagina) ou ERS (um interlock, depois
//     do LMSR); EHV so depois do interlock, com o prefetch da BIU desligado; LMSR so com ERS e antes do interlock;
//   - LMLR/SLMLR: travados no reset, so mudam depois da senha; o bloco tem de estar destravado nos dois quando EHV
//     sobe, senao a operacao falha (PEG = 0), como no chip;
//   - escrita do MCR com EER/RWE em 1 e violacao (limparia os flags sem querer);
//   - leitura protegida com MSR[EE] = 1.
// Depois roda o log de registros (openems_port/nvm_log.cpp) por cima do driver, de ponta a ponta.
#include <cstdio>
#include <cstring>

#include "flash_nvm.h"
#include "nvm_layout.h"
#include "nvm_log.h"

namespace {

constexpr uint32_t kMcr = E83_FLASH_REG_BASE + 0x00u, kLmlr = E83_FLASH_REG_BASE + 0x04u,
                   kSlmlr = E83_FLASH_REG_BASE + 0x0Cu, kLmsr = E83_FLASH_REG_BASE + 0x10u;
constexpr uint32_t EER = 0x8000u, RWE = 0x4000u, DONE = 0x0400u, PEG = 0x0200u, PGM = 0x10u, ERS = 0x04u, EHV = 0x01u;
constexpr uint32_t kNvmSize = 2u * E83_NVM_BLOCK_SIZE;
constexpr uint32_t kLockReset = 0x0013003Fu;   // SLOCK, MLOCK e LLOCK todos em 1 (Fig. 13-6)

struct Model {
    uint8_t flash[kNvmSize];
    bool ecc_bad[kNvmSize / 8];
    uint32_t mcr, lmlr, slmlr, lmsr;
    bool prefetch_on, ee_on, interlock, accept_password;
    uint32_t page_base, page_words[8];
    bool page_written[8];
    int done_polls;        // leituras do MCR com DONE = 0 depois de EHV (-1: nunca termina)
    int busy_left;
    bool peg_result;
    uint64_t tb, tb_step;
    unsigned violations, reg_writes, ops;

    void reset() {
        std::memset(flash, 0xFF, sizeof flash);
        std::memset(ecc_bad, 0, sizeof ecc_bad);
        mcr = DONE | PEG; lmlr = kLockReset; slmlr = kLockReset; lmsr = 0;
        prefetch_on = true; ee_on = false; interlock = false; accept_password = true;
        page_base = 0; std::memset(page_written, 0, sizeof page_written);
        done_polls = 2; busy_left = 0; peg_result = true; tb = 0; tb_step = 100; violations = 0; reg_writes = 0;
        ops = 0;
    }
} m;

void viol(const char* w, uint32_t a) {
    ++m.violations;
    if (m.violations <= 10) { std::printf("VIOLACAO: %s (0x%08x)\n", w, a); }
}

bool unlocked(uint32_t sel) { return (m.lmlr & sel) == 0u && (m.slmlr & sel) == 0u; }

void start_hv() {
    if (!m.interlock) { viol("EHV sem interlock", m.mcr); }
    if (m.prefetch_on) { viol("EHV com prefetch ligado", m.mcr); }
    ++m.ops;
    bool ok = m.peg_result;
    if (m.mcr & PGM) {
        const uint32_t blk_sel = (m.page_base < E83_NVM_BLOCK_B) ? E83_NVM_LSEL_A : E83_NVM_LSEL_B;
        if (!unlocked(blk_sel)) { ok = false; }
        if (ok) {
            for (int i = 0; i < 8; ++i) {
                if (!m.page_written[i]) { continue; }
                const uint32_t o = m.page_base - E83_NVM_BLOCK_A + 4u * i;
                uint8_t b[4];
                std::memcpy(b, &m.page_words[i], 4);
                for (int k = 0; k < 4; ++k) { m.flash[o + k] &= b[k]; }
            }
        }
    } else if (m.mcr & ERS) {
        for (uint32_t blk = 0; blk < 2; ++blk) {
            const uint32_t sel = blk ? E83_NVM_LSEL_B : E83_NVM_LSEL_A;
            if (!(m.lmsr & sel)) { continue; }
            if (!unlocked(sel)) { ok = false; continue; }
            if (ok) {
                std::memset(m.flash + blk * E83_NVM_BLOCK_SIZE, 0xFF, E83_NVM_BLOCK_SIZE);
                std::memset(m.ecc_bad + blk * E83_NVM_BLOCK_SIZE / 8, 0, E83_NVM_BLOCK_SIZE / 8);
            }
        }
    } else {
        viol("EHV sem PGM nem ERS", m.mcr);
    }
    m.mcr &= ~(DONE | PEG);
    if (ok) { m.mcr |= PEG; }   // PEG fica valido quando DONE sobe
    m.busy_left = m.done_polls;
    if (m.busy_left == 0) { m.mcr |= DONE; }
}

}  // namespace

extern "C" uint32_t e83_test_rd(uint32_t a) {
    if (a == kMcr) {
        if (!(m.mcr & DONE) && m.busy_left > 0 && --m.busy_left == 0) { m.mcr |= DONE; }
        return m.mcr;
    }
    if (a == kLmlr) { return m.lmlr; }
    if (a == kSlmlr) { return m.slmlr; }
    if (a == kLmsr) { return m.lmsr; }
    viol("leitura de registrador desconhecido", a);
    return 0;
}

extern "C" void e83_test_wr(uint32_t a, uint32_t v) {
    ++m.reg_writes;
    if (a == kMcr) {
        if (v & (EER | RWE)) { viol("MCR escrito com EER/RWE em 1", v); }
        const uint32_t old = m.mcr;
        const uint32_t ctl = PGM | ERS | EHV;
        const uint32_t changed = (old ^ v) & ctl;
        if ((changed & (changed - 1u)) != 0u) { viol("mais de um bit de controle numa escrita do MCR", v); }
        if ((v & PGM) && !(old & PGM)) {
            if (!(old & DONE) || (old & (ERS | EHV))) { viol("PGM com o modulo ocupado", old); }
            m.interlock = false; std::memset(m.page_written, 0, sizeof m.page_written);
        }
        if ((v & ERS) && !(old & ERS)) {
            if (!(old & DONE) || (old & (PGM | EHV))) { viol("ERS com o modulo ocupado", old); }
            m.interlock = false;
        }
        if (!(v & PGM) && (old & PGM) && (old & EHV)) { viol("PGM limpo com EHV em 1", v); }
        if ((!(v & PGM) && (old & PGM)) || (!(v & ERS) && (old & ERS))) {
            if (!(old & DONE)) { viol("PGM/ERS limpo com DONE = 0 (RM: so com EHV = 0 e DONE = 1)", old); }
            m.interlock = false;
        }
        if (!(v & ERS) && (old & ERS) && (old & EHV)) { viol("ERS limpo com EHV em 1", v); }
        m.mcr = (old & (DONE | PEG | EER | RWE)) | (v & ctl);
        if ((v & EHV) && !(old & EHV)) { start_hv(); }
        if (!(v & EHV) && (old & EHV) && !(m.mcr & DONE)) {   // aborto: PEG = 0, DONE sobe depois de alguns polls
            m.mcr &= ~PEG; m.busy_left = 2;
        }
        return;
    }
    if (a == kLmlr || a == kSlmlr) {
        uint32_t& r = (a == kLmlr) ? m.lmlr : m.slmlr;
        const uint32_t pw = (a == kLmlr) ? E83_FLASH_LMLR_PASSWORD : E83_FLASH_SLMLR_PASSWORD;
        if (v == pw) { if (m.accept_password) { r |= 0x80000000u; } return; }
        if (!(r & 0x80000000u)) { return; }   // sem LME/SLE: escrita ignorada
        r = (r & 0x80000000u) | (v & 0x0013003Fu);
        return;
    }
    if (a == kLmsr) {
        if (!(m.mcr & ERS) || m.interlock) { viol("LMSR fora da janela (ERS, antes do interlock)", v); return; }
        m.lmsr = v & 0x0003003Fu;
        return;
    }
    if (a >= E83_NVM_BLOCK_A && a < E83_NVM_BLOCK_A + kNvmSize) {
        if (m.mcr & EHV) { viol("escrita no array com EHV", a); return; }
        if (m.mcr & PGM) {
            if (!m.interlock) { m.interlock = true; m.page_base = a & ~31u; }
            if ((a & ~31u) != m.page_base || (a & 3u)) { viol("escrita fora da pagina do interlock", a); return; }
            m.page_words[(a & 31u) / 4] = v; m.page_written[(a & 31u) / 4] = true;
            return;
        }
        if (m.mcr & ERS) {
            if (m.interlock) { viol("segundo interlock no apagamento", a); }
            if (m.lmsr == 0) { viol("interlock de apagamento sem bloco escolhido", a); }
            m.interlock = true;
            return;
        }
        viol("escrita no array fora de PGM/ERS", a);
        return;
    }
    viol("escrita em endereco desconhecido", a);
}

extern "C" uint64_t e83_test_tb(void) { return m.tb += m.tb_step; }
extern "C" void e83_test_prefetch(int on) { m.prefetch_on = on != 0; }
extern "C" uint32_t e83_test_ee_on(void) { const uint32_t old = m.ee_on; m.ee_on = true; return old; }
extern "C" void e83_test_ee_restore(uint32_t msr) { m.ee_on = msr != 0; }
extern "C" uint32_t e83_test_safe_copy(uint32_t a, uint32_t* dst, uint32_t n) {
    if (!m.ee_on) { viol("leitura protegida com EE = 0", a); }
    if ((m.mcr & (PGM | ERS)) || !(m.mcr & DONE)) { viol("leitura com operacao em curso (RWW)", a); }
    uint32_t fault = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t o = a + 4 * i - E83_NVM_BLOCK_A;
        if (o >= kNvmSize) { viol("leitura fora da NVM", a); return 1; }
        if (m.ecc_bad[o / 8]) { fault = 1; continue; }
        std::memcpy(&dst[i], m.flash + o, 4);
    }
    return fault;
}

namespace {

int g_fail = 0, g_pass = 0;
#define CHECK(c, ...)                                                                                          \
    do {                                                                                                       \
        if (c) { ++g_pass; } else { ++g_fail; std::printf("FALHA %s:%d: ", __FILE__, __LINE__);                \
                                    std::printf(__VA_ARGS__); std::printf("\n"); }                              \
    } while (0)

bool at_rest() {
    return (m.mcr & (PGM | ERS | EHV)) == 0 && (m.mcr & DONE) && m.prefetch_on && !m.ee_on &&
           (m.lmlr & 0x30u) == 0x30u && (m.slmlr & 0x30u) == 0x30u;
}

}  // namespace

int main() {
#if !E83_NVM_ERASE_VERIFIED
    // Build padrao (portao desligado): apagar recusa sem tocar em registrador; programar e ler funcionam.
    {
        uint8_t p8[8] = {1, 2, 3, 4, 5, 6, 7, 8}, g8[8];
        m.reset();
        e83_nvm_flash_init(1);
        CHECK(!e83_nvm_port_erase_enabled() && !e83_nvm_port_erase_start(0) && !e83_nvm_port_erase_start(1),
              "portao: apagamento recusado");
        CHECK(m.reg_writes == 0 && m.ops == 0, "portao: nenhuma escrita (%u)", m.reg_writes);
        CHECK(e83_nvm_port_program(0, p8, 8) && e83_nvm_port_read(0, g8, 8) && g8[7] == 8, "programa sem o portao");
        CHECK(m.violations == 0, "violacoes: %u", m.violations);
        std::printf("test_flash_nvm (portao desligado): %d PASS, %d FAIL\n", g_pass, g_fail);
        return g_fail == 0 ? 0 : 1;
    }
#endif
    uint8_t pat[32];
    for (int i = 0; i < 32; ++i) { pat[i] = static_cast<uint8_t>(0xA0 + i); }
    uint8_t got[64];

    // 1. Sem clock (e605): programa e apagamento recusam sem tocar em registrador; leitura funciona.
    m.reset();
    e83_nvm_flash_init(0);
    CHECK(!e83_nvm_port_program(0, pat, 32) && !e83_nvm_port_erase_start(0), "sem clock recusa");
    CHECK(m.reg_writes == 0, "sem clock: nenhuma escrita (%u)", m.reg_writes);
    CHECK(e83_nvm_port_read(0, got, 32) && got[0] == 0xFF, "le sem clock");
    e83_nvm_flash_init(1);

    // 2. Programa uma pagina: dados na Flash, tudo travado e o prefetch religado no fim.
    m.reset();
    CHECK(e83_nvm_port_program(0x10020u, pat, 32), "programa 32 B");
    CHECK(std::memcmp(m.flash + 0x10020u, pat, 32) == 0, "dados gravados");
    CHECK(at_rest(), "repouso depois do programa");
    CHECK(e83_nvm_port_read(0x10020u, got, 32) && std::memcmp(got, pat, 32) == 0, "le de volta");
    CHECK(e83_nvm_port_program(0x08u, pat, 8), "programa 8 B");

    // 3. Argumentos fora da regra: recusa sem escrita.
    m.reset();
    CHECK(!e83_nvm_port_program(0x18u, pat, 16), "cruza pagina");
    CHECK(!e83_nvm_port_program(0x04u, pat, 8), "desalinhado");
    CHECK(!e83_nvm_port_program(0x00u, pat, 12), "nao multiplo de 8");
    CHECK(!e83_nvm_port_program(kNvmSize - 8, pat, 16), "passa do fim");
    CHECK(!e83_nvm_port_read(2, got, 8) && !e83_nvm_port_read(kNvmSize - 4, got, 8), "leitura fora");
    CHECK(m.reg_writes == 0, "argumentos ruins: nenhuma escrita (%u)", m.reg_writes);

    // 4. Apagamento do bloco B, nao bloqueante; leitura e programa recusam no meio.
    m.reset();
    std::memset(m.flash, 0x00, kNvmSize);
    m.done_polls = 5;
    CHECK(e83_nvm_port_erase_start(1), "comeca a apagar B");
    CHECK(!e83_nvm_port_erase_start(0), "segundo apagamento recusa");
    CHECK(!e83_nvm_port_read(0, got, 8), "leitura durante apagamento recusa");
    CHECK(!e83_nvm_port_program(0, pat, 8), "programa durante apagamento recusa");
    int polls = 0, r = 0;
    while ((r = e83_nvm_port_erase_poll()) == 0 && polls < 100) { ++polls; }
    CHECK(r == 1 && polls >= 1, "apagamento termina (r=%d, polls=%d)", r, polls);
    CHECK(m.flash[E83_NVM_BLOCK_SIZE] == 0xFF && m.flash[kNvmSize - 1] == 0xFF && m.flash[0] == 0x00,
          "so B apagado");
    CHECK(at_rest(), "repouso depois do apagamento");
    CHECK(e83_nvm_port_erase_poll() == -1, "poll sem apagamento");

    // 5. PEG = 0 no programa e no apagamento.
    m.reset();
    m.peg_result = false;
    const uint32_t pf = e83_nvm_flash_diag.peg_failures;
    CHECK(!e83_nvm_port_program(0, pat, 8), "PEG = 0 falha");
    CHECK(e83_nvm_flash_diag.peg_failures == pf + 1, "conta PEG");
    CHECK(e83_nvm_port_erase_start(0), "apaga");
    while ((r = e83_nvm_port_erase_poll()) == 0) {}
    CHECK(r == -1 && at_rest(), "apagamento com PEG = 0 falha e volta ao repouso");

    // 6. Estouro de tempo: programa aborta (EHV = 0) e falha; apagamento aborta depois de 6 s.
    m.reset();
    m.done_polls = -1;
    m.tb_step = 100000;
    const uint32_t to = e83_nvm_flash_diag.timeouts;
    CHECK(!e83_nvm_port_program(0, pat, 8) && at_rest(), "programa estoura o tempo e aborta");
    CHECK(e83_nvm_flash_diag.timeouts == to + 1, "conta estouro");
    m.done_polls = -1;
    m.tb_step = 50000000;   // ~0,6 s por leitura do TB
    CHECK(e83_nvm_port_erase_start(0), "apaga");
    polls = 0;
    while ((r = e83_nvm_port_erase_poll()) == 0 && polls < 100) { ++polls; }
    CHECK(r == -1 && polls >= 9 && at_rest(), "apagamento estoura 6 s e aborta (polls=%d)", polls);

    // 7. Erro de ECC numa leitura: falha, conta, e o EE volta ao estado anterior.
    m.reset();
    m.ecc_bad[0x40 / 8] = true;
    const uint32_t ef = e83_nvm_flash_diag.ecc_faults;
    CHECK(!e83_nvm_port_read(0x20, got, 64), "ECC falha a leitura");
    CHECK(e83_nvm_flash_diag.ecc_faults == ef + 1 && !m.ee_on, "conta ECC e restaura EE");
    m.ee_on = true;
    CHECK(e83_nvm_port_read(0x00, got, 16) && m.ee_on, "EE ja ligado continua ligado");
    m.ee_on = false;

    // 7b. Leitura com o modulo ocupado (por exemplo, de uma interrupcao no meio de uma operacao): recusa.
    m.reset();
    m.mcr |= PGM;
    CHECK(!e83_nvm_port_read(0, got, 8), "leitura com PGM recusa");
    m.mcr &= ~(PGM | DONE);
    CHECK(!e83_nvm_port_read(0, got, 8), "leitura com DONE = 0 recusa");
    m.reset();

    // 8. Senha recusada: nada e gravado.
    m.reset();
    m.accept_password = false;
    CHECK(!e83_nvm_port_program(0, pat, 8) && m.flash[0] == 0xFF && m.ops == 0, "sem destrava, sem programa");
    CHECK(!e83_nvm_port_erase_start(0) && m.ops == 0, "sem destrava, sem apagamento");

    CHECK(m.violations == 0, "violacoes nos testes unitarios: %u", m.violations);

    // 9. Log de registros por cima do driver, com o tamanho real dos blocos.
    m.reset();
    {
        e83::nvm::Log log(E83_NVM_BLOCK_SIZE, 8192u);
        log.mount();
        CHECK(log.active_block() == 0, "Flash virgem formata o bloco A");
        uint8_t v[800], back[800];
        int compactions = 0;
        for (int n = 0; n < 400; ++n) {
            const uint8_t id = static_cast<uint8_t>(n % 11);
            const uint16_t len = static_cast<uint16_t>(80 + 72 * id);
            std::memset(v, n, len);
            e83::nvm::Status st = log.append(id, v, len);
            if (st != e83::nvm::Status::Ok) {
                for (int i = 0; i < 100 && log.needs_service(); ++i) { log.service(true); }
                ++compactions;
                st = log.append(id, v, len);
            }
            CHECK(st == e83::nvm::Status::Ok, "append %d", n);
            if (log.needs_service()) {
                for (int i = 0; i < 100 && log.needs_service(); ++i) { log.service(true); }
                ++compactions;
            }
        }
        CHECK(compactions >= 3 && log.erase_count() >= 3u, "compactacoes: %d", compactions);
        e83::nvm::Log again(E83_NVM_BLOCK_SIZE, 8192u);
        again.mount();
        for (int id = 0; id < 11; ++id) {
            const uint16_t len = static_cast<uint16_t>(80 + 72 * id);
            int last = 0;
            for (int n = 0; n < 400; ++n) { if (n % 11 == id) { last = n; } }
            std::memset(v, last, len);
            CHECK(again.read(static_cast<uint8_t>(id), back, len) == e83::nvm::Status::Ok &&
                  std::memcmp(back, v, len) == 0, "id %d depois de remontar", id);
        }
        CHECK(at_rest(), "repouso no fim");
    }
    CHECK(m.violations == 0, "violacoes no log de ponta a ponta: %u", m.violations);

    std::printf("test_flash_nvm: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
