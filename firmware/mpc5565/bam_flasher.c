/* Gravador de Flash de uso geral: ver bam_flasher.h. NAO executado em chip. */
#include "bam_flasher.h"
#include "flash_nvm.h"     /* e83_nvm_safe_copy (crt0.S), E83_NVM_DW/E83_NVM_PAGE via nvm_layout.h */
#include "nvm_layout.h"

/* Mesmos registradores do flash_nvm.c (RM Tabela 13-4), mais o HLR/HSR do array alto (bam_flasher.h): um
 * unico modulo de Flash, tres registradores de bloqueio. Offset do HLR (0x08) e senha (0xB2B22222) e do HSR
 * (0x14) vieram do mesmo cruzamento com a fonte aberta de terceiros que confirmou a tabela em si - encaixam
 * exatamente no espaco entre LMLR e SLMLR, sem sobrepor nada que o flash_nvm.c ja usa. */
#define FLASH_MCR_ADDR   (E83_FLASH_REG_BASE + 0x00u)
#define FLASH_LMLR_ADDR  (E83_FLASH_REG_BASE + 0x04u)
#define FLASH_HLR_ADDR   (E83_FLASH_REG_BASE + 0x08u)
#define FLASH_SLMLR_ADDR (E83_FLASH_REG_BASE + 0x0Cu)
#define FLASH_LMSR_ADDR  (E83_FLASH_REG_BASE + 0x10u)
#define FLASH_HSR_ADDR   (E83_FLASH_REG_BASE + 0x14u)

#define MCR_EER  0x00008000u
#define MCR_RWE  0x00004000u
#define MCR_DONE 0x00000400u
#define MCR_PEG  0x00000200u
#define MCR_PGM  0x00000010u
#define MCR_PSUS 0x00000008u
#define MCR_ERS  0x00000004u
#define MCR_ESUS 0x00000002u
#define MCR_EHV  0x00000001u
#define LMLR_LME  0x80000000u
#define SLMLR_SLE 0x80000000u
#define HLR_HBE   0x80000000u

#define TB_PER_MS (E83_FSYS_HZ / 1000u)
#define PROGRAM_TIMEOUT_TB (20u * TB_PER_MS)
/* 6 s para 64 KB (flash_nvm.h), escalado pelo tamanho do bloco; aproximacao, nao vem de uma linha da Tabela 14
 * do DS para cada tamanho possivel de bloco M. */
#define ERASE_TIMEOUT_TB(size) ((6000ull * TB_PER_MS) * (((uint64_t)(size) + 65535u) / 65536u))

/* Tabela de blocos. Geometria e bit de todos: cruzados com o driver de boot serial de terceiros, codigo
 * aberto, para a mesma familia de chip (MPC5553/5554/5566/5567 - a MPC5565 nao aparece nominalmente la). Bate
 * exatamente com L4/L5 (64 KB cada, ja confirmados por este projeto via nvm_layout.h): e essa batida exata
 * que da confianca no resto, nao uma garantia por si so - nada disto foi medido na placa real.
 * L0-L5 (LLOCK) e M0/M1 (MLOCK, os 4 bits logo acima dos 16 do LLOCK) ficam no par LMLR+SLMLR, "bit da
 * posicao = indice do bloco no array", do jeito que o RM ja confirma para L4/L5. HB0-HB11 (HBLOCK) ficam no
 * HLR (bam_flasher.h), mesmo padrao de bit, mas registrador proprio e sem par-sombra. */
const struct e83_flash_block e83_flash_blocks[] = {
    { 0x00000000u, 0x00004000u, 0u, false },   /* L0: RCHW + vetor (mpc5565_e83.ld), 16 KB */
    { 0x00004000u, 0x00004000u, 1u, false },   /* L1: livre, 16 KB */
    { 0x00008000u, 0x0000C000u, 2u, false },   /* L2: livre, 48 KB */
    { 0x00014000u, 0x0000C000u, 3u, false },   /* L3: livre, 48 KB */
    { E83_NVM_BLOCK_A, E83_NVM_BLOCK_SIZE, 4u, false },   /* L4 = E83_NVM_LSEL_A (nvm_layout.h), 64 KB */
    { E83_NVM_BLOCK_B, E83_NVM_BLOCK_SIZE, 5u, false },   /* L5 = E83_NVM_LSEL_B (nvm_layout.h), 64 KB */
    { 0x00040000u, 0x00020000u, 16u, false },  /* M0: 128 KB, MLOCK bit 0 = bit 16 do registrador */
    { 0x00060000u, 0x00020000u, 17u, false },  /* M1: 128 KB, MLOCK bit 1 = bit 17 do registrador */
    { 0x00080000u, 0x00020000u, 0u, true },    /* HB0: 128 KB, HBLOCK bit 0 do HLR */
    { 0x000A0000u, 0x00020000u, 1u, true },    /* HB1 */
    { 0x000C0000u, 0x00020000u, 2u, true },    /* HB2 */
    { 0x000E0000u, 0x00020000u, 3u, true },    /* HB3 */
    { 0x00100000u, 0x00020000u, 4u, true },    /* HB4 */
    { 0x00120000u, 0x00020000u, 5u, true },    /* HB5 */
    { 0x00140000u, 0x00020000u, 6u, true },    /* HB6 */
    { 0x00160000u, 0x00020000u, 7u, true },    /* HB7 */
    { 0x00180000u, 0x00020000u, 8u, true },    /* HB8 */
    { 0x001A0000u, 0x00020000u, 9u, true },    /* HB9 */
    { 0x001C0000u, 0x00020000u, 10u, true },   /* HB10 */
    { 0x001E0000u, 0x00020000u, 11u, true },   /* HB11: termina em 0x001FFFFF, fim da Flash de 2 MB */
};
const uint32_t e83_flash_blocks_count = (uint32_t)(sizeof e83_flash_blocks / sizeof e83_flash_blocks[0]);

