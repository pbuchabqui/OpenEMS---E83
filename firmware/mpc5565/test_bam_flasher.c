/* Teste de host do bam_flasher.c (compilado com -DE83_HOST_TEST): modelo simples do modulo de Flash (os mesmos
 * registradores do flash_nvm.c, so que o bit destravado/apagado e dado pela chamada, nao fixo em L4/L5) mais os
 * testes puros (tabela de blocos, shadow row, CRC32) que nao tocam registrador nenhum. */
#include <stdio.h>
#include <string.h>

#include "bam_flasher.h"
#include "nvm_layout.h"

#define FLASH_SIZE (2u * 1024u * 1024u)
#define MCR  (E83_FLASH_REG_BASE + 0x00u)
#define LMLR (E83_FLASH_REG_BASE + 0x04u)
#define SLMLR (E83_FLASH_REG_BASE + 0x0Cu)
#define LMSR (E83_FLASH_REG_BASE + 0x10u)
#define EER 0x8000u
#define RWE 0x4000u
#define DONE 0x0400u
#define PEG 0x0200u
#define PGM 0x10u
#define ERS 0x04u
#define EHV 0x01u
#define LOCK_RESET 0x7FFFFFFFu   /* LME (0x8000_0000) = 0; todos os outros bits (blocos) = 1 (travados) */

static int g_fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FALHA: %s\n", msg); ++g_fails; } } while (0)

static struct {
    uint8_t flash[FLASH_SIZE];
    uint32_t mcr, lmlr, slmlr, lmsr;
    int prefetch_on, interlock;
    uint32_t page_base;
    uint8_t page[32];
    int page_len;
    int busy_polls;      /* quantas leituras de DONE=0 antes de concluir */
    int peg_result;
    uint64_t tb;
} m;

/* So para o modelo saber o tamanho do bloco ao simular o apagamento (a chamada real nao manda o tamanho, so o
 * bit do LSEL); cobre os blocos usados pelos testes abaixo. */
static int block_by_bit(uint32_t bit, uint32_t *addr, uint32_t *size)
{
    switch (bit) {
    case 0u: *addr = 0x00000000u; *size = 0x00004000u; return 1;
    case 4u: *addr = E83_NVM_BLOCK_A; *size = E83_NVM_BLOCK_SIZE; return 1;
    case 5u: *addr = E83_NVM_BLOCK_B; *size = E83_NVM_BLOCK_SIZE; return 1;
    default: return 0;
    }
}

static void model_reset(void)
{
    memset(&m, 0, sizeof m);
    memset(m.flash, 0xFF, sizeof m.flash);
    m.mcr = DONE | PEG;
    m.lmlr = LOCK_RESET;     /* LME = 0 (precisa de senha), blocos 0-15 travados */
    m.slmlr = LOCK_RESET;
    m.peg_result = 1;
}

static int unlocked(uint32_t mask) { return (m.lmlr & mask) == 0u && (m.slmlr & mask) == 0u; }

static void start_hv(void)
{
    CHECK(m.interlock, "EHV sem interlock");
    CHECK(!m.prefetch_on, "EHV com prefetch ligado");
    int ok = m.peg_result;
    if (m.mcr & PGM) {
        /* bloco = quem esta destravado nos dois registradores agora; se nenhum ou mais de um, e erro de teste */
        uint32_t bit, found = 0xFFFFFFFFu;
        for (bit = 0u; bit < 32u; ++bit) {
            if (unlocked(1u << bit)) { CHECK(found == 0xFFFFFFFFu, "mais de um bloco destravado no programa"); found = bit; }
        }
        CHECK(found != 0xFFFFFFFFu, "programa sem nenhum bloco destravado");
        if (ok && found != 0xFFFFFFFFu) {
            for (int i = 0; i < m.page_len; ++i) { m.flash[m.page_base + (uint32_t)i] &= m.page[i]; }
        }
    } else if (m.mcr & ERS) {
        uint32_t bit = 0u;
        while (bit < 32u && !(m.lmsr & (1u << bit))) { ++bit; }
        CHECK(bit < 32u, "apagamento sem LSEL");
        CHECK(unlocked(1u << bit), "apagamento com bloco travado");
        uint32_t addr, size;
        CHECK(block_by_bit(bit, &addr, &size), "apagamento de bloco que o modelo de teste nao conhece");
        if (ok) { memset(m.flash + addr, 0xFF, size); }
    } else {
        CHECK(0, "EHV sem PGM nem ERS");
    }
    m.mcr &= ~(DONE | PEG);
    if (ok) { m.mcr |= PEG; }
}

