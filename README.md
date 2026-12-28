# OpenEMS — E83

Firmware bare-metal e camada de baixo nível para transformar a central **GM ACDelco E83** (NXP **MPC5565**) em uma ECU open-source de alta performance.

> **Status:** trabalho em andamento (fase de boot + eTPU1).  
> **Hardware alvo:** GM ACDelco E83 · MPC5565 (e200z6 + eTPU1) · 2 MB Flash + 80 KB SRAM.

## Objetivo

Reaproveitar o hardware da E83 (drivers inteligentes, condicionadores de sinal, alimentação, etc.) e rodar um Engine Management System open-source em cima dele, migrando a lógica de controle de motor (originalmente desenvolvida em STM32) para uma camada HAL/BSP bare-metal no silício NXP.

O projeto usa **Book E** (não VLE) com GCC mainline, a mesma toolchain do porting GPEC2A (MPC5674F), onde o custo do soft-float foi medido (zero).

## Arquitetura do silício (resumo)

| Recurso              | Valor / Observação                          |
|----------------------|---------------------------------------------|
| Núcleo               | e200z6 (Book E)                             |
| Flash                | 2 MB + Shadow Block (ECC)                   |
| SRAM                 | 80 KB (errata e1538)                        |
| eTPU                 | eTPU1 (não eTPU2!)                          |
| eTPU Code RAM (SCM)  | 12 KB                                       |
| Imagem eTPU usada    | AN4907 Engine Control Set (9172 B)          |
| Canais críticos      | CRANK → eTPUA[0] · KNOCK → eTPUA[26..31]    |

## Estrutura do repositório

```
docs/                 → documentação (planejamento, estrutura alvo)
firmware/
  etpu1/              → headers gerados + imagem eTPU1 da AN4907 (DO NOT EDIT)
  etpu/lib/           → API C da biblioteca eTPU da AN4907 (NXP) + knock_filter.c
  etpu/e83/           → etpu_init.c da placa E83
  mpc5565/            → crt0.S, linker, clock, flash_biu, intc, timebase, check.sh
  openems_link/       → teste de link do OpenEMS (commit fixo + patches/) com stubs; precisa de OPENEMS_DIR
  openems_port/       → adaptador eTPU do agendador/CKP do OpenEMS (não executado)
  openems_main/       → main do OpenEMS portado para a E83 (linkado; não executável)
public/assets/aistudio/  → plano completo e PDF de análise (export AI Studio)
src/                  → scaffold React (AI Studio) — não usado pelo firmware
```

Detalhes da migração e layout alvo: **[docs/STRUCTURE.md](docs/STRUCTURE.md)**.

## Toolchain

- `powerpc-linux-gnu-gcc-13` (ou superior) com `-mcpu=8548 -msoft-float`
- Book E clássico (`RCHW = 0x005A`)
- Verificação estática: `firmware/mpc5565/check.sh`

```bash
cd firmware/mpc5565
./check.sh          # monta, linka, audita mnemônicos e SPRs contra o e200z6
```

Imagens de gravar (app e bootloader), com o cristal medido: `firmware/build_e83.sh`; ver [bancada](docs/bancada.md), 2.5.

O `check.sh` **não executa no chip** — apenas valida estaticamente que o binário é legal para o núcleo.

## eTPU1 (Engine Control Set — AN4907)

Números de função conforme `firmware/etpu1/etpu_set.h`:

| Função      | Número | Uso principal                                        |
|-------------|--------|------------------------------------------------------|
| CAM         | 0      | Posição do comando                                   |
| CRANK       | 1      | Posição do virabrequim (base angular)                |
| CRANK_EMUL  | 2      | Emulação de virabrequim (não usada pelo `etpu_init.c`) |
| FUEL        | 3      | Injeção                                              |
| INJ         | 4      | Injeção multipulso por bancos (não usada pelo `etpu_init.c`) |
| KNOCK       | 5      | Janela de detonação                                  |
| SPARK       | 6      | Ignição                                              |
| TG          | 7      | *Tooth Generator*: gera padrões de CRANK/CAM para bancada (não usada pelo `etpu_init.c`) |

**Aviso crítico:** nunca use a configuração eTPU2 (pasta “ETPU2 configuration” da AN4907SW). Os opcodes travam o eTPU do MPC5565.

## Documentação técnica

