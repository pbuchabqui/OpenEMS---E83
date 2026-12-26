/* Estagio 1 do bootloader de 2 estagios (boot_proto.h, boot_image.h). NAO executado em chip.
 *
 * O salto entrega o chip ao estagio 2 como num reset: o crt0 e o main dele refazem tudo, inclusive o FMPLL. Por isso
 * o CAN (que conta no clock do sistema) e parado antes. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Confere cabecalho e CRC da imagem em M0, so com leitura protegida contra ECC. true: *entry e o _start dela. */
bool e83_boot_app_valid(uint32_t *entry);

/* Janela de boot e, se pedido ou se nao houver app valido, modo de atualizacao. So retorna com um app valido:
 * devolve o _start dele. */
uint32_t e83_boot_run(void);

/* Espera a ultima resposta sair, para o CAN e salta. */
void e83_boot_jump(uint32_t entry) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif
