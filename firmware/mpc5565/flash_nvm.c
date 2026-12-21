/* Driver da Flash para a NVM da E83: ver flash_nvm.h. NAO executado em chip. */
#include "flash_nvm.h"
#include "nvm_layout.h"

/* Registradores do modulo de Flash (RM Tabela 13-4). */
#define FLASH_MCR_ADDR   (E83_FLASH_REG_BASE + 0x00u)
#define FLASH_LMLR_ADDR  (E83_FLASH_REG_BASE + 0x04u)
#define FLASH_SLMLR_ADDR (E83_FLASH_REG_BASE + 0x0Cu)
#define FLASH_LMSR_ADDR  (E83_FLASH_REG_BASE + 0x10u)

/* FLASH_MCR (RM Fig. 13-4 / Tabela 13-5), bit n = 1 << (31 - n). */
#define MCR_EER  0x00008000u   /* 16, w1c */
#define MCR_RWE  0x00004000u   /* 17, w1c */
#define MCR_DONE 0x00000400u   /* 21 */
#define MCR_PEG  0x00000200u   /* 22 */
#define MCR_PGM  0x00000010u   /* 27 */
#define MCR_PSUS 0x00000008u   /* 28 */
#define MCR_ERS  0x00000004u   /* 29 */
#define MCR_ESUS 0x00000002u   /* 30 */
#define MCR_EHV  0x00000001u   /* 31 */
#define LMLR_LME  0x80000000u  /* bit 0 (RM Tabela 13-7) */
#define SLMLR_SLE 0x80000000u  /* bit 0 (RM Tabela 13-9) */
#define NVM_LOCK_BITS (E83_NVM_LSEL_A | E83_NVM_LSEL_B)   /* LLOCK/SLLOCK/LSEL de L4 e L5 */

/* Portao do apagamento (como o E83_INJ_PADS_VERIFIED do prime): 0 ate a bancada confirmar, com um PROGRAMA, que
   E83_NVM_LSEL_A/B escolhem L4/L5 (flash_nvm.h, itens 1-2). Com 0, erase_start recusa sem tocar em registrador. */
#ifndef E83_NVM_ERASE_VERIFIED
#define E83_NVM_ERASE_VERIFIED 0
#endif

#define TB_PER_MS (E83_FSYS_HZ / 1000u)   /* o TB conta no clock do sistema (crt0, HID0[SEL_TBCLK] = 0) */
#define PROGRAM_TIMEOUT_TB (20u * TB_PER_MS)
#define ERASE_TIMEOUT_TB   (6000ull * TB_PER_MS)

#ifdef E83_HOST_TEST
/* Teste de host (firmware/mpc5565/test_flash_nvm.c): registradores, Flash, TB, BIU e copia protegida falsos. */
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

volatile struct e83_nvm_flash_diag e83_nvm_flash_diag;

static int s_ready;
static int s_erasing;
static int s_erase_aborted;
static uint64_t s_erase_t0;

void e83_nvm_flash_init(int clock_ok) E83_NOEXCEPT { s_ready = clock_ok != 0; }

bool e83_nvm_port_erase_enabled(void) E83_NOEXCEPT { return s_ready && E83_NVM_ERASE_VERIFIED != 0; }

/* Escreve o MCR sem tocar nos w1c (EER/RWE escritos com 0 nao mudam). Um bit por escrita: o RM (13.3.2.1.1)
 * trava combinacoes escritas juntas. */
static void mcr_set(uint32_t bits) { WR(FLASH_MCR_ADDR, (RD(FLASH_MCR_ADDR) & ~(MCR_EER | MCR_RWE)) | bits); }
static void mcr_clear(uint32_t bits) { WR(FLASH_MCR_ADDR, RD(FLASH_MCR_ADDR) & ~(MCR_EER | MCR_RWE | bits)); }

/* Modulo parado: sem programa, apagamento, suspensao nem alta tensao. */
static int flash_idle(void)
{
    const uint32_t mcr = RD(FLASH_MCR_ADDR);
    return (mcr & MCR_DONE) != 0u && (mcr & (MCR_PGM | MCR_PSUS | MCR_ERS | MCR_ESUS | MCR_EHV)) == 0u;
}

