# Planejamento Técnico (v2): Migração Bare-Metal STM32 para NXP MPC5565 (GM ACDelco E83)

Este documento consolida o planejamento técnico revisado e auditado contra a documentação oficial da NXP (*MPC5565 Data Sheet Rev. 3*, *MPC5565 Reference Manual Rev. 1.1*, *Errata MPC5565ACE*, *EB659*, *AN2831*, *AN2865*, *AN3968*, *AN4209*, *AN4907* e *AN5200*) para reaproveitar o hardware da central **GM ACDelco E83** (microcontrolador **NXP MPC5565**, núcleo Power Architecture `e200z6` com VLE) como ECU standalone de alta performance, migrando a lógica de controle de motor já desenvolvida em STM32 para uma camada HAL/BSP bare-metal.

> **Nota de auditoria (verificação ponta a ponta):** todos os documentos citados acima foram obtidos diretamente do site da NXP e lidos por extração de texto real (não por resumo de modelo). `MPC5565RM.pdf` (Rev. 1.0), `MPC5565ACE.pdf` (Rev. 30/04/2013), `MPC5565.pdf` (Data Sheet, Rev. 3, 05/2012), `EB659.pdf` (Rev. 1, 11/2006) e `AN2831.pdf` (Rev. 0) confirmaram, com texto literal, todos os números deste plano que dependiam deles — RCHW, SRAM, eTPU_A, DSPI, errata `e652`, grades de velocidade. `AN2865.pdf` (4,6 MB) não pôde ser lido por completo por limitação de extração, mas sua seção B.3 confirma o padrão oficial de limpeza de SRAM por ECC via `stmw` cobrindo **todos os 32 GPRs** (`r0`–`r31`), não um subconjunto — vale conferir o `crt0.s` real contra esse padrão quando ele for escrito. `AN4209.pdf` foi lido por completo e revelou um problema real: ver correção na Fase 4.3.

---

## Fase 1: Engenharia Reversa, Backup, Alimentação e Acesso JTAG (Bancada)

O primeiro passo é estabelecer comunicação segura com o silício **MPC5565 (encapsulamento PBGA 324 pinos)** e extrair o backup original antes de qualquer gravação.

### 1.1 Backup Completo (Full Dump)
* Antes de apagar qualquer bloco da Flash interna (**2 MB com ECC** + *Shadow Block*), realize a leitura completa via modo **BAM (Boot Assist Module)** ou **JTAG**.
* O *Shadow Block* contém as palavras de configuração de censura/segurança e calibração de fábrica; apagá-lo incorretamente pode bloquear o chip permanentemente.

### 1.2 Conexão JTAG / OnCE (14 Pinos)
Localize os pads de depuração na PCB da E83 seguindo o padrão automotivo NXP de 14 pinos (*NXP AN3968* / padrão Lauterbach MPC5xxx):

| Pino | Sinal | Pino | Sinal |
| :--- | :--- | :--- | :--- |
| **1** | `TDI` | **2** | `GND` |
| **3** | `TDO` | **4** | `GND` |
| **5** | `TCK` | **6** | `GND` |
| **7** | `EVTI` | **8** | `N/C` (ou `nPORESET` conforme adaptador) |
| **9** | `RESET` | **10** | `TMS` |
| **11** | `VREF` (3,3 V I/O da placa) | **12** | `GND` |
| **13** | `RDY` (ou `N/C`) | **14** | `JCOMP` |

