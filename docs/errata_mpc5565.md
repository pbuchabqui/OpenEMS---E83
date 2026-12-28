# Erratas do MPC5565 no projeto E83

Status: cruzamento feito em 2026-12-22 lendo o código; nada foi testado em chip.

Fonte: [MPC5565ACE, máscara REVA, 30/04/2013](https://www.nxp.com/docs/en/errata/MPC5565ACE.pdf), 68 itens. Os textos abaixo são resumos próprios: antes de escrever um driver, ler o item original. A máscara do chip da E83 ainda não foi lida.

## 1. Primeira gravação e bancada (9)

Valem antes ou no dia em que a placa chegar.

| Errata | Assunto | O que fazer |
|---|---|---|
| e622 | identificação do chip | `SIU_MIDR` esperado: PARTNUM `0x5565`, MASKNUM `0x10` (`mpc5565/sysinfo.c` já lê). Outro valor: refazer esta página |
| e2279 | BAM por CAN | manter o RXD da eSCI A em nível alto (resistor de pull-up externo) durante o boot serial por CAN |
| e224 | BAM, código VLE | o bit mais alto do campo de tamanho escolhe VLE ou BookE: conferir qual o nosso binário usa |
| e1722 | BAM, fim da SRAM | a carga não pode passar do fim da SRAM menos 16 bytes |
| e1528 | energização | saídas podem ser puxadas para nível alto enquanto a alimentação sobe: conferir na placa que bicos e bobinas não acionam |
| e3377 | pinos Nexus | podem sair com valor qualquer antes do primeiro clock: não ligar direto a terra ou alimentação |
| e1969 | RSTOUT | fica solto durante o reset de energização: conferir o resistor na placa |
| e488 | RSTCFG/PLLCFG | conferir os níveis desses pinos na partida |
| e507 | ganho do oscilador | pode exigir resistor em série no cristal: hardware original da GM, só observar o cristal |

## 2. Tratadas no código (9)

| Errata | Assunto | Como |
|---|---|---|
| e1111 | FMPLL, flag de perda de travamento | `mpc5565/clock.c` limpa o flag depois de travar |
| e2181 | FMPLL, pré-divisor | `mpc5565/clock.h` usa sempre PREDIV = 0 |
| e605 | Flash abaixo de 25 MHz | `mpc5565/flash_nvm.c` recusa gravar ou apagar sem o PLL travado |
| e2075 | Flash, blocos de 128 KB | a NVM usa dois blocos de 64 KB (`mpc5565/nvm_layout.h`) |
| e1538 | SRAM de 80 KB | linker e ECC cobrem os 80 KB (`mpc5565/boot_defs.h`) |
| e2424 | FlexCAN, troca de clock | `openems_port/can_e83.cpp` troca com o módulo parado |
| e1964 | FlexCAN C | o driver só aceita A e B, em tempo de compilação |
| e1741 | eQADC, canal de calibração de 25% | `openems_port/adc_e83.cpp` amostra com 64 ciclos |
| e652 | eQADC, canal de 50% | o driver calibra só com 25% e 75% |

## 3. Periférico em uso, condição não ocorre (21)

| Errata | Assunto | Por quê |
|---|---|---|
| e1232 | reset externo durante troca de PLL | só acima de 112 MHz; o projeto usa 80 MHz. **Volta a valer se o clock subir** |
| e6531 | pinos PLLCFG/RSTCFG como GPIO | o firmware não configura esses pinos |
| e2083 | registrador de endereço de erro da Flash | o firmware não o lê |
| e3407 | FlexCAN, resposta remota | nenhum buffer configurado para resposta remota |
| e1557 | FlexCAN, início de quadro adiantado | só com oscilador da rede fora da tolerância |
| e2685 | FlexCAN, modo desligado | só corrige o texto do manual |
| e1794 | FlexCAN, máscaras individuais | recurso presente nesta máscara |
| e352 | FlexCAN, fila de recepção | recurso presente nesta máscara |
| e1654 | FlexCAN, sem auto-recepção | recurso presente nesta máscara |
| e1895 | FlexCAN, avisos de erro | recurso presente nesta máscara |
| e1013 | eSCI, LIN | o modo LIN não é ligado (`mpc5565/uart.c`) |
| e1381 | eSCI, LIN | idem |
| e1221 | eSCI, LIN | idem |
| e1017 | eSCI, LIN | idem |
| e2190 | eSCI, LIN | idem |
| e1614 | eSCI, LIN | idem |
| e644 | eTPU, dentes faltantes (antiga 2477) | a imagem foi compilada sem o contorno `ERRATA_2477`, que o cabeçalho da NXP manda ligar em MPC5500. Pelo texto da errata, a 60-2 não reúne as condições (uma única escrita não nula por volta): inferência, não testada. Na bancada, conferir que o ângulo avança uma volta de contagens por volta |
| e112 | eTPU, defasagem TCR1/TCR2 | até 2 ciclos do sistema, irrelevante aqui |
| e1728 | eTPU, exportação de ângulo (STAC) | STAC desligado (`etpu/e83/etpu_init.c`) |
| e1834 | eMIOS, modo OPWMC | o único canal usado está em modo contador |
| e1769 | eMIOS, escrita no registrador B | o código não escreve nesse registrador |

## 4. Requisitos para o que ainda não existe (11)

A E83 ainda não tem driver de DSPI nem eDMA, e a cache fica desligada.

| Errata | Assunto | Requisito |
|---|---|---|
| e1773 | eQADC, AN12 a AN15 | fundo de escala depende de VDDEH9 igual a VDDA: conferir na placa. O `adc_e83.cpp` recusa esses canais em compilação |
| e575 | DSPI, PCS contínuo | não mudar os atributos de transferência entre quadros, fora o que a errata permite |
| e1103 | DSPI, PCS contínuo com SCK contínuo | escrever o último quadro antes de o anterior terminar |
| e1147 | DSPI, modo DSI com MTO | evitar CPHA = 0 |
| e1082 | DSPI, formato modificado com CPHA = 1 | tempo após o SCK maior que meio período |
| e621 | DSPI D, PCS3 e PCS4 | pinos lentos |
| e1154 | DSPI B, alimentação | pinos em VDDEH10 no encapsulamento grande |
| e1136 | eDMA, controle de banda | não contar com ele quando origem e destino têm o mesmo tamanho |
| e1031 | cache, invalidação | interrupção aborta a operação mesmo mascarada no núcleo: subir a prioridade do INTC e conferir o aborto (nota em `mpc5565/intc.h`) |
| e860 | cache, modo de acesso por via | ligar o bit WAM ao escrever o L1CSR0 |
| e3421 | cache, vias desabilitadas | forçar uma falta para esvaziar o buffer de linha |

## 5. Sem efeito neste projeto (18)

| Errata | Assunto | Por quê |
|---|---|---|
| e1531 | barramento externo | não usado |
| e1756 | barramento externo | não usado |
| e1708 | barramento externo | não usado |
| e1151 | barramento externo | não usado |
| e1844 | barramento externo | não usado |
| e1779 | barramento de calibração | não usado |
| e6726 | Nexus | só ferramenta de depuração |
| e1957 | Nexus | idem |
| e2096 | Nexus | idem |
| e2103 | Nexus | idem |
| e1618 | Nexus | idem |
| e2044 | nome do núcleo | informativa |
| e1748 | identificação JTAG | informativa |
| e1729 | entradas da MMU | informativa |
| e779 | instruções SPE novas | informativa |
| e1581 | VLE | informativa |
| e1881 | PCS da DSPI D em pinos do eMIOS | função opcional |
| e375 | eSCI A nos pinos da CAN A | função opcional |

## Cuidado na primeira gravação

Ao sair do reset o clock do sistema é 1,5 vez o cristal (RM, capítulo do BAM). Com cristal de até 16 MHz isso fica abaixo dos 25 MHz da e605: um carregador que rode via BAM tem de subir o PLL antes de apagar ou gravar a Flash.

## Workarounds de software (indice)

Arquivo central: [`firmware/mpc5565/errata_workarounds.h`](../firmware/mpc5565/errata_workarounds.h).

| Errata | Onde |
|--------|------|
| e605 | `errata_workarounds.h` (static assert), `flash_nvm.c`, `bam_flasher.c` |
| e2181 | `clock.h` (`E83_PLL_PREDIV=0`), assert em `errata_workarounds.h` |
| e1111 | `clock.c` (limpa LOLF apos LOCK) |
| e1538 | `crt0.S` / `boot_defs.h` (ECC 80 KB) |
| e1722 | `tools/bam_load.py` (teto SRAM-16) |
| e224 | `tools/bam_load.py` (LENGTH VLE=0) |
| e2279 | `tools/bam_load.py` (aviso), pull-up de hardware |
| e2075 | NVM em L4/L5 64 KB |
| e2424 / e1964 | `can_e83.cpp` |
| e1741 / e652 | `adc_e83.cpp` |
| e644 | roda 60-2; validar na bancada (ver `etpu_e83_cfg.h`) |
| e1528 | procedimento de bancada (cargas desconectadas) |

Incluir `errata_workarounds.h` em mains de bancada/flasher/leitor para herdar os static asserts.