#ifdef E83_HOST_TEST
uint32_t e83_test_rd(uint32_t addr);
void e83_test_wr(uint32_t addr, uint32_t v);
uint64_t e83_test_tb(void);
void e83_test_prefetch(int on);
uint32_t e83_test_safe_copy(uint32_t addr, uint32_t *dst, uint32_t nwords);
uint32_t e83_test_ee_on(void);
void e83_test_ee_restore(uint32_t msr);
#define RD(a)       e83_test_rd(a)
#define WR(a, v)    e83_test_wr((a), (v))
#define TB()        e83_test_tb()
#define PREFETCH(o) e83_test_prefetch(o)
#define SAFE_COPY(a, d, n) e83_test_safe_copy((a), (d), (n))
#define EE_ON()     e83_test_ee_on()
#define EE_RESTORE(m) e83_test_ee_restore(m)
#define MSYNC()     ((void)0)
#else
#include "flash_biu.h"
#include "timebase.h"
static inline uint32_t RD(uint32_t a) { return *(volatile uint32_t *)a; }
static inline void WR(uint32_t a, uint32_t v) { *(volatile uint32_t *)a = v; }
#define TB()        e83_tb_read()
#define PREFETCH(o) e83_flash_biu_prefetch(o)
#define SAFE_COPY(a, d, n) e83_nvm_safe_copy((const volatile uint32_t *)(a), (d), (n))
static inline uint32_t EE_ON(void)
{
    uint32_t msr;
    __asm__ volatile("mfmsr %0\n\twrteei 1" : "=r"(msr) : : "memory");
    return msr;
}
static inline void EE_RESTORE(uint32_t msr) { __asm__ volatile("wrtee %0" : : "r"(msr) : "memory"); }
#define MSYNC()     __asm__ volatile("msync" ::: "memory")
#endif

volatile struct e83_flasher_diag e83_flasher_diag;

static int s_ready;
static int s_erasing;
static int s_erase_aborted;
static uint64_t s_erase_t0;
static uint32_t s_erase_bit;
static uint32_t s_erase_size;
static bool s_erase_high;

void e83_flasher_init(int clock_ok) E83_NOEXCEPT { s_ready = clock_ok != 0; }

bool e83_flasher_write_enabled(void) E83_NOEXCEPT { return s_ready && E83_BAM_FLASH_WRITE_VERIFIED != 0; }
bool e83_flasher_erase_enabled(void) E83_NOEXCEPT { return s_ready && E83_BAM_FLASH_ERASE_VERIFIED != 0; }

bool e83_flasher_in_shadow(uint32_t addr, uint32_t len) E83_NOEXCEPT
{
    if (len == 0u) { return false; }
    const uint32_t end = addr + len;   /* so chamado com faixas pequenas; estouro trataria como "toca" abaixo */
    const uint32_t sbase = E83_SHADOW_ROW_BASE, send = E83_SHADOW_ROW_BASE + E83_SHADOW_ROW_SIZE;
    if (end <= addr) { return true; }  /* estourou: nao assumir que esta fora */
    return addr < send && end > sbase;
}

const struct e83_flash_block *e83_flasher_find_block(uint32_t addr, uint32_t len) E83_NOEXCEPT
{
    if (len == 0u || addr + len < addr) { return 0; }
    for (uint32_t i = 0u; i < e83_flash_blocks_count; ++i) {
        const struct e83_flash_block *b = &e83_flash_blocks[i];
        if (addr >= b->addr && addr + len <= b->addr + b->size) { return b; }
    }
    return 0;
}