* **Confirmado** pin a pin contra a Tabela 2 ("Recommended JTAG connector pinout") da `AN3968.pdf` (Rev. 0, 08/2011) — os 14 pinos batem exatamente, inclusive `VREF` no pino 11 e `GND` no pino 12. O título do documento é "Nexus Interface Connector for the MPC567xF and MPC5676R Families", mas o próprio texto esclarece que esse conector de 14 pinos é o **padrão genérico "JTAG-only"** recomendado para toda a família MPC5600/Power Architecture automotiva (nota do documento: *"similar to the Freescale MCORE and DSP JTAG/OnCE connector definitions"*) — não é específico do MPC5674F, então a citação vale para o MPC5565 também.
* **Atenção elétrica:** Garanta resistores de *pull-up/pull-down* adequados (4,7 kΩ) em `JCOMP`, `TDI`, `TCK`, `TMS` e `RESET` caso a interface JTAG utilizada não os possua internamente.

### 1.3 Reguladores de Tensão (VRC) e Watchdog Externo (SBC)
* **Reguladores Internos (`VRC33` / Core 1,5 V):** O MPC5565 controla transistores passivos externos para gerar a alimentação do núcleo (`VDD` 1,5 V) e I/O (`VDD33` 3,3 V). Verifique a estabilização dos limiares reais da Data Sheet (`VPOR15` para o POR de 1,5 V e `VVRC33REG` ≥ 3,0 V para o VRC) — o termo "LVI" não é usado pela NXP para este chip; ver correção com citação exata na Fase 2.4.
* **Watchdog Externo / System Basis Chip (SBC):** Centrais GM/Delco integram um CI regulador/supervisor de alimentação que exige um pulso periódico (*watchdog toggle* via GPIO ou frame SPI) logo nos primeiros milissegundos após o boot. Identifique esse pino/canal na matriz de continuidade para evitar que o SBC resete o MPC5565 ciclicamente (~50–200 ms).

### 1.4 Mapeamento de Continuidade (Matriz de Pinos)
Documente em uma planilha:
`Pino do Conector Externo E83` <-> `CI Intermediário (Smart Driver / Condicionador)` <-> `Ball/Pino do MPC5565` (consultando a pinagem *324 PBGA* no *MPC5565 Data Sheet Rev. 3*).

* Identifique os *Chip Selects* (`PCS0..PCS5`) dos barramentos **DSPI_B**, **DSPI_C** e **DSPI_D** (o MPC5565 **não possui `DSPI_A`**).
* Identifique os *part numbers* dos CIs drivers inteligentes (famílias Bosch, ST, Infineon ou NXP) para mapear seus frames de comando e diagnóstico SPI.

---

## Fase 2: Toolchain, Startup, MMU, SIU e Linker Script

O núcleo **`e200z6`** do MPC5565 opera com o conjunto de instruções **VLE (Variable Length Encoding)** e exige configuração explícita de boot, proteção ECC da SRAM e multiplexação de pinos.

### 2.1 Compilador e Flags
* **Toolchain:** `powerpc-eabivle-gcc`
* **Flags recomendadas:** `-mcpu=e200z6 -mvle -meabi -msdata=none -msoft-float` (ou `-mfloat-gprs=single` caso utilize instruções SPE de ponto flutuante simples).

### 2.2 RCHW (Reset Configuration Halfword)
* No endereço base da Flash (`0x0000_0000`), grave a assinatura de boot válido com o bit **VLE = 1** ativo (**`0x015A_0000`**, conforme *NXP AN2831* / *AN2865*), seguida pelo ponteiro de entrada `_start` (`0x0000_0004`).
* **Confirmado** contra a Figura 2 da `AN2831` (lida por completo): o RCHW tem exatamente os campos `WTE` (bit 5), `PS0` (bit 6), `VLE` (bit 7) e `BOOTID` (bits 8-15 = `0b01011010` = `0x5A`), idêntico ao que consta na Figura 4-3 da *Reference Manual*. Com `WTE=0, PS0=0, VLE=1`: halfword = `0x015A`. Os exemplos oficiais da própria `AN2831` (Tabelas 4 e 5) usam `0x045A_XXXX` (watchdog ligado, VLE=0) e `0x025A` (16 bits, VLE=0) como ilustração — nenhum mostra o caso VLE=1 explicitamente, mas confirmam a fórmula de bits usada para chegar em `0x015A_0000`.
* *Nota:* O valor `0x005A_0000` mantém `VLE = 0` (modo Book E clássico de 32 bits) e causará exceção de instrução ilegal (*Program Interrupt*) se o código for compilado com `-mvle`.

