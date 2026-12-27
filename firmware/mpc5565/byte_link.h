/* Fluxo de bytes das imagens carregadas pelo BAM (leitor.h, bam_flasher.h), igual na eSCI A e no CAN A. NAO executado
 * em chip. Toda espera e limitada: sem ninguem do outro lado a resposta e descartada. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct e83_byte_link {
    bool (*rx)(uint8_t *b);   /* false: nada recebido */
    bool (*tx)(uint8_t b);    /* false: ninguem do outro lado, desistir da resposta */
    void (*flush)(void);
};

extern const struct e83_byte_link e83_link_uart;   /* byte_link_uart.c: 115200 */
extern const struct e83_byte_link e83_link_can;    /* byte_link_can.c: 500 kbit/s, IDs do boot_proto.h */
void e83_link_uart_init(void);                     /* depois do PLL travar */
void e83_link_can_init(void);

/* Quem linka fornece: kick no watchdog do nucleo e no externo. Chamada em toda espera. */
void e83_link_service(void);

/* Espera um byte ate timeout ciclos do TB. */
bool e83_link_rx_wait(const struct e83_byte_link *l, uint8_t *b, uint64_t timeout);
/* Descarta a entrada ate haver 50 ms de silencio (no maximo 1 s) e responde 'F': o resto de um quadro recusado nao
 * pode ser lido como comando. */
void e83_link_reject(const struct e83_byte_link *l);

#ifdef __cplusplus
}
#endif
