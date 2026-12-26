/* Fluxo de bytes sobre CAN para o bootloader (boot_proto.h). NAO executado em chip.
 *
 * Abstrai os quadros de 8 B do can_e83.cpp (openems_port/can_e83.h, contrato ems::hal::can0_* do OpenEMS) num
 * fluxo continuo de bytes, do mesmo jeito que uart.h ja faz para o bam_flasher_main.c: assim o loop de comando
 * do bootloader (bootloader.cpp) e quase identico ao do bam_flasher_main.c, so trocando a origem dos bytes.
 *
 * So quadros padrao (11 bits) com o ID E83_BOOTCAN_CMD_ID sao aceitos no RX; os demais (trafego real do barramento,
 * se algum dia isso rodar com o chicote ligado) sao ignorados aqui - quem decide isso e o can0_rx_pop do driver,
 * que so entrega quadro padrao mesmo (ver can_e83.cpp). TX sempre manda com E83_BOOTCAN_RSP_ID, DLC = bytes
 * pendentes (1-8), preenchido so com o que foi empilhado ate o kick. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void e83_bootcan_init(void);

/* Recupera o controlador de bus-off. Chamar em toda espera. */
void e83_bootcan_service(void);

/* Tira um byte do proximo quadro com ID de comando ja recebido; false se nao ha nenhum pendente. */
bool e83_bootcan_rx_pop(uint8_t *b);

/* Empilha um byte no quadro de saida em montagem; manda sozinho ao completar 8 B. Sempre aceita (fila local). */
void e83_bootcan_tx_push(uint8_t b);

/* Espera limitada (100 ms, com kick no watchdog): sem ninguem no barramento o quadro e descartado.
 * Manda o quadro de saida em montagem mesmo incompleto (DLC = bytes pendentes); nao-operacao se vazio. Chamar
 * depois de cada resposta, do mesmo jeito que o e83_uart_tx_kick() do bam_flasher_main.c. */
void e83_bootcan_tx_kick(void);

#ifdef __cplusplus
}
#endif