### 2.3 Inicialização da MMU (TLB) e SRAM ECC (80 KB)
* **Boot via Flash/BAM vs. Boot via JTAG/RAM:** Quando o boot ocorre pela Flash interna via BAM, o próprio BAM pré-configura entradas padrão da MMU. Ao carregar código direto na SRAM via JTAG/debugger (ou ao reconfigurar atributos de cache), configure explicitamente as entradas da `TLB1` em `crt0.s`:
  1. **TLB Entry 1 — SRAM interna (`0x4000_0000`, 80 KB):** Mapear com atributo **Cache Inhibited (`I = 1`)** para garantir coerência total de memória com o **eDMA** (`eQADC` e `DSPI`).
  2. **TLB Entry 2 — Peripheral Bridge B (`0xFFF0_0000`, 1 MB):** Mapear com **Guarded + Cache Inhibited (`I = 1, G = 1`)** (cobre `eQADC`, `DSPI`, `FlexCAN`, `INTC`).
  3. **TLB Entry 3 — Peripheral Bridge A (`0xC3F0_0000`, 1 MB):** Mapear com **Guarded + Cache Inhibited (`I = 1, G = 1`)** (cobre `SIU` (`0xC3F9_0000`), `FMPLL`, `eMIOS`, `eTPU_A`).
  * **Correção (auditoria contra o *MPC5565 Reference Manual Rev. 1.0*, Tabela 1-3):** o `SIU` fica em `0xC3F9_0000`–`0xC3F9_3FFF`, dentro da **Peripheral Bridge A**, não da Bridge B — a versão anterior deste plano o colocava erroneamente na Bridge B, por contaminação com o mapa de memória do MPC5674F (porting GPEC2A). O MPC5565 também **não tem módulo `PIT`** (não consta na lista de módulos do capítulo 1.4 do manual); esse módulo existe no MPC5674F, não neste chip — ver correção na Fase 4.2 abaixo.
  4. **TLB Entry 0 — Flash interna (`0x0000_0000`, 2 MB):** Mapear com **`VLE = 1`** por último, garantindo que a execução em curso na Flash não seja interrompida.
* **Limpeza de SRAM para ECC (80 KB completos):** O MPC5565 possui **80 KB de SRAM interna** (`0x4000_0000` a `0x4001_3FFF`) protegida por **ECC**. Antes de acessar qualquer variável em C ou inicializar o *Stack Pointer* (`r1`), preencha todos os **80 KB** (`0x14000` bytes) com zeros usando `e_stmw` em loop (`2560` iterações de 32 bytes) para inicializar os bits de paridade ECC e evitar exceções de *Machine Check* (*NXP AN5200*).
* **Confirmado e refinado** por leitura integral da `AN5200.pdf` (Rev. 1, 12/2015, "Error Correcting Codes Implemented on MPC55xx and MPC56xx Devices"): a Tabela 2 confirma que a SRAM interna do MPC5565 usa Hamming/Hsiao Code na configuração **(64+8)** — granularidade de ECC de 64 bits (8 bytes), então um `e_stmw` de 32 bytes por iteração cobre 4 palavras de ECC por vez sem problema de alinhamento. Só uma observação de projeto: os dois exemplos de código oficiais da própria NXP para essa limpeza — o do `AN2865` (MPC5553/5554, 64 KB) e o do próprio `AN5200` (MPC5674F, 256 KB de L2SRAM) — usam `stmw r0, 0(r11)` escrevendo **todos os 32 GPRs** por iteração (128 bytes/iteração), não um subconjunto de 8 registradores como o cálculo de `2560` iterações × 32 bytes aqui sugere (que corresponderia a só 8 GPRs por `e_stmw`). Nenhum dos dois é "errado" — ECC a 64 bits aceita qualquer múltiplo de 8 bytes —, mas ao escrever o `crt0.s` de verdade, seguir o padrão oficial de 32 GPRs (`640` iterações de 128 bytes para os 80 KB do MPC5565) é mais eficiente e evita o tipo de erro já visto em outro projeto deste mesmo usuário (`gpec2a_re`), onde uma rotina equivalente começando em `r7` em vez de `r0` deixou registradores sem inicializar e sobrepôs memória.