uint32_t e83_test_rd(uint32_t a)
{
    if (a == MCR) {
        if ((m.mcr & EHV) && !(m.mcr & DONE)) {
            if (m.busy_polls > 0) { --m.busy_polls; } else { m.mcr |= DONE; }
        }
        return m.mcr;
    }
    if (a == LMLR) { return m.lmlr; }
    if (a == SLMLR) { return m.slmlr; }
    if (a == LMSR) { return m.lmsr; }
    CHECK(0, "leitura de registrador desconhecido");
    return 0u;
}

void e83_test_wr(uint32_t a, uint32_t v)
{
    if (a == MCR) {
        /* Escrita de registrador real: os bits graváveis viram exatamente v; DONE/PEG sao so leitura (o chip
         * ignora qualquer coisa escrita neles) e ficam com o que o proprio modelo decidiu (start_hv/leitura
         * com atraso), nunca com o que v carrega (que pode ser um valor de MCR lido antes, com DONE/PEG
         * antigos, por causa do read-modify-write do mcr_set/mcr_clear reais). */
        const uint32_t hw_status = m.mcr & (DONE | PEG);
        if (v & EHV) {
            m.mcr = (v & ~(DONE | PEG)) | hw_status;
            start_hv();
            return;
        }
        /* mcr_set(PGM) ou mcr_set(ERS) e sempre a primeira escrita de uma operacao nova (flash_nvm.c/
         * bam_flasher.c): zera o estado do interlock/pagina do modelo para nao arrastar lixo da operacao
         * anterior (duas gravacoes seguidas no mesmo endereco, por exemplo). */
        if ((v & (PGM | ERS)) && !(m.mcr & (PGM | ERS))) { m.interlock = 0; m.page_base = 0u; m.page_len = 0; }
        m.mcr = (v & ~(DONE | PEG)) | hw_status;
        return;
    }
    if (a == LMLR) {
        if (v == E83_FLASH_LMLR_PASSWORD) { m.lmlr |= 0x80000000u; return; }
        m.lmlr = v;
        return;
    }
    if (a == SLMLR) {
        if (v == E83_FLASH_SLMLR_PASSWORD) { m.slmlr |= 0x80000000u; return; }
        m.slmlr = v;
        return;
    }
    if (a == LMSR) {
        if (v != 0u) { m.interlock = 1; m.page_base = 0u; m.page_len = 0; }
        m.lmsr = v;
        return;
    }
    if (a < FLASH_SIZE) {
        if (!m.interlock) { m.interlock = 1; m.page_base = a; m.page_len = 0; }
        if (m.page_len + 4 <= (int)sizeof m.page) {
            memcpy(m.page + m.page_len, &v, 4);
            m.page_len += 4;
        }
        return;
    }
    CHECK(0, "escrita fora do modelo");
}

uint64_t e83_test_tb(void) { return m.tb += 100u; }
void e83_test_prefetch(int on) { m.prefetch_on = on; }
uint32_t e83_test_safe_copy(uint32_t addr, uint32_t *dst, uint32_t nwords)
{
    memcpy(dst, m.flash + addr, (size_t)nwords * 4u);
    return 0u;
}
uint32_t e83_test_ee_on(void) { return 0u; }
void e83_test_ee_restore(uint32_t msr) { (void)msr; }

