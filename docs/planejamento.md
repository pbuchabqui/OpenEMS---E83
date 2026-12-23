# Planejamento técnico (v2)

O plano completo, auditado contra os manuais da NXP, é a única fonte das decisões:

**[`public/assets/aistudio/planejamento_baremetal_mpc5565_e83_v2_8ca42f3e.md`](../public/assets/aistudio/planejamento_baremetal_mpc5565_e83_v2_8ca42f3e.md)**

Este arquivo só aponta para ele e lista o estado. Não copie decisões para cá: um resumo à parte fica desatualizado.

## Feito (verificação estática; nada executado no chip)

- `crt0.S` + linker script (Book E, `RCHW = 0x005A`), `firmware/mpc5565/`.
- Headers eTPU1 da AN4907 em `firmware/etpu1/`; biblioteca em `firmware/etpu/lib/`.
- `etpu_init.c` reescrito a partir do `etpu_gct.c` da AN4908, em `firmware/etpu/e83/`.
- HAL do FMPLL (80 MHz) e do `FLASH_BIUCR` (escrita a partir da SRAM).
- INTC (tabela de ISRs na SRAM, registro em tempo de execução) e base de tempo (tick pelo decrementer, `millis()`/`micros()` pelo TB).
- `firmware/mpc5565/check.sh` cobre tudo isso.
- Teste de link do OpenEMS (commit fixo): `firmware/openems_link/link_openems.sh`, com `OPENEMS_DIR`. Flash 208 KB, RAM 47 KB; nunca rodou no chip.
- Adaptador eTPU do agendador/CKP do OpenEMS: `firmware/openems_port/` (compilado e linkado; camada pura com teste de host; nunca rodou).
- Driver do CAN (`firmware/openems_port/can_e83.cpp`, FlexCAN A, 500 kbps), com teste de host; pads desligados até a bancada.
- `main` do OpenEMS portado: `firmware/openems_main/main_e83.cpp` (linkado; nunca rodou).
- HAL inerte do que não tem driver (`firmware/openems_port/hal_inert_e83.cpp`: ETB, wastegate, GPIO e PWM auxiliares, flex fuel, A/C, SD, cache): nenhum substituto reinicia mais o chip, e o link falha se alguma função passar a chamar `e83_trap`. ETB: `init` falso (sem autocalibração); chave sempre ligada (com a retenção do relé habilitada, o desligamento não é visto); posição da wastegate 0 é lida como válida; o OpenEMS pode mostrar bomba ou ventoinha ligada sem nada acionado.

## Pendente (depende da bancada)

- Matriz de continuidade: CKP → eTPUA[0], KNOCK em eTPUA[26..31], pads de FUEL/SPARK.
- Frequência do cristal (`E83_XTAL_HZ`) e grade de velocidade do chip.
- Teste de censura/JTAG antes de qualquer gravação; backup completo, com o *shadow block*.
- **Na primeira energização, borboleta, bomba de combustível e relés desconectados:** a HAL inerte não aciona pino nenhum, inclusive nas rotinas de estado seguro, e os pinos ficam como saem do reset.
- Antes da primeira gravação, ler a seção 1 de [errata_mpc5565.md](errata_mpc5565.md) (BAM, energização, clock mínimo da Flash).

## Próximo no firmware

- UART (eSCI A) em `firmware/mpc5565/uart.{c,h}` e `firmware/openems_port/uart_e83.cpp`: por interrupção, sempre no link e inerte com `E83_UART_PADS_VERIFIED=0`; TXDA/RXDA em PCR89/90 é suposição a confirmar na bancada. Teste de host contra um modelo do eSCI; não rodou no chip; errata conferida em [errata_mpc5565.md](errata_mpc5565.md).
- ADC (eQADC) em `firmware/openems_port/adc_e83.{cpp,h}`: sem eDMA, uma varredura por tick com dente novo (ou a cada 10 ms parado), calibrado no boot; inerte com `E83_ADC_PINS_VERIFIED=0`. Na bancada: mapa AN dos sensores (os números atuais são provisórios), referência VRH e divisores (o OpenEMS converte MAP e VBATT supondo a placa dele, com 0 a 3,3 V), e conferir o instante da amostra.
- MAP e TPS: o `sensors_on_tooth` do OpenEMS é chamado pelo tick de 1 ms, uma vez por dente novo (`e83_sensor_teeth_tick` em `firmware/openems_port/etpu_port.cpp`), porque o CRANK deste eTPU não interrompe por dente. Limites: o valor usado é o da varredura anterior, com idade de cerca de um dente em rotação baixa (5 ms a 200 rpm) e de cerca de 1 ms acima de ~1000 rpm (18° a 3000 rpm), contra meio dente no STM32: não serve para uso com ângulo exato; acima de umas 5000 rpm alguns valores se repetem; a **janela angular do MAP** (`map_window`, desligada por padrão) não é atendida: não ligar na E83.
- **Falha de ignição:** o critério do OpenEMS (período contra o previsto para o dente seguinte) nunca disparava (99 casos simulados, zero eventos). O patch `0009` troca o critério: janelas de 10 dentes que **terminam** no PMS; a perda de velocidade no curso do cilindro, `D(k) = W(k+1) − W(k)`, é comparada com a do curso 360° antes (mesmos dentes), e só vale o cilindro com o maior valor entre os dois vizinhos de cada lado. Comparar com o cilindro vizinho (proposta anterior) culparia o cilindro errado. Na E83 os dentes vêm do registro de períodos por dente do CRANK, lido no tick de 1 ms.
  - **Simulação** (torque e inércia por ângulo, roda 60-2 com erro de dente, host): detecta os quatro cilindros, sem culpar outro, em 700–900 rpm de 15 a 150 Nm indicados, 1200 rpm de 40 Nm para cima, 2000 rpm de 80 Nm para cima e 3000 rpm só a 150 Nm; **a partir de 4000 rpm não detecta**. Sem falha: 1008 rodadas, cerca de 5% com algum evento isolado (combustão irregular), nenhuma com DTC. Ferramenta: `firmware/openems_link/sim_misfire/run.sh [limiar em por mil]` (depois do `link_openems.sh`; cerca de 4 min). Com 10 por mil, no modelo, a detecção chega a 4000 rpm (150 Nm) e a 1200 rpm em 15 Nm, ainda sem DTC falso, mas os eventos isolados sem falha passam de 53 para 117; o limiar segue em 20 até haver motor. A ferramenta compara limiares no modelo; ainda não lê registro gravado de motor. O modelo usa só a inércia do motor (0,2 kg·m²); com o veículo engatado a faixa deve ser outra.
  - **Limites:** dois cilindros falhando juntos (opostos ou os quatro não são vistos); precisa de 2 ciclos seguidos depois de cada interrupção, e um injetor cortado sozinho suspende a detecção dos outros. O limiar de 2% é **provisório**: falta motor para calibrar. O DTC só registra (WARNING).