### 2.4 Clock (FMPLL) e Grade de Velocidade do Silício
* O MPC5565 é fabricado em três *speed grades*: **80 MHz** (`MPC5565xxx80`), **112 MHz** (`MPC5565xxx112`) e **132 MHz** (`MPC5565xxx132`).
* Confira a marcação física impressa no encapsulamento do MPC5565 da sua placa E83 e meça a frequência do cristal externo antes de programar `FMPLL_SYNCR` (`0xC3F8_0000`). Comece com **80 MHz** (seguro para qualquer grade) antes de escalar para 112/132 MHz.
* **Confirmado** pela Data Sheet real (`MPC5565.pdf`, Document Number MPC5565, **Rev. 3, maio de 2012** — a mesma revisão citada no cabeçalho deste plano). A Tabela 1 ("Orderable Part Numbers") lista os part numbers exatos: `MPC5565MVZ80/112/132` (encapsulamento 324 PBGA *lead-free*) e `MPC5565MZQ80/112/132` (324 PBGA SnPb), com frequência máxima (`fMAX`) de 82/114/135 MHz respectivamente — as três grades de velocidade do plano batem. A mesma Data Sheet confirma o encapsulamento **324 PBGA** (Fase 1) e as tensões `VDD` (núcleo, 1,5 V) e `VRC33`/`VDDSYN`/`VDD33` (3,3 V) citadas na Fase 1.3 — mas **não usa o termo "LVI" (Low Voltage Interrupt)** em nenhum lugar; o nome oficial NXP para o limiar de tensão do núcleo é `VPOR15` (*Power-On Reset*, 1,5 V) e a tensão de regulação do VRC (`VVRC33REG`, mínimo 3,0 V). Ajustar a terminologia da Fase 1.3 para esses nomes reais, em vez de "LVI".

### 2.5 Configuração de Pads (SIU — System Integration Unit)
* Após o reset, os pinos do MPC5565 iniciam em alta impedância ou GPIO. Antes de ativar qualquer periférico, configure os registradores **`SIU_PCR[n]`** (função primária/alternativa `PA`, direção `OBE`/`IBE`, *slew rate* e *pull-up/down*) para os pinos de `eTPU_A`, `eMIOS`, `DSPI` e `FlexCAN`.
* **Correção:** a versão anterior deste plano citava também o registrador `SIU_ISEL` para seleção de entrada. Esse registrador **não existe no MPC5565** (zero ocorrências no *Reference Manual Rev. 1.0*; é um recurso de chips MPC56xx mais novos, como o MPC5674F do porting GPEC2A). No MPC5565, a seleção de função de cada pino é feita só pelo campo `PA` do próprio `SIU_PCR[n]`.
* **Teste "Hello World":** Suba o **FlexCAN_A** (ou C) transmitindo um frame CAN periódico a 500 kbps para validar clock, MMU, SIU e transceptor CAN antes de acionar saídas de potência.

---

## Fase 3: Configuração do Coprocessador eTPU_A (Conjunto Enxuto)

Conforme o *Engineering Bulletin NXP EB659*, o MPC5565 integra **um módulo `eTPU_A` (1ª geração)** com **32 canais**, **12 KB de Code Memory (SCM)** (`0xC3FD_0000–0xC3FD_2FFF`) e **2,5 KB de Parameter RAM (SDM)**.

