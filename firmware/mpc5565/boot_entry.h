/* Marca de entrada entre o estagio 1 (bootloader.cpp) e o estagio 2 (aplicacao real, main_e83.cpp). NAO
 * executado em chip.
 *
 * Problema: um salto por software do estagio 1 para o estagio 2 NAO e um reset de hardware de verdade. Coisas
 * que o main_e83.cpp hoje refaz sempre, incondicionalmente, assumindo reset de verdade, sao arriscadas de
 * repetir num salto - religar o FMPLL (clock.c) reconfiguraria os divisores e esperaria travar de novo, podendo
 * interromper o clock do sistema bem no meio de algo que o estagio 1 ja tenha em andamento (CAN, Flash).
 *
 * Solucao: o estagio 1, antes de saltar, poe um valor fixo em r3; o crt0.S (_start) captura isso no primeiro
 * registrador livre, ANTES de qualquer instrucao mexer em r3, e so grava aqui DEPOIS de zerar a .bss (senao
 * o proprio zero apagaria o valor). main_e83.cpp confere esta variavel bem no inicio do openems_init().
 *
 * Risco residual, aceito e documentado (nao eliminado): num reset de hardware de VERDADE (sem bootloader), o
 * valor de r3 no boot nao e definido pelo core nem pelo RM (so MSR/BUCSR/MCSR tem valor de reset documentado) -
 * por pura coincidencia ele poderia bater com E83_BOOT_REASON_JUMPED (1 chance em 2^32). Se isso acontecer, o
 * clock_init seria pulado por engano num boot de verdade, e o sistema ficaria sem o FMPLL travado (o proprio
 * g_clock_ok trata esse caso como falha seca, nao perigo imediato - so sem eTPU/sincronismo, ver main_e83.cpp).
 * Mesma convencao usada por bootloaders reais (ex.: ATAGS do Linux/ARM, registrador fixo com valor fixo); nao
 * foi reforcada com um segundo registrador porque o risco ja e desprezivel e dobrar a logica no crt0.S custaria
 * mais clareza do que o residual de risco justifica - revisitar se algum dia isso disparar sem explicacao. */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define E83_BOOT_REASON_JUMPED 0xB007B007u

/* Escrito pelo crt0.S logo apos zerar a .bss, com o r3 de entrada. Boot normal (reset de hardware, sem
 * bootloader): nao e E83_BOOT_REASON_JUMPED (ver risco residual acima). */
extern uint32_t e83_boot_entry_reason;

/* Primeiro endereco de M0 (mpc5565_e83.ld, secao .stage2hdr): guarda o _start de verdade do estagio 2, gravado
 * pelo linker em tempo de build (nao muda com o tamanho do binario). O estagio 1 (bootloader.cpp) le este
 * ponteiro e salta para la, igual o RCHW faz para o boot direto - um nivel acima. */
#define E83_STAGE2_ENTRY_PTR_ADDR 0x00040000u

#ifdef __cplusplus
}
#endif
