/* FMPLL do MPC5565 (GM ACDelco E83): sobe o clock de sistema a partir do cristal. NAO executado em chip.
 * Fontes: MPC5565 RM Rev. 1.0, cap. 11 (RM) e MPC5565 Data Sheet Rev. 3, Tabela 12 (DS).
 *
 * Configuracao em tempo de compilacao:
 *   E83_XTAL_HZ  frequencia do cristal da E83. OBRIGATORIA e ainda nao medida (Fase 2.4 do plano): o build
 *                falha sem ela. A faixa aceita e 8-20 MHz (DS Tabela 12, crystal reference, PLLCFG[2] baixo).
 *   E83_FSYS_HZ  clock de sistema alvo; padrao 80 MHz, que e seguro para qualquer grade (80/112/132).
 *   E83_FMAX_HZ  fMAX da grade do chip (DS Tabela 1); padrao 82 MHz (grade 80). So aumente depois de ler a
 *                marcacao do encapsulamento.
 *   E83_CLOCK_LOSS_RESET  1 (padrao): perda do cristal ou do PLL reinicia o chip (LOCRE) e o chip so sai do reset
 *                quando o cristal voltar e o PLL travar, ou seja, o motor apaga com as saidas no estado de reset.
 *                0: o FMPLL passa para o auto-clock (RM 11.4.2.6.1), frequencia indeterminada (7,4-17,5 MHz,
 *                DS Tabela 12), e o firmware seguiria com tempos de injecao/ignicao errados. Decisao do projeto.
 */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#define E83_STATIC_ASSERT(c, m) static_assert(c, m)
#define E83_NOEXCEPT noexcept
#else
#define E83_NOEXCEPT
#define E83_STATIC_ASSERT(c, m) _Static_assert(c, m)
#endif

#ifndef E83_XTAL_HZ
#error "E83_XTAL_HZ nao definido: meca o cristal da E83 (Fase 2.4 do plano) e passe -DE83_XTAL_HZ=<Hz>"
#endif
#ifndef E83_FSYS_HZ
#define E83_FSYS_HZ 80000000u
#endif
#ifndef E83_FMAX_HZ
#define E83_FMAX_HZ 82000000u
#endif
#ifndef E83_CLOCK_LOSS_RESET
#define E83_CLOCK_LOSS_RESET 1
#endif

/* PREDIV = 0 (divide por 1) sempre: a errata e2181 diz que PREDIV de 1 a 4 pode travar o PLL sem saida (so
 * desligando o chip), e com cristal de 8-20 MHz o detector de fase ja fica na faixa de 4-20 MHz do DS. */
#define E83_PLL_PREDIV 0u
/* Fsys = Fref x (MFD + 4) / ((PREDIV + 1) x 2^RFD) (RM Tabela 11-9). Com RFD final = 0, fICO = Fsys. */
#define E83_PLL_MFD ((uint32_t)((uint64_t)(E83_FSYS_HZ) * (E83_PLL_PREDIV + 1u) / (E83_XTAL_HZ)) - 4u)

E83_STATIC_ASSERT((E83_XTAL_HZ) >= 8000000u && (E83_XTAL_HZ) <= 20000000u,
                  "cristal fora de 8-20 MHz (DS Tabela 12, crystal reference)");
E83_STATIC_ASSERT(((uint64_t)(E83_FSYS_HZ) * (E83_PLL_PREDIV + 1u)) % (E83_XTAL_HZ) == 0u,
                  "E83_FSYS_HZ nao e multiplo inteiro do cristal com PREDIV = 0: escolha outro alvo");
E83_STATIC_ASSERT((uint64_t)(E83_FSYS_HZ) * (E83_PLL_PREDIV + 1u) / (E83_XTAL_HZ) >= 4u &&
                  (uint64_t)(E83_FSYS_HZ) * (E83_PLL_PREDIV + 1u) / (E83_XTAL_HZ) <= 35u,
                  "MFD fora de 0-31 (RM Tabela 11-9)");
E83_STATIC_ASSERT((E83_FSYS_HZ) >= 48000000u, "fICO abaixo de 48 MHz (DS Tabela 12, spec 21)");
E83_STATIC_ASSERT((E83_FSYS_HZ) <= (E83_FMAX_HZ), "fICO/Fsys acima do fMAX da grade (DS Tabela 12, spec 21)");

enum {
    E83_CLOCK_OK = 0,
    E83_CLOCK_ERR_MODE = -1,           /* o chip nao subiu em crystal reference (PLLCFG/RSTCFG): nada foi escrito */
    E83_CLOCK_ERR_LOCK_TIMEOUT = -2,   /* FMPLL nao travou: segue no clock intermediario (Fsys/2), sem LOLRE */
};

/* Sobe o FMPLL para E83_FSYS_HZ (RM 11.4.3.1, sem modulacao de frequencia). Chamar uma vez, no inicio do main,
 * com interrupcoes desligadas e antes de configurar qualquer temporizador ou serial (a busca de travamento varre
 * a frequencia, RM 11.4.3.1). Antes de escrever confere, no FMPLL_SYNSR, que o chip subiu em crystal reference
 * (MODE = PLLSEL = PLLREF = 1); em bypass ou 1:1 o MFD nao vale e a rotina retorna E83_CLOCK_ERR_MODE.
 * Os wait states da Flash ficam os do reset (os mais lentos, validos em qualquer frequencia); depois de travar,
 * chame e83_flash_biu_init(). Liga o reset por perda de travamento (LOLRE, recomendado pelo RM 11.4.2.5) e a
 * deteccao de perda de clock (LOCEN), com reset (LOCRE) conforme E83_CLOCK_LOSS_RESET.
 * Em erro, o chamador nao deve seguir para o eTPU: a referencia e ir para o trap (reset por software). */
int32_t e83_clock_init(void);

#ifdef __cplusplus
}
#endif