* **Confirmado** por leitura integral da `EB659.pdf` (Rev. 1, 11/2006, "MPC5500 Family Overview"): a Tabela 1 (comparação de família) mostra, na coluna MPC5565, `eTPU = 32 channel`, `eTPU_A = Yes`, `eTPU_B = No`, `Code Memory = 12 Kbyte`, `Parameter RAM = 2.5 Kbyte`, `Nexus = Class 3` — número por número idêntico ao citado aqui. O histórico de revisão do próprio documento (Apêndice A.5) registra explicitamente: *"Corrected MPC5565 and MPC5567 block diagrams - only 1 eTPU each"*, reforçando que o MPC5565 tem mesmo só o `eTPU_A`. A mesma tabela confirma `DSPI_A = No`, `DSPI_B/C/D = Yes` (Fase 1.4) e `eQADC = 40 channel`.

### 3.1 Geração do Microcódigo (AN4907)
* Utilize a biblioteca oficial **NXP AN4907** (*Engine Control eTPU Library*).
* Selecione **estritamente o alvo `eTPU` (1ª geração)** ao gerar/baixar o `etpu_set.h`. Nunca utilize imagens binárias compiladas para `eTPU2` (como de ports MPC5674F), pois opcodes exclusivos do `eTPU2` travam o núcleo do MPC5565.
* **Separação de arquivos na árvore de build:** No `powerpc-eabivle-gcc`, compile **apenas** os arquivos de host (`etpu_util.c` e as APIs `etpu_<func>.c`) junto com o header `etpu_set.h`. Não inclua os arquivos de microcódigo (`etpuc_*.c`), que são exclusivos do compilador ETEC/CodeWarrior.
* **Confirmado ao vivo**, usando a ferramenta oficial da NXP (`eTPU Function Selector`, `https://www.nxp.com/webapp/etpu/`, acessada em dezembro/2026): o `MPC5565` está disponível como alvo (`-Select device-` → `MPC5565`) e a própria página informa **12288 Bytes** de memória de código disponível — bate com a `EB659` e o Reference Manual. Essa é a mesma ferramenta citada no catálogo de documentação do usuário para o `AN4687`; existe também uma variante `CodeWarrior eTPU Function Selector` (`/webapp/etpu_cw/`).

### 3.2 Conjunto Enxuto Definido (~9,0 a 9,5 KB de SCM — cabe nos 12 KB)
1. **`CRANK` (1 canal):** Roda fônica **60-2**, gerando o relógio angular `TCR2` com interpolação em hardware via **EAC (`TRR`)**.
2. **`CAM` (1 canal):** Sensor de fase para sincronismo completo de 720° via *hardware link* do `CRANK`.
3. **`FUEL` (4 canais):** Injeção sequencial PFI baseada em ângulo (`TCR2`) e tempo (`TCR1`), com compensação de *dead time* e pulso adicional de aceleração rápida.
4. **`SPARK` (4 canais):** Controle de *dwell* (tempo) e avanço de ignição (ângulo `TCR2`) com reavaliação dente-a-dente.
5. **`KNOCK` (1 canal interno/virtual):** Gera a janela angular de detonação (`10°` a `60° DPMS`) por cilindro e dispara gatilhos periódicos a **50 kHz** (`20 µs`) para o `eQADC`.
6. **`PWM` (2 a 4 canais):** Atuadores auxiliares rápidos (solenoide de boost EBC, VVT, etc.).

* **Medição real (atualiza a estimativa):** marcando no `eTPU Function Selector` da NXP, com alvo `MPC5565`, as funções `ENGINE_POSITION_CRANK` (2184 B) + `ENGINE_POSITION_CAM` (372 B) + `FUEL` (996 B) + `SPARK` (824 B) + `KNOCK_WINDOW` (308 B), a ferramenta mostrou **7100 Bytes restantes** dos 12288 — ou seja, **~5,07 KB usados**, não os "~9,0 a 9,5 KB" estimados aqui (a diferença de 504 B sobre a soma simples das 5 funções é *overhead* fixo que a própria ferramenta adiciona, provavelmente código comum da biblioteca). Somando o `PWM` (392 B, categoria *General Timing*), o total fica em torno de **~5,5 KB** — a folga real dentro dos 12 KB de SCM é bem maior do que o plano original presumia.