static int flash_idle(void)
{
    const uint32_t mcr = RD(FLASH_MCR_ADDR);
    return (mcr & MCR_DONE) != 0u && (mcr & (MCR_PGM | MCR_PSUS | MCR_ERS | MCR_ESUS | MCR_EHV)) == 0u;
}

/* Array alto (blk->high): um registrador so, sem par-sombra (bam_flasher.h). Array baixo/medio: os mesmos
 * dois registradores redundantes do flash_nvm.c - so destrava se os DOIS concordarem. */
static int block_unlock(const struct e83_flash_block *blk)
{
    const uint32_t mask = 1u << blk->lock_bit;
    if (blk->high) {
        if ((RD(FLASH_HLR_ADDR) & HLR_HBE) == 0u) { WR(FLASH_HLR_ADDR, E83_FLASH_HLR_PASSWORD); }
        if ((RD(FLASH_HLR_ADDR) & HLR_HBE) == 0u) { return 0; }
        WR(FLASH_HLR_ADDR, RD(FLASH_HLR_ADDR) & ~mask);
        return (RD(FLASH_HLR_ADDR) & mask) == 0u;
    }
    if ((RD(FLASH_LMLR_ADDR) & LMLR_LME) == 0u) { WR(FLASH_LMLR_ADDR, E83_FLASH_LMLR_PASSWORD); }
    if ((RD(FLASH_SLMLR_ADDR) & SLMLR_SLE) == 0u) { WR(FLASH_SLMLR_ADDR, E83_FLASH_SLMLR_PASSWORD); }
    if ((RD(FLASH_LMLR_ADDR) & LMLR_LME) == 0u || (RD(FLASH_SLMLR_ADDR) & SLMLR_SLE) == 0u) { return 0; }
    WR(FLASH_LMLR_ADDR, RD(FLASH_LMLR_ADDR) & ~mask);
    WR(FLASH_SLMLR_ADDR, RD(FLASH_SLMLR_ADDR) & ~mask);
    return (RD(FLASH_LMLR_ADDR) & mask) == 0u && (RD(FLASH_SLMLR_ADDR) & mask) == 0u;
}

static void block_lock_raw(uint32_t bit, bool high)
{
    const uint32_t mask = 1u << bit;
    if (high) { WR(FLASH_HLR_ADDR, RD(FLASH_HLR_ADDR) | mask); return; }
    WR(FLASH_LMLR_ADDR, RD(FLASH_LMLR_ADDR) | mask);
    WR(FLASH_SLMLR_ADDR, RD(FLASH_SLMLR_ADDR) | mask);
}

static void block_lock(const struct e83_flash_block *blk) { block_lock_raw(blk->lock_bit, blk->high); }

static void mcr_set(uint32_t bits) { WR(FLASH_MCR_ADDR, (RD(FLASH_MCR_ADDR) & ~(MCR_EER | MCR_RWE)) | bits); }
static void mcr_clear(uint32_t bits) { WR(FLASH_MCR_ADDR, RD(FLASH_MCR_ADDR) & ~(MCR_EER | MCR_RWE | bits)); }

static int wait_done(uint64_t timeout_tb)
{
    const uint64_t t0 = TB();
    while ((RD(FLASH_MCR_ADDR) & MCR_DONE) == 0u) {
        if (TB() - t0 > timeout_tb) { return 0; }
    }
    return 1;
}

bool e83_flasher_program(uint32_t addr, const void *src, uint32_t len) E83_NOEXCEPT
{
    if (!e83_flasher_write_enabled() || s_erasing || src == 0 || len == 0u ||
        len > E83_NVM_PAGE || (len % E83_NVM_DW) != 0u || (addr % E83_NVM_DW) != 0u) {
        ++e83_flasher_diag.refused;
        return false;
    }
    if (e83_flasher_in_shadow(addr, len)) { ++e83_flasher_diag.refused; return false; }
    const struct e83_flash_block *blk = e83_flasher_find_block(addr, len);
    if (blk == 0 || blk->lock_bit == E83_FLASH_BLOCK_UNKNOWN_BIT ||
        addr / E83_NVM_PAGE != (addr + len - 1u) / E83_NVM_PAGE) {
        ++e83_flasher_diag.refused;
        return false;
    }
    if (!flash_idle()) { ++e83_flasher_diag.refused; return false; }
    if (!block_unlock(blk)) { block_lock(blk); ++e83_flasher_diag.refused; return false; }
    PREFETCH(0);
    mcr_set(MCR_PGM);
    MSYNC();
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0u; i < len; i += 4u) {
        uint32_t w;
        uint8_t *wp = (uint8_t *)&w;
        for (uint32_t k = 0u; k < 4u; ++k) { wp[k] = s[i + k]; }
        WR(addr + i, w);
    }
    MSYNC();
    mcr_set(MCR_EHV);
    int ok = wait_done(PROGRAM_TIMEOUT_TB);
    if (!ok) {
        ++e83_flasher_diag.timeouts;
        mcr_clear(MCR_EHV);
        (void)wait_done(PROGRAM_TIMEOUT_TB);
    }
    const int peg = (RD(FLASH_MCR_ADDR) & MCR_PEG) != 0u;
    mcr_clear(MCR_EHV);
    mcr_clear(MCR_PGM);
    PREFETCH(1);
    block_lock(blk);
    if (ok && !peg) { ++e83_flasher_diag.peg_failures; }
    return ok && peg;
}