| Documento | Conteúdo |
|-----------|----------|
| [docs/planejamento.md](docs/planejamento.md) | Link para o plano completo + estado e pendências |
| [docs/STRUCTURE.md](docs/STRUCTURE.md) | Layout alvo e estado da reorganização |
| [docs/bancada.md](docs/bancada.md) | Roteiro de bancada: ordem, portões e o que falta no código |
| [docs/comparacao_openems_ms42.md](docs/comparacao_openems_ms42.md) | OpenEMS × MS42 (Funktionsrahmen): lacunas priorizadas para a E83 |
| Plano completo (~60 KB) | `public/assets/aistudio/planejamento_baremetal_mpc5565_e83_v2_*.md` |

O plano cobre: backup / censura / JTAG, mapeamento de pinos, startup (RCHW, TLB, ECC, INTC), TCR1/TCR2 no eTPU1, e inicialização a partir da AN4908.

## Licenciamento

- Código próprio: a definir (provavelmente Apache-2.0 ou GPL, a confirmar).
- Arquivos `etpu_*_auto.h`, `etpu_set.h` e fontes da biblioteca eTPU:  
  **Copyright Freescale/NXP — All Rights Reserved — DO NOT EDIT**.  
  São distribuídos apenas como referência necessária para o build.

## Roadmap (resumo)

1. [x] crt0 + linker + verificação estática
2. [x] Imagem eTPU1 da AN4907 integrada
3. [x] Documentação inicial (`README`, `docs/`)
4. [x] Reescrita de `etpu_init.c` a partir do `etpu_gct.c` da AN4908 (canais CAM/FUEL/SPARK provisórios até o item 6)
5. [x] HAL do FMPLL (80 MHz) e do `FLASH_BIUCR`, com a escrita rodando da SRAM
6. [ ] Mapeamento completo de pinos da placa E83
7. [ ] Medição do cristal (`E83_XTAL_HZ`, obrigatório no build) e da grade de velocidade do chip
8. [ ] Confirmação de censura / backup via BAM (bancada) ou pela OBD (carregador de fábrica GMLAN + leitor na RAM). Ferramentas do PC e simuladores prontos em `firmware/mpc5565/tools/` (ver [docs/STRUCTURE.md](docs/STRUCTURE.md) e [bancada](docs/bancada.md) 2.3); nada rodado em ECU real
9. [x] INTC (handlers registrados em tempo de execução) e base de tempo (tick pelo decrementer, `millis()`/`micros()`)
10. [ ] SIU e eQADC (depois da matriz de pinos)
11. [x] Teste de link da lógica de motor do OpenEMS na E83 (`firmware/openems_link/`, stubs no lugar da HAL; não executável)
12. [x] Adaptador eTPU do agendador/CKP (contrato de 69 símbolos), `firmware/openems_port/`: compilado, linkado e com teste de host da parte pura; não executado
13. [x] Porte do `main` (inicialização e laço do `main_stm32.cpp`), `firmware/openems_main/`: compilado e linkado; não executável até os drivers
14. [ ] Drivers da E83 para ADC, CAN, PWM e GPIO (43 funções de HAL em stub) e watchdog do SBC externo. Já feitos, não executados no chip: watchdog do núcleo e200z6 e `chip_idcode` (`firmware/mpc5565/watchdog.*`, `sysinfo.*`) e a NVM (log de registros em L4/L5: `firmware/openems_port/nvm_e83.cpp`, `nvm_log.*`, `firmware/mpc5565/flash_nvm.*`) e o CAN (FlexCAN A a 500 kbps: `firmware/openems_port/can_e83.*`, com os pads atrás de `E83_CAN_PADS_VERIFIED`, desligado) e a UART (eSCI A por interrupção: `firmware/mpc5565/uart.*`, `firmware/openems_port/uart_e83.cpp`, pads atrás de `E83_UART_PADS_VERIFIED`, desligado)

## Avisos

- Este firmware **ainda não foi executado em hardware real**.
- Qualquer gravação na Flash da E83 deve ser precedida de backup completo (incluindo Shadow Block).
- A palavra de censura em `0x00FF_FDE0/FDE2` pode impedir o uso de JTAG/Nexus.

## Contribuindo

Abra issues ou PRs. Preferência por mudanças pequenas e bem documentadas, especialmente em tudo que toca boot, eTPU ou pinagem.

---

*Planejamento técnico auditado em 2026-12-20 · docs reorganizados em 2026-12-21.*