### 3.3 Parâmetros Base para Roda 60-2 (`etpu_crank_config_t`)

```c
#include "etpu_crank.h"

struct crank_instance_t crank_inst = {
    .chan_num             = 0,        /* Ajustar conforme pinout E83 */
    .priority             = FS_ETPU_PRIORITY_HIGH,
    .polarity             = FS_ETPU_CRANK_FM0_USE_TRANS_RISING,
    .teeth_till_gap       = 58,       /* 60 - 2 = 58 dentes fisicos antes da falha */
    .teeth_in_gap         = 2,        /* 2 dentes faltantes na falha */
    .teeth_per_cycle      = 120,      /* 60 dentes/volta * 2 voltas (720 graus) */
    .tcr2_ticks_per_tooth = 100,      /* 100 ticks/dente -> 0.06 graus de resolucao */
    .log_tooth_period     = 1,        /* Log do periodo dente-a-dente */
};

struct crank_config_t crank_cfg = {
    .blank_time              = 50,       /* 50 us @ TCR1 = 1 MHz */
    .blank_teeth             = 2,        /* Ignora os 2 primeiros dentes na partida */
    .gap_ratio               = 0x018000, /* ~1.5x periodo minimo para detectar falha */
    .win_ratio_normal        = 0x008000, /* +/- 50% em regime normal */
    .win_ratio_across_gap    = 0x00C000, /* +/- 75% na passagem pela falha (cranking) */
    .win_ratio_after_gap     = 0x00A000, /* +/- 62.5% apos a falha */
    .win_ratio_after_timeout = 0x00C000,
    .first_tooth_timeout     = 500000,   /* 500 ms @ 1 MHz (~120 RPM minimo) */
};
```

---

## Fase 4: Aquisição Analógica (eQADC) e Detonação (Cilindro 86 mm)

O MPC5565 possui um bloco **eQADC duplo de 12 bits (40 canais)** com conversão de até **1,25 µs**, **6 filas (`CFIFO0..5`)** e suporte nativo a **eDMA**.

### 4.1 Errata Oficial de Silício (`MPC5565ACE`)
* **Errata `e652`:** O canal interno de calibração de 50% (Canal 42) retorna aproximadamente **20 mV abaixo** do valor real.
* **Ação obrigatória:** Utilize os canais de calibração de **25% e 75%** com *Long Sample Time* (`LST = 0b10` ou `0b11`, 64 ou 128 ciclos) para calcular o ganho e o *offset* do ADC.
* **Verificado:** conferido ponto a ponto contra o documento oficial `MPC5565ACE.pdf` (Mask Set Errata for Mask REVA, Rev. 30 APR 2013, NXP). Texto oficial do `e652`: "The 50% reference point will actually return approximately 20mV (after calibration) lower than the expected 50% of difference between VRH and VRL. Workaround: Do not use the 50% point to calibrate the ADC. Only use the 25% and 75% points for calibration." O `e651` vizinho confirma a exigência de `LST` de 64/128 ciclos para o canal de 25% (canal 44). A mesma errata confirma de forma independente a SRAM de **80 KB** (`e4026`: "SRAM size is now 80 Kbytes instead of 64K") e não lista nenhum erratum sobre `PIT` ou `SIU_ISEL`, reforçando que esses dois módulos não existem no MPC5565.