static void test_tabela_e_shadow(void)
{
    CHECK(e83_flasher_find_block(0x00000000u, 8u) != 0, "L0 nao achado");
    CHECK(e83_flasher_find_block(E83_NVM_BLOCK_A, 8u)->lock_bit == 4u, "L4 com bit errado");
    CHECK(e83_flasher_find_block(E83_NVM_BLOCK_B, 8u)->lock_bit == 5u, "L5 com bit errado");
    CHECK(e83_flasher_find_block(0x00040000u, 8u) != 0 && e83_flasher_find_block(0x00040000u, 8u)->lock_bit == 16u,
          "M0 com bit errado (deveria ser o MLOCK bit 0 = bit 16 do registrador)");
    CHECK(e83_flasher_find_block(0x00060000u, 8u) != 0 && e83_flasher_find_block(0x00060000u, 8u)->lock_bit == 17u,
          "M1 com bit errado (deveria ser o MLOCK bit 1 = bit 17 do registrador)");
    CHECK(e83_flasher_find_block(0x00080000u, 8u) != 0 &&
          e83_flasher_find_block(0x00080000u, 8u)->lock_bit == E83_FLASH_BLOCK_UNKNOWN_BIT,
          "HB0 (precisa do HLR, nao implementado) deveria ter bit desconhecido");
    CHECK(e83_flasher_find_block(0x00040000u - 8u, 16u) == 0, "faixa cruzando L5/M0 nao deveria caber num bloco so");
    CHECK(e83_flasher_find_block(0x00200000u, 8u) == 0, "endereco fora da Flash achou bloco");

    CHECK(!e83_flasher_in_shadow(0x00000000u, 8u), "L0 nao toca o shadow row");
    CHECK(e83_flasher_in_shadow(E83_SHADOW_ROW_BASE, 4u), "inicio do shadow row nao detectado");
    CHECK(e83_flasher_in_shadow(E83_SHADOW_ROW_BASE - 4u, 8u), "faixa que cruza o inicio do shadow row nao detectada");
    CHECK(e83_flasher_in_shadow(E83_SHADOW_ROW_BASE + E83_SHADOW_ROW_SIZE - 4u, 8u),
          "faixa que cruza o fim do shadow row nao detectada");
    CHECK(!e83_flasher_in_shadow(E83_SHADOW_ROW_BASE + E83_SHADOW_ROW_SIZE, 4u), "logo depois do shadow row marcado como dentro");
}

static void test_crc32(void)
{
    CHECK(e83_flasher_crc32("", 0u, 0u) == 0x00000000u, "CRC32 de vazio deveria ser 0");
    CHECK(e83_flasher_crc32("123456789", 9u, 0u) == 0xCBF43926u, "CRC32 do vetor de teste padrao (zlib/PNG) errado");
}

static void test_portao_desligado(void)
{
    model_reset();
    e83_flasher_init(1);
#if !E83_BAM_FLASH_WRITE_VERIFIED
    uint8_t dw[8] = { 0 };
    CHECK(!e83_flasher_program(E83_NVM_BLOCK_A, dw, 8u), "programa deveria recusar com E83_BAM_FLASH_WRITE_VERIFIED=0");
#endif
#if !E83_BAM_FLASH_ERASE_VERIFIED
    CHECK(!e83_flasher_erase_start(2u), "apagamento deveria recusar com E83_BAM_FLASH_ERASE_VERIFIED=0");
#endif
}

static void test_recusa_bloco_desconhecido_e_shadow(void)
{
    model_reset();
    e83_flasher_init(1);
#if E83_BAM_FLASH_WRITE_VERIFIED
    uint8_t dw[8] = { 0 };
    CHECK(!e83_flasher_program(0x00080000u, dw, 8u), "HB0 (precisa do HLR) deveria recusar mesmo com o portao ligado");
    CHECK(!e83_flasher_program(E83_SHADOW_ROW_BASE, dw, 8u), "shadow row deveria recusar mesmo com o portao ligado");
#endif
}

