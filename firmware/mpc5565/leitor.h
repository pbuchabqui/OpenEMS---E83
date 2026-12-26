/* Imagem de LEITURA da Flash (backup), carregada na SRAM pelo BAM (tools/bam_load.py). NAO executada em chip.
 * Le a Flash interna (2 MB) e o shadow block e manda os bytes ao PC (tools/le_flash.py). Nenhum codigo que grave ou
 * apague e linkado aqui: o check.sh confere pelos simbolos.
 *
 * Protocolo, igual na eSCI A (115200) e no CAN A (500 kbit/s, IDs do boot_proto.h, quadros de ate 8 B). Inteiros em
 * little-endian; crc = crc32 do zlib. So fala quando perguntada, e responde por onde o comando chegou:
 *   'S'                       -> 'K'
 *   'I'                       -> 'K' midr[4] rsr[4] ccr[4] estado[4] crc[4]          crc de midr..estado
 *   'R' addr[4] len[4] crc[4] -> 'K' addr[4] len[4] dado[len] mapa crc[4] | 'F'      crc de addr..mapa
 * len: multiplo de 8, ate 1024. mapa: 1 bit por doubleword (bit 0 do byte 0 = a primeira), 1 = erro de ECC nao
 * corrigivel; o dado dela vem em 0xFF e nao vale. Tamanho do mapa: (len / 8 + 7) / 8 bytes.
 * 'F' = quadro invalido, faixa recusada ou Flash desabilitada pela censura (estado).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define E83_LEITOR_BLOCK 1024u

/* Acesso a Flash (RM Tabela 13-16), por SIU_RSR[BOOTCFG] e SIU_CCR[DISNEX]. */
enum {
    E83_LEITOR_FLASH_OK = 0,
    E83_LEITOR_FLASH_DISABLED = 1,   /* boot serial com senha publica: todo acesso da erro de barramento */
    E83_LEITOR_FLASH_UNKNOWN = 2,    /* BOOTCFG de boot externo, que nao devia chegar aqui */
};
uint32_t e83_leitor_flash_state(uint32_t rsr, uint32_t ccr);

struct e83_leitor_link {
    bool (*rx)(uint8_t *b);   /* false: nada recebido */
    bool (*tx)(uint8_t b);    /* espera limitada; false: ninguem do outro lado, desiste da resposta */
    void (*flush)(void);
};

/* Atende um comando, se houver um pendente nesse link. Chamar em laco, com MSR[EE] = 1 (leitura protegida). */
void e83_leitor_poll(const struct e83_leitor_link *l);

/* Quem linka fornece: kick no watchdog do nucleo e no externo. Chamada em toda espera. */
void e83_leitor_service(void);

/* leitor_can.c */
extern const struct e83_leitor_link e83_leitor_can;

#ifdef E83_HOST_TEST
uint32_t e83_test_reg(uint32_t addr);
#endif

#ifdef __cplusplus
}
#endif