### 4.2 Fila 1 — Sensores Gerais (MAP 3/4 bar, TPS1/2, APP1/2, ECT, IAT, Bateria)
* Configure a `CFIFO1` disparada periodicamente a cada **1 ms**, com o **eDMA** transferindo os resultados da `RFIFO1` direto para um vetor na SRAM (na seção `.dma_buffers` não cacheada).
* **Correção:** a versão anterior citava um módulo `PIT` (*Periodic Interrupt Timer*) como fonte do disparo periódico. O MPC5565 **não tem módulo PIT** — ele não consta na lista de módulos do capítulo 1.4 do *Reference Manual Rev. 1.0* (existe no MPC5674F, usado no porting GPEC2A, não aqui). No MPC5565, gere o disparo periódico por um canal do **eMIOS** em modo contador/*Modulus Counter* (ou por um canal eTPU dedicado), não por um PIT inexistente.

### 4.3 Fila 0 (Alta Prioridade) — Detonação para Cilindro de 86 mm
* **Frequência Central ($f_0$):** Para cilindro de **86 mm**, o 2º modo harmônico de ressonância acústica fica em **$f_0 = 6.662\ \text{Hz}$** (evitando ruídos mecânicos de baixa frequência de válvulas/tuchos).
* **Amostragem ($F_s$):** O canal `KNOCK` do eTPU abre a janela angular (`10°` a `60° DPMS`) e dispara a `CFIFO0` a **$F_s = 50\ \text{kHz}$** ($T_s = 20\ \mu\text{s}$), transferindo as amostras via **eDMA** para a SRAM.
* **Correção sobre a citação da `AN4209`:** lida por completo, a `AN4209` ("Knock Filter", Rev. 1, 09/2011) é escrita **especificamente para o MPC5674F** e descreve o filtro de detonação usando os **8 blocos de Decimation Filter em hardware** (`DECFILT_A`–`H`) ligados ao `EQADC_A`/`EQADC_B` desse chip — um recurso que **não existe no MPC5565** (zero ocorrências de "decimation" no *Reference Manual Rev. 1.0* do MPC5565; o eQADC de 1ª geração deste chip não tem filtro de decimação embutido). Isso não invalida a abordagem deste plano — o filtro biquad IIR em software (`knock_process_window`, Q15) é justamente o caminho certo **porque** o MPC5565 não tem a alternativa em hardware da `AN4209` — mas a citação da `AN4209` deve ser lida como inspiração de projeto (técnica de filtro de detonação), não como referência de registrador/implementação válida para este chip.
* **Remoção Dinâmica de Offset DC e Filtro Passa-Banda IIR Biquad (Q15, $f_0 = 6.662\ \text{Hz}$, $Q = 3,5$):**
  * Em vez de subtrair uma constante fixa (`2048`) que sofre deriva térmica nos resistores de bias da E83 e gera transiente inicial (*ringing*) no filtro IIR, calcule a **média DC instantânea da própria janela** antes de filtrar:

```c
#include <stdint.h>

/* Coeficientes Q15 para f0 = 6662 Hz @ Fs = 50 kHz (Q = 3.5) */
#define KNOCK_B0   3515
#define KNOCK_B2  -3515
#define KNOCK_A1  -39173
#define KNOCK_A2   25737

typedef struct {
    int32_t x1;
    int32_t x2;
    int32_t y1;
    int32_t y2;
} knock_biquad_t;