#if E83_BAM_FLASH_WRITE_VERIFIED
static void test_programa_l4(void)
{
    model_reset();
    e83_flasher_init(1);
    uint8_t dw[8];
    for (int i = 0; i < 8; ++i) { dw[i] = (uint8_t)(0x10 + i); }
    CHECK(e83_flasher_program(E83_NVM_BLOCK_A, dw, 8u), "programa em L4 deveria passar");
    CHECK(memcmp(m.flash + E83_NVM_BLOCK_A, dw, 8u) == 0, "conteudo gravado em L4 nao bate");
    /* travado de novo: um segundo programa no MESMO offset sem apagar so pode apertar bits (AND), nunca subir */
    uint8_t dw2[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    CHECK(e83_flasher_program(E83_NVM_BLOCK_A, dw2, 8u), "segundo programa (sem mudar bits) deveria passar");
    CHECK(memcmp(m.flash + E83_NVM_BLOCK_A, dw, 8u) == 0, "AND de 0xFF nao deveria mudar nada");

    uint8_t big[64] = { 0 };
    CHECK(!e83_flasher_program(E83_NVM_BLOCK_A, big, sizeof big), "programa maior que a pagina deveria recusar");
    CHECK(!e83_flasher_program(E83_NVM_BLOCK_A + 1u, dw, 8u), "offset nao multiplo de 8 deveria recusar");
}

/* M0 usa o MLOCK (bit 16 do registrador), nao o LLOCK de L0-L5: confirma que o mecanismo generico (so troca o
 * bit mascarado) funciona igual nos dois campos. */
static void test_programa_m0(void)
{
    model_reset();
    e83_flasher_init(1);
    uint8_t dw[8];
    for (int i = 0; i < 8; ++i) { dw[i] = (uint8_t)(0x20 + i); }
    CHECK(e83_flasher_program(0x00040000u, dw, 8u), "programa em M0 deveria passar");
    CHECK(memcmp(m.flash + 0x00040000u, dw, 8u) == 0, "conteudo gravado em M0 nao bate");
}
#endif

#if E83_BAM_FLASH_ERASE_VERIFIED && E83_BAM_FLASH_WRITE_VERIFIED
static void test_apaga_l5(void)
{
    model_reset();
    e83_flasher_init(1);
    memset(m.flash + E83_NVM_BLOCK_B, 0x00u, 8u);   /* sujo, como se tivesse dado da GM */
    int idx = -1;
    for (uint32_t i = 0u; i < e83_flash_blocks_count; ++i) {
        if (e83_flash_blocks[i].addr == E83_NVM_BLOCK_B) { idx = (int)i; }
    }
    CHECK(idx >= 0, "L5 nao esta na tabela de blocos");
    m.busy_polls = 3;
    CHECK(e83_flasher_erase_start((uint32_t)idx), "erase_start em L5 deveria aceitar");
    int8_t r = 0;
    int polls = 0;
    while ((r = e83_flasher_erase_poll()) == 0 && polls < 100) { ++polls; }
    CHECK(r == 1, "apagamento de L5 deveria terminar com sucesso");
    CHECK(polls > 0, "apagamento nao deveria terminar na primeira consulta (busy_polls=3)");
    uint8_t ff[8]; memset(ff, 0xFF, 8u);
    CHECK(memcmp(m.flash + E83_NVM_BLOCK_B, ff, 8u) == 0, "L5 deveria estar 0xFF depois do apagamento");
}
#endif

int main(void)
{
    test_tabela_e_shadow();
    test_crc32();
    test_portao_desligado();
    test_recusa_bloco_desconhecido_e_shadow();
#if E83_BAM_FLASH_WRITE_VERIFIED
    test_programa_l4();
    test_programa_m0();
#endif
#if E83_BAM_FLASH_ERASE_VERIFIED && E83_BAM_FLASH_WRITE_VERIFIED
    test_apaga_l5();
#endif
    if (g_fails == 0) { printf("test_bam_flasher: OK\n"); return 0; }
    printf("test_bam_flasher: %d falha(s)\n", g_fails);
    return 1;
}
