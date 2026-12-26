/* Estagio 1 do bootloader de 2 estagios (boot_proto.h, boot_entry.h). NAO executado em chip.
 *
 * Fluxo: e83_boot_window() espera E83_BOOT_WINDOW_MS por um byte 'W' (boot_proto.h); sem ele, retorna false e
 * quem chamou (bootloader_main.c, a escrever) pula direto para o estagio 2 sem tocar em CAN nem em Flash.
 * Com 'W', e83_boot_update_loop() processa S/P/E (mesmo protocolo e mesmo motor do bam_flasher.c, so que
 * recebendo os bytes por boot_can_stream.h em vez da eSCI) ate receber 'J', quando retorna - quem chamou entao
 * chama e83_boot_jump_to_app(), que nao retorna. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Espera window_ms por 'W'; dá kick no watchdog enquanto espera. true: 'W' recebido (entrar em modo
 * atualizacao); false: tempo esgotado sem nada (ou so lixo, ignorado) - pular para o estagio 2. */
bool e83_boot_window(uint32_t window_ms);

/* Loop de comando (S/P/E/J) ate 'J'. So retorna depois de responder 'K' ao 'J'. */
void e83_boot_update_loop(void);

/* Le o ponteiro em E83_STAGE2_ENTRY_PTR_ADDR e salta para la, com a marca de boot_entry.h armada. Nao retorna. */
void e83_boot_jump_to_app(void) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif
