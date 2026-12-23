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
- Teste de link do OpenEMS (commit fixo, stubs no lugar da HAL): `firmware/openems_link/link_openems.sh`, com `OPENEMS_DIR`. Flash 186 KB, RAM 42,5 KB; não executável.
- Adaptador eTPU do agendador/CKP do OpenEMS: `firmware/openems_port/` (compilado e linkado; camada pura com teste de host; nunca rodou).
- Driver do CAN (`firmware/openems_port/can_e83.cpp`, FlexCAN A, 500 kbps), com teste de host; pads desligados até a bancada.
- `main` do OpenEMS portado: `firmware/openems_main/main_e83.cpp` (linkado; não executável até os drivers de HAL).

## Pendente (depende da bancada)

- Matriz de continuidade: CKP → eTPUA[0], KNOCK em eTPUA[26..31], pads de FUEL/SPARK.
- Frequência do cristal (`E83_XTAL_HZ`) e grade de velocidade do chip.
- Teste de censura/JTAG antes de qualquer gravação; backup completo, com o *shadow block*.
- Antes da primeira gravação, ler a seção 1 de [errata_mpc5565.md](errata_mpc5565.md) (BAM, energização, clock mínimo da Flash).

## Próximo no firmware

- UART (eSCI A) em `firmware/mpc5565/uart.{c,h}` e `firmware/openems_port/uart_e83.cpp`: por interrupção, sempre no link e inerte com `E83_UART_PADS_VERIFIED=0`; TXDA/RXDA em PCR89/90 é suposição a confirmar na bancada. Teste de host contra um modelo do eSCI; não rodou no chip, errata não conferida.
- ADC (eQADC) em `firmware/openems_port/adc_e83.{cpp,h}`: sem eDMA, uma varredura por tick com dente novo (ou a cada 10 ms parado), calibrado no boot; inerte com `E83_ADC_PINS_VERIFIED=0`. Na bancada: mapa AN dos sensores (os números atuais são provisórios), referência VRH e divisores (o OpenEMS converte MAP e VBATT supondo a placa dele, com 0 a 3,3 V), e conferir o instante da amostra.
- MAP e TPS: o `sensors_on_tooth` do OpenEMS é chamado pelo tick de 1 ms, uma vez por dente novo (`e83_sensor_teeth_tick` em `firmware/openems_port/etpu_port.cpp`), porque o CRANK deste eTPU não interrompe por dente. Limites: o valor usado é o da varredura anterior, com idade de cerca de um dente em rotação baixa (5 ms a 200 rpm) e de cerca de 1 ms acima de ~1000 rpm (18° a 3000 rpm), contra meio dente no STM32: não serve para uso com ângulo exato; acima de umas 5000 rpm alguns valores se repetem; a **janela angular do MAP** (`map_window`, desligada por padrão) não é atendida: não ligar na E83.
- **Falha de ignição não funciona (defeito do OpenEMS, também no original):** o `misfire_detect` soma o período de 10 dentes e compara com a soma do `predicted_tooth_period_ns`, que o `ckp.cpp` calcula como a previsão do dente **seguinte** (período atual mais a tendência, limitada a 1/8). As diferenças se cancelam na soma, e o limiar de 1,12 não é alcançado. Simulação no host com o módulo real e cópia do preditor: 99 casos (800, 2000 e 5000 rpm; perda de rotação de 5% a 70% em cada cilindro), **zero eventos**; com o previsto fixo (como nos testes do OpenEMS), 60 casos detectam, no cilindro certo. Por isso o `misfire_on_tooth` segue sem chamador na E83: ligar a entrada daria uma função que nunca dispara. Falta decidir o critério novo (ex.: tempo do segmento de cada cilindro contra os vizinhos na ordem de ignição, descontada a aceleração); o limiar precisará de dados de motor. A entrada da E83 pode vir do registro de períodos por dente do CRANK, que está ligado.
- SIU, PWM e ETB apos a matriz de pinos.

---

Ver também: [STRUCTURE.md](STRUCTURE.md) · [README principal](../README.md)