/* Destrava so L4/L5 nos dois registradores (o lock final e o OU dos dois). */
static int nvm_unlock(void)
{
    if ((RD(FLASH_LMLR_ADDR) & LMLR_LME) == 0u) { WR(FLASH_LMLR_ADDR, E83_FLASH_LMLR_PASSWORD); }
    if ((RD(FLASH_SLMLR_ADDR) & SLMLR_SLE) == 0u) { WR(FLASH_SLMLR_ADDR, E83_FLASH_SLMLR_PASSWORD); }
    if ((RD(FLASH_LMLR_ADDR) & LMLR_LME) == 0u || (RD(FLASH_SLMLR_ADDR) & SLMLR_SLE) == 0u) { return 0; }
    WR(FLASH_LMLR_ADDR, RD(FLASH_LMLR_ADDR) & ~NVM_LOCK_BITS);
    WR(FLASH_SLMLR_ADDR, RD(FLASH_SLMLR_ADDR) & ~NVM_LOCK_BITS);
    return (RD(FLASH_LMLR_ADDR) & NVM_LOCK_BITS) == 0u && (RD(FLASH_SLMLR_ADDR) & NVM_LOCK_BITS) == 0u;
}

static void nvm_lock(void)
{
    WR(FLASH_LMLR_ADDR, RD(FLASH_LMLR_ADDR) | NVM_LOCK_BITS);
    WR(FLASH_SLMLR_ADDR, RD(FLASH_SLMLR_ADDR) | NVM_LOCK_BITS);
}

static int wait_done(uint64_t timeout_tb)
{
    const uint64_t t0 = TB();
    while ((RD(FLASH_MCR_ADDR) & MCR_DONE) == 0u) {
        if (TB() - t0 > timeout_tb) { return 0; }
    }
    return 1;
}

static int range_ok(uint32_t off, uint32_t len)
{
    return len != 0u && off < 2u * E83_NVM_BLOCK_SIZE && len <= 2u * E83_NVM_BLOCK_SIZE - off;
}

bool e83_nvm_port_read(uint32_t off, void *dst, uint32_t len) E83_NOEXCEPT
{
    if (dst == 0 || !range_ok(off, len) || ((off | len) & 3u) != 0u) { return false; }
    if (s_erasing || !flash_idle()) { return false; }
    uint8_t *d = (uint8_t *)dst;
    uint32_t addr = E83_NVM_BLOCK_A + off;
    uint32_t buf[8];
    uint32_t fault = 0u;
    const uint32_t msr = EE_ON();
    while (len != 0u) {
        const uint32_t n = len < sizeof buf ? len : (uint32_t)sizeof buf;
        fault |= SAFE_COPY(addr, buf, n / 4u);
        const uint8_t *b = (const uint8_t *)buf;
        for (uint32_t i = 0u; i < n; ++i) { d[i] = b[i]; }
        d += n; addr += n; len -= n;
    }
    EE_RESTORE(msr);
    if (fault != 0u) {
        ++e83_nvm_flash_diag.ecc_faults;
        return false;
    }
    return true;
}