- SIU, PWM e ETB apos a matriz de pinos.

## Dá para fazer sem a placa (levantamento de 2026-12-23)

Em ordem. Tudo com teste de host; nada disso prova o comportamento no chip.

1. ~~Stubs que reiniciavam o chip~~. **Feito** (HAL inerte, acima).
2. ~~Suíte do OpenEMS em PowerPC big-endian~~. **Feito:** o `link_openems.sh` roda a suíte com os patches no `qemu-ppc` e exige a mesma contagem do x86 (3598 PASS, 0 FAIL), e repete os testes de host do port (`test_be_e83.sh`). Nenhum erro de ordem de bytes apareceu. É PowerPC genérico em modo usuário: não prova o e200z6, os registradores reais, a memória compartilhada com o eTPU nem a temporização.
3. **Detonação sem entrada:** quem abre a janela (`knock_window_open`) é o agendador do STM32, fora do link. A proteção está inativa (sem diagnóstico falso). A janela pelo eTPU KNOCK e a amostragem dá para escrever; sensor e pino dependem da placa, limiar do motor.
4. **Lacunas da comparação com a MS42 no motor** (M4 a M10, ver [comparacao_openems_ms42.md](comparacao_openems_ms42.md)): escrever e testar dá; calibrar exige motor. **M8 feita em parte** (patch `0010`): o corte termina antes quando a rotação cai depressa; desligada por padrão (page0[450], ×10 ms), sem valor calibrado; falta a função de interceptação. **Benefício ainda não demonstrado:** os testes provam quando o corte termina, não que a rotação mínima melhora (ver a simulação abaixo). A medida chega com cerca de uma volta ou mais de atraso (50 ms por volta a 1200 rpm); a antecedência precisa cobrir isso e o tempo até a primeira combustão.

   **Simulação da embreagem acionada durante o corte** (`firmware/openems_link/sim_corte/run.sh`; parâmetros inventados, sem dado de motor; controle de lenta e borboleta reais não simulados; 1080 casos). No modelo, **o corte atual mata o motor em 25 casos** (nenhum sem corte; 16 deles com o combustível voltando a queimar 720° depois).

   | Opção | Mortes | Pior mínima (rpm) | Corte perdido, queda lenta / frenagem |
   |---|---|---|---|
   | Corte atual | 25 | morre | — |
   | Saída por queda, 100 ms | 10 | morre | 0 / 0,05 s |
   | Saída por queda, 500 ms | 2 | morre | 0,53 / 0,53 s |
   | Entrada e saída +100 rpm | 11 | morre | 0,54 / 0,05 s |
   | Entrada e saída +200 rpm | 0 | 428 | 1,06 / 0,20 s |
   | Entrada e saída +300 rpm | 0 | 560 | 1,60 / 0,32 s |

   **Conclusão no modelo:** a função `0010` reduz as mortes, mas não as zera com 100 a 500 ms; elevar entrada e saída do corte em 200 rpm zera, sem código (já é calibrável). Preferir isso e deixar a `0010` desligada. **Defeito da `0010`:** com oscilação de ±20 a ±50 rpm na transmissão e rotação perto da saída, ela liga e desliga o corte várias vezes por segundo, porque a trava solta quando a queda medida chega a zero; corrigir antes de qualquer uso. Uma primeira versão deste simulador (commit `ad3c045`) tinha um erro que fazia o motor queimar durante o corte em metade dos casos, e a conclusão dela não vale.

5. ~~M20~~ **feita** (patch `0011`): a M1 não depende mais dela, mas continua desligada (faltam pads dos injetores confirmados, nível do came e calibração em motor). Restam M11 e M19, menores.

**Só com a placa ou o carro:** mapa de pinos, cristal, A2, A3, A6, M12, acionamento real de ETB, PWM e GPIO, limiar da falha de ignição.

---

Ver também: [STRUCTURE.md](STRUCTURE.md) · [README principal](../README.md)