uint32_t knock_process_window(const uint16_t *adc_buf, uint16_t len) {
    if (len == 0) return 0;

    /* 1. Calcula o offset DC medio da propria janela para eliminar ringing inicial */
    uint32_t dc_sum = 0;
    for (uint16_t i = 0; i < len; i++) {
        dc_sum += adc_buf[i];
    }
    int32_t dc_offset = (int32_t)(dc_sum / len);

    knock_biquad_t st = {0, 0, 0, 0};
    uint64_t energy_sum = 0;

    for (uint16_t i = 0; i < len; i++) {
        int32_t x0 = (int32_t)adc_buf[i] - dc_offset;

        /* 2. Equacao IIR Biquad Q15 com saturacao de seguranca */
        int64_t acc = (int64_t)KNOCK_B0 * x0
                    + (int64_t)KNOCK_B2 * st.x2
                    - (int64_t)KNOCK_A1 * st.y1
                    - (int64_t)KNOCK_A2 * st.y2;

        int32_t y0 = (int32_t)(acc >> 15);
        if (y0 > 32767)  y0 = 32767;
        if (y0 < -32768) y0 = -32768;

        st.x2 = st.x1;
        st.x1 = x0;
        st.y2 = st.y1;
        st.y1 = y0;

        uint32_t abs_y = (y0 < 0) ? (uint32_t)(-y0) : (uint32_t)y0;
        energy_sum += abs_y;
    }

    return (uint32_t)(energy_sum / len);
}
```

---

## Fase 5: Periféricos de Potência, DBW e Comunicação (HAL)

Nesta etapa, a lógica de controle do seu projeto STM32 é conectada aos periféricos físicos do MPC5565:

| Subsistema | Periférico MPC5565 | Estratégia de Implementação |
| :--- | :--- | :--- |
| **Watchdog Externo / SBC** | **SIU GPIO / DSPI** | Pulso periódico (*toggle* ou comando SPI) executado em tarefa de tempo real (< 20 ms) para impedir reset cíclico do regulador da E83. |
| **Relés, Bomba, Ventoinha, Boost** | **DSPI_B / C / D** | Tarefa periódica de **5 ms** enviando frames SPI de 16 bits aos *Smart Drivers* da E83 e lendo registradores de diagnóstico de curto/circuito aberto. |
| **Corpo de Borboleta (DBW)** | **eMIOS** (24 canais) | PWM complementar/direção ligado à ponte-H da placa, com leitura redundante de `TPS1/2` e `APP1/2` via eQADC e checagem de plausibilidade. |
| **Telemetria, Dash & Wideband** | **FlexCAN_A / B / C** | Uso dos *Message Buffers* (64 MBs por controlador) para protocolo de acerto em tempo real (TunerStudio/XCP), painel digital e recepção de sonda Wideband via CAN. |

---

## Fase 6: Validação Gradual (Bancada -> Motor)

1. **Validação de Boot, Watchdog e CAN (Bancada):** Gravar `linker.ld` + `crt0.s` + rotina mínima de serviço do watchdog do SBC + envio de frame CAN periódico; confirmar ausência de resets cíclicos no osciloscópio.
2. **Simulação de Roda Fônica (Bancada):** Injetar sinal **60-2 + Fase** via gerador de sinais (ex.: Ardu-Stim) e validar no osciloscópio a estabilidade do avanço de ignição (`SPARK`), tempo de injeção (`FUEL`) e janela `KNOCK` de 600 a 8.000 RPM.
3. **Teste de Carga de Atuadores:** Validar resposta da ponte-H do TBI eletrônico ao pedal, acionamento das cargas via DSPI e temperatura dos estágios de potência.
4. **Primeira Partida e Acerto Base:** Iniciar com modo semi-sequencial ou sequencial validado, sonda wideband via CAN e mapa conservador de ponto para levantar a tabela de *Noise Floor* (`RPM x MAP`) antes de aplicar pressão de turbo.

---

## Artefatos Base Gerados na Pasta de Trabalho
* `linker.ld`: Mapa de memória oficial (2 MB Flash + **80 KB SRAM** + RCHW + `.dma_buffers`).
* `crt0.s`: Startup VLE (`RCHW = 0x015A0000`), configuração de TLBs (`Cache Inhibited` na SRAM), limpeza ECC dos **80 KB** e init do FMPLL.
* `etpu_init.c`: Inicialização completa do `eTPU_A` (1ª geração, limite **12 KB SCM**) com `CRANK`, `CAM`, `FUEL`, `SPARK` e `KNOCK` @ 50 kHz.