bool e83_flasher_erase_start(uint32_t idx) E83_NOEXCEPT
{
    if (!e83_flasher_erase_enabled() || s_erasing || idx >= e83_flash_blocks_count) {
        ++e83_flasher_diag.refused;
        return false;
    }
    const struct e83_flash_block *blk = &e83_flash_blocks[idx];
    if (blk->lock_bit == E83_FLASH_BLOCK_UNKNOWN_BIT || e83_flasher_in_shadow(blk->addr, blk->size) ||
        !flash_idle()) {
        ++e83_flasher_diag.refused;
        return false;
    }
    if (!block_unlock(blk)) { block_lock(blk); ++e83_flasher_diag.refused; return false; }
    const uint32_t sel_addr = blk->high ? FLASH_HSR_ADDR : FLASH_LMSR_ADDR;
    const uint32_t sel = 1u << blk->lock_bit;
    PREFETCH(0);
    mcr_set(MCR_ERS);
    MSYNC();
    WR(sel_addr, sel);
    MSYNC();
    if (RD(sel_addr) != sel) {
        WR(sel_addr, 0u);
        mcr_clear(MCR_ERS);
        PREFETCH(1);
        block_lock(blk);
        ++e83_flasher_diag.refused;
        return false;
    }
    WR(blk->addr, 0xFFFFFFFFu);
    MSYNC();
    mcr_set(MCR_EHV);
    s_erasing = 1;
    s_erase_aborted = 0;
    s_erase_t0 = TB();
    s_erase_bit = blk->lock_bit;
    s_erase_size = blk->size;
    s_erase_high = blk->high;
    return true;
}

int8_t e83_flasher_erase_poll(void) E83_NOEXCEPT
{
    if (!s_erasing) { return -1; }
    if ((RD(FLASH_MCR_ADDR) & MCR_DONE) == 0u) {
        if (!s_erase_aborted && TB() - s_erase_t0 > ERASE_TIMEOUT_TB(s_erase_size)) {
            ++e83_flasher_diag.timeouts;
            s_erase_aborted = 1;
            mcr_clear(MCR_EHV);
        }
        return 0;
    }
    const int peg = (RD(FLASH_MCR_ADDR) & MCR_PEG) != 0u;
    mcr_clear(MCR_EHV);
    mcr_clear(MCR_ERS);
    PREFETCH(1);
    block_lock_raw(s_erase_bit, s_erase_high);
    s_erasing = 0;
    if (!s_erase_aborted && !peg) { ++e83_flasher_diag.peg_failures; }
    return (!s_erase_aborted && peg) ? 1 : -1;
}

bool e83_flasher_read(uint32_t addr, void *dst, uint32_t len) E83_NOEXCEPT
{
    if (dst == 0 || len == 0u || ((addr | len) & 3u) != 0u || addr + len < addr) { return false; }
    if (s_erasing || !flash_idle()) { return false; }
    uint8_t *d = (uint8_t *)dst;
    uint32_t a = addr;
    uint32_t buf[8];
    uint32_t fault = 0u;
    const uint32_t msr = EE_ON();
    while (len != 0u) {
        const uint32_t n = len < sizeof buf ? len : (uint32_t)sizeof buf;
        fault |= SAFE_COPY(a, buf, n / 4u);
        const uint8_t *b = (const uint8_t *)buf;
        for (uint32_t i = 0u; i < n; ++i) { d[i] = b[i]; }
        d += n; a += n; len -= n;
    }
    EE_RESTORE(msr);
    if (fault != 0u) { ++e83_flasher_diag.ecc_faults; return false; }
    return true;
}

/* CRC-32 (polinomio 0xEDB88320, reflectido, igual ao usado por zlib/PNG): tabela calculada em tempo de
 * execucao (sem reservar 1 KB de rodata so para isso numa imagem de SRAM que tem teto de 16 KB). */
uint32_t e83_flasher_crc32(const void *data, uint32_t len, uint32_t seed) E83_NOEXCEPT
{
    uint32_t crc = ~seed;
    const uint8_t *p = (const uint8_t *)data;
    for (uint32_t i = 0u; i < len; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = (uint32_t)(-(int32_t)(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}