bool e83_nvm_port_program(uint32_t off, const void *src, uint32_t len) E83_NOEXCEPT
{
    if (!s_ready || s_erasing || src == 0) { return false; }
    if (!range_ok(off, len) || len > E83_NVM_PAGE || (len % E83_NVM_DW) != 0u || (off % E83_NVM_DW) != 0u ||
        off / E83_NVM_PAGE != (off + len - 1u) / E83_NVM_PAGE) {
        return false;
    }
    if (!flash_idle()) { return false; }
    if (!nvm_unlock()) { nvm_lock(); return false; }
    PREFETCH(0);
    mcr_set(MCR_PGM);                                         /* passo 1 */
    /* Barreira: o MCR (Bridge A, guarded) e o array (Flash, sem G) sao espacos diferentes; sem msync o Book E nao
       garante que a escrita do PGM chegue antes do interlock. */
    MSYNC();
    const uint8_t *s = (const uint8_t *)src;
    const uint32_t addr = E83_NVM_BLOCK_A + off;
    for (uint32_t i = 0u; i < len; i += 4u) {                 /* passos 2-3: interlock e escritas da pagina */
        uint32_t w;
        uint8_t *wp = (uint8_t *)&w;
        for (uint32_t k = 0u; k < 4u; ++k) { wp[k] = s[i + k]; }
        WR(addr + i, w);
    }
    MSYNC();
    mcr_set(MCR_EHV);                                         /* passo 4 */
    int ok = wait_done(PROGRAM_TIMEOUT_TB);                   /* passo 5 */
    if (!ok) {
        ++e83_nvm_flash_diag.timeouts;
        mcr_clear(MCR_EHV);                                   /* aborto: PEG = 0, dados indeterminados */
        (void)wait_done(PROGRAM_TIMEOUT_TB);
    }
    const int peg = (RD(FLASH_MCR_ADDR) & MCR_PEG) != 0u;     /* passo 6 */
    mcr_clear(MCR_EHV);                                       /* passo 7 */
    mcr_clear(MCR_PGM);                                       /* passo 9 */
    PREFETCH(1);
    nvm_lock();
    if (ok && !peg) { ++e83_nvm_flash_diag.peg_failures; }
    return ok && peg;
}

bool e83_nvm_port_erase_start(uint8_t blk) E83_NOEXCEPT
{
    if (!e83_nvm_port_erase_enabled() || s_erasing || blk > 1u || !flash_idle()) { return false; }
    if (!nvm_unlock()) { nvm_lock(); return false; }
    const uint32_t sel = blk ? E83_NVM_LSEL_B : E83_NVM_LSEL_A;
    PREFETCH(0);
    mcr_set(MCR_ERS);                                         /* passo 1 */
    MSYNC();
    WR(FLASH_LMSR_ADDR, sel);                                 /* passo 2: so o bloco escolhido */
    MSYNC();
    if (RD(FLASH_LMSR_ADDR) != sel) {
        WR(FLASH_LMSR_ADDR, 0u);
        mcr_clear(MCR_ERS);                                   /* passo 9 sem EHV: termina sem apagar */
        PREFETCH(1);
        nvm_lock();
        return false;
    }
    WR(E83_NVM_BLOCK_A + (uint32_t)blk * E83_NVM_BLOCK_SIZE, 0xFFFFFFFFu);   /* passo 3: interlock */
    MSYNC();
    mcr_set(MCR_EHV);                                         /* passo 4 */
    s_erasing = 1;
    s_erase_aborted = 0;
    s_erase_t0 = TB();
    return true;
}

int8_t e83_nvm_port_erase_poll(void) E83_NOEXCEPT
{
    if (!s_erasing) { return -1; }
    if ((RD(FLASH_MCR_ADDR) & MCR_DONE) == 0u) {              /* passo 5 */
        if (!s_erase_aborted && TB() - s_erase_t0 > ERASE_TIMEOUT_TB) {
            ++e83_nvm_flash_diag.timeouts;
            s_erase_aborted = 1;
            mcr_clear(MCR_EHV);                               /* aborto: o bloco fica indeterminado */
        }
        return 0;
    }
    const int peg = (RD(FLASH_MCR_ADDR) & MCR_PEG) != 0u;     /* passo 6 */
    mcr_clear(MCR_EHV);                                       /* passo 7 */
    mcr_clear(MCR_ERS);                                       /* passo 9 */
    /* O LMSR fica com o bloco escolhido: o RM nao diz se ele volta a ser gravavel depois do interlock, e o proximo
       apagamento grava o LMSR de novo dentro da janela (ERS = 1, antes do interlock). Sem ERS + interlock + EHV
       nada e apagado. */
    PREFETCH(1);
    nvm_lock();
    s_erasing = 0;
    if (!s_erase_aborted && !peg) { ++e83_nvm_flash_diag.peg_failures; }
    return (!s_erase_aborted && peg) ? 1 : -1;
}
