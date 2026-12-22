# Planejamento Técnico (v2): Migração Bare-Metal STM32 para NXP MPC5565 (GM ACDelco E83)

Este documento consolida o planejamento técnico revisado e auditado contra a documentação oficial da NXP (*MPC5565 Data Sheet Rev. 3*, *MPC5565 Reference Manual Rev. 1.1*, *Errata MPC5565ACE*, *EB659*, *AN2831*, *AN2865*, *AN3968*, *AN4209*, *AN4907* e *AN5200*) para reaproveitar o hardware da central **GM ACDelco E83** (microcontrolador **NXP MPC5565**, núcleo Power Architecture `e200z6`, usado em Book E clássico; o VLE que o núcleo também aceita não é usado, ver Fase 2.1) como ECU standalone de alta performance, migrando a lógica de controle de motor já desenvolvida em STM32 para uma camada HAL/BSP bare-metal.

> **Nota de auditoria (verificação ponta a ponta):** todos os documentos citados acima foram obtidos diretamente do site da NXP e lidos por extração de texto real (não por resumo de modelo). `MPC5565RM.pdf` (Rev. 1.0), `MPC5565ACE.pdf` (Rev. 30/04/2013), `MPC5565.pdf` (Data Sheet, Rev. 3, 05/2012), `EB659.pdf` (Rev. 1, 11/2006) e `AN2831.pdf` (Rev. 0) confirmaram, com texto literal, todos os números deste plano que dependiam deles — RCHW, SRAM, eTPU_A, DSPI, errata `e652`, grades de velocidade. `AN2865.pdf` (4,6 MB) não pôde ser lido por completo por limitação de extração, mas sua seção B.3 confirma o padrão oficial de limpeza de SRAM por ECC via `stmw` cobrindo **todos os 32 GPRs** (`r0`–`r31`), não um subconjunto — vale conferir o `crt0.s` real contra esse padrão quando ele for escrito. `AN4209.pdf` foi lido por completo e revelou um problema real: ver correção na Fase 4.3.

> **Revisão técnica (2026-12-20).** A auditoria acima conferiu números contra os documentos. Esta revisão conferiu se o plano **funciona**: registradores, unidades, ordem de inicialização e os fontes reais da AN4907 (eTPU1) e da AN4908 (demo oficial). Fontes: *MPC5565RM* Rev. 1.0 (extração de texto) e `AN4907SW/.../EngineControlSet/ETPU configuration` (imagem eTPU1 pré-compilada, com `etpu_report.html` e `*_auto.h`). Itens que bloqueiam, em ordem de gravidade:
>
> 1. **A ordem de TLB da Fase 2.3 derrubaria o boot.** O BAM já deixa a Flash na entrada 1 e a SRAM na 3 (RM, tabela do BAM). Reescrever a entrada 1 como SRAM troca a página de onde o código está executando. Além disso, 80 KB não é um `TSIZE` válido. Corrigido na Fase 2.3.
> 2. **O `etpu_set.h` tem de vir da AN4907SW, não do eTPU Function Selector.** O Selector entrega as funções do *Set 2* (AN3768: `ENGINE_POSITION_CRANK`...), cuja API não é a das structs `crank_instance_t`/`crank_config_t` usadas aqui. A medição de "~5,07 KB" (revisão anterior) era desse *Set 2* e foi removida. A imagem AN4907 eTPU1 real ocupa **9172 B** dos 12288. Corrigido na Fase 3.1/3.2.
> 3. **No eTPU1, `TCR1` = `f_sys`/2/prescaler.** `TCR1CS_DIV1` só existe no eTPU2. Mesmo com o prescaler 80 no lugar certo (`TBCR`), TCR1 seria 500 kHz, não "1 tick = 1 µs", e os tempos sairiam com erro de 2×. Como está escrito, é pior: `FS_ETPU_TCR1_PRESCALER(80)` foi posto no `ECR`, então o `TCR1P` do `TBCR` fica 0 e TCR1 = 40 MHz. Com isso, todos os tempos do `etpu_init.c` ficam **~40× curtos**. E os bits baixos do `ECR` são o `ETB` (base da tabela de entrada): o valor 79 moveria a tabela para fora da SCM. Corrigido na Fase 3.3.
> 4. **O `KNOCK` não pode ficar num canal qualquer.** Só `eTPUA[26..31]` chegam ao eQADC (RM Tabela 6-132, `SIU_ETISR`). O `CRANK` com *angle mode* tem de estar no canal 0, o único com a lógica de ângulo no eTPU1. Os dois são **portões de hardware** da matriz de continuidade (Fase 1.4). Corrigido nas Fases 3.2 e 4.3.
> 5. **Censura da Flash pode impedir o backup por JTAG.** Se a palavra em `0x00FF_FDE0` ≠ `0x55AA` com boot interno, o Nexus fica desligado (RM Tabela 13-16). Um módulo de série provavelmente está censurado. Corrigido na Fase 1.1.
> 6. **`FLASH_BIUCR` não pode ser escrito executando da Flash** (RM 13.3.2.8), e o *reset* deixa o pior caso de *wait states*. Esse passo falta. Ver Fase 2.4.
> 7. **O bloco de `CRANK` da Fase 3.3 estava errado em quase todos os campos:** razões fracionárias 100× menores que as da NXP, campo inexistente (`log_tooth_period`), *links* como máscara de bits em vez de números de canal empacotados, e *timeout* com unidade errada. Reescrito a partir do demo AN4908.
>
> **Itens que esta revisão confirmou como corretos:** o biquad de detonação da Fase 4.3. A medição numérica dos coeficientes Q15 dá pico em 6662 Hz, ganho 1,000 e Q de −3 dB = 3,50, exatamente o especificado. A ordem de bytes já está resolvida no OpenEMS: `src/engine/byte_order.h` e `make host-test-be` (qemu-ppc big-endian) vieram do porting GPEC2A e valem igual aqui.
>
> **O `etpu_init.c` deste repositório herda os erros 2, 3, 4 e 7 e tem outros.** Macros que não existem nos `*_auto.h` eTPU1 (`FS_ETPU_KNOCK_FM1_TRIGGER_MODE` → `..._FM1_MODE_TRIGGER`; `FS_ETPU_CAM_FM0_USE_TRANS_RISING`, `FS_ETPU_CAM_SYNC_CRANK`, `FS_ETPU_FUEL_STOP_ANGLE`, `FS_ETPU_TCR2_FILTER_BYPASS`, `FS_ETPU_TCR2_MODE_GATED_DIV8`). Campos que não existem: `stac_a/b` → `stacr_a/b`; `cam_config_t.angle_window_*`; `fuel_config_t.mode/minimum_*`; `spark_config_t.dwell_time/end_angle/...`; `knock_window_config_t.start_angle` → `angle_start`. Ângulos fora do ciclo: 120 dentes × 100 = **12000 ticks/720°**, e o arquivo usa 36000, 50000 e 72000. Ele não compila, e corrigir só os nomes não resolveria as unidades nem os canais: precisa ser reescrito a partir de `etpu_gct.c` da AN4908, não remendado.

---

## Fase 1: Engenharia Reversa, Backup, Alimentação e Acesso JTAG (Bancada)

O primeiro passo é estabelecer comunicação segura com o silício **MPC5565 (encapsulamento PBGA 324 pinos)** e extrair o backup original antes de qualquer gravação.

### 1.1 Backup Completo (Full Dump)
* Antes de apagar qualquer bloco da Flash interna (**2 MB com ECC** + *Shadow Block*), realize a leitura completa via modo **BAM (Boot Assist Module)** ou **JTAG**.
* O *Shadow Block* contém a **palavra de controle de censura** (base do *shadow row* + `0x1E0` = `0x00FF_FDE0`/`0x00FF_FDE2`) e a **senha do boot serial** (RM 13.4.2.6). Não há "calibração de fábrica" documentada nele; a calibração do motor da GM fica na Flash principal. **Nunca apague o *shadow row* sem regravar as duas metades da palavra de censura como `0x55AA_55AA`** (`0x00FF_FDE0` e `0x00FF_FDE2`). Apagado (`0xFFFF`) equivale a "censurado" no boot interno e a "Flash desabilitada" no boot serial.
* **Portão antes do backup (censura):** pela Tabela 13-16 do RM, com `BOOTCFG = 00` (boot interno) e `0x00FF_FDE0` ≠ `0x55AA`, o chip sobe *Internal–Censored*: Flash habilitada para o núcleo, **Nexus desabilitado**. Um módulo de série tende a estar assim, e então a leitura por JTAG/Nexus da Fase 1.2 falha. Teste primeiro se o depurador consegue ler a Flash. Se não conseguir, o boot serial do BAM (`BOOTCFG = 01`) **também pode não servir**. Com a metade baixa (`0x00FF_FDE2`) = `0x55AA`, ele entra em *Serial–Flash password*: Flash habilitada, mas exige a senha de 64 bits gravada no *shadow row*. Com ≠ `0x55AA`, entra em *Serial–Public password*: **Flash desabilitada**, sem leitura nenhuma. Nesse caso resta ler pelo próprio software da GM (ferramenta de diagnóstico ou *bootloader* de reprogramação via CAN) ou ler a Flash a partir de uma rotina que já rode dentro do chip. Não planeje a Fase 1 inteira presumindo JTAG aberto.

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
* **Regulador Interno (`VRC33` → Core 1,5 V):** O controle de regulador do MPC5565 gera **só o 1,5 V do núcleo** (`VDD`): o pino `VRCCTL` comanda um transistor externo, alimentado por `VRC33`, que é *"the 3.3 V supply input pin for the on-chip 1.5 V regulator control circuit"* (RM 2.3.14). Os 3,3 V (`VRC33`, `VDD33`, `VDDSYN`) e os 5 V de I/O e do ADC vêm do regulador/SBC externo da placa. Por isso o SBC é o primeiro CI a mapear. Verifique a estabilização dos limiares reais da Data Sheet (`VPOR15` para o POR de 1,5 V e `VVRC33REG` ≥ 3,0 V para o VRC) — o termo "LVI" não é usado pela NXP para este chip; ver correção com citação exata na Fase 2.4.
* **Watchdog Externo / System Basis Chip (SBC):** Centrais GM/Delco integram um CI regulador/supervisor de alimentação que exige um pulso periódico (*watchdog toggle* via GPIO ou frame SPI) logo nos primeiros milissegundos após o boot. Identifique esse pino/canal na matriz de continuidade para evitar que o SBC resete o MPC5565 ciclicamente (~50–200 ms).

### 1.4 Mapeamento de Continuidade (Matriz de Pinos)
Documente em uma planilha:
`Pino do Conector Externo E83` <-> `CI Intermediário (Smart Driver / Condicionador)` <-> `Ball/Pino do MPC5565` (consultando a pinagem *324 PBGA* no *MPC5565 Data Sheet Rev. 3*).

* Identifique os *Chip Selects* (`PCS0..PCS5`) dos barramentos **DSPI_B**, **DSPI_C** e **DSPI_D** (o MPC5565 **não possui `DSPI_A`**).
* Identifique os *part numbers* dos CIs drivers inteligentes (famílias Bosch, ST, Infineon ou NXP) para mapear seus frames de comando e diagnóstico SPI.
* **Portões de canal do eTPU (decidem se o conjunto da Fase 3 roda sem retrabalho na placa):**
  1. O sinal de **CKP condicionado tem de chegar ao `eTPUA[0]`**. Só o canal 0 tem a lógica de ângulo (EAC) no eTPU1: *"Channel 0 ... can also work with special angle counter logic"* (RM 17.1). Os modos `ANGLE_MODE_ENABLE_CH1/CH2` do demo AN4908 são do eTPU2. Se a E83 ligar o CKP a outro canal, não há *angle mode* em hardware.
  2. O canal do `KNOCK` em modo gatilho tem de ser um de **`eTPUA[26..31]`**, os únicos roteáveis ao eQADC pelo `SIU_ETISR` (TSEL0 = eTPUA[30], TSEL1 = [31], TSEL2 = [29], TSEL3 = [28], TSEL4 = [27], TSEL5 = [26]; RM Tabela 6-132). Esse canal **tem pino físico**. Confira o que esse *pad* aciona na E83 antes de pôr um PWM de 50 % nele.
  3. Os 4 canais de `FUEL` e os 4 de `SPARK` têm de bater com os *pads* que já acionam os drivers de injetor e bobina.

---

## Fase 2: Toolchain, Startup, MMU, SIU e Linker Script

O núcleo **`e200z6`** do MPC5565 executa Book E clássico ou **VLE (Variable Length Encoding)**, conforme o `RCHW[VLE]`. Este plano usa **Book E** (decisão na 2.1). O núcleo exige configuração explícita de boot, proteção ECC da SRAM e multiplexação de pinos.

### 2.1 Compilador e Flags
* **Toolchain (texto original, opção VLE, superada pela decisão abaixo):** `powerpc-eabivle-gcc`
* **Flags (original, VLE):** `-mcpu=e200z6 -mvle -meabi -msdata=none -msoft-float` (ou `-mfloat-gprs=single` caso utilize instruções SPE de ponto flutuante simples).
* **Revisão — VLE é opcional, e a escolha muda o compilador.** O e200z6 executa Book E clássico (`RCHW[VLE] = 0`) ou VLE. O OpenEMS é **C++17** (`Makefile`: `-std=c++17`). O porting GPEC2A já validou o caminho Book E com o GCC 13 do Ubuntu (`-mcpu=e500mc -msoft-float`, auditoria de instruções contra o RM do núcleo, suíte rodando em `qemu-ppc` big-endian; ver `docs/mpc5674f_gpec2a_plano.md`, "Teste de compilação em Book E"). O GCC mainline **não** gera VLE, e o SPE foi removido do GCC. Com VLE o projeto fica preso ao GCC VLE da NXP (S32 Design Studio for Power).
* **GCC da NXP verificado (2026-12-20):** o S32DS for Power parou na v2.1 Update 14 (04/12/2020), com *"GNU Build Tools for e200 processors (VLE and BookE ISA support, based on gcc 4.9.4…)"* (notas da v2.1). O pacote mais novo da página de downloads da NXP é o *NXP Embedded GCC for Power Architecture v4.9.4 build 1705* (20/12/2021). Não há GCC mais novo para e200. O 4.9 não aceita `-std=c++17`. Rebaixar o OpenEMS seria pouco trabalho: o único recurso de C++17 em uso são 309 *namespaces* aninhados, e há 25 funções `constexpr` a revisar. Ainda assim, o compilador é de 2016 e tem bugs de VLE relatados no fórum da NXP.
* **Custo do soft-float medido (2026-12-20): zero.** Com `tools/mpc5674_check.sh` do OpenEMS (`-mcpu=8548 -msoft-float -O2`, sem `EMS_HOST_TEST`), os 42 objetos de `engine`/`drv`/`app` (~41,6 mil instruções) não têm **nenhuma** instrução de ponto flutuante (FPU clássica ou SPE) e **nenhuma** chamada a rotina de soft-float (`__addsf3`, `__mulsf3`, `__floatsisf`, `__adddf3`…). O runtime externo é só `__divdi3`, `__udivdi3`, `memcpy` e `memset`. O único `float` do `src/` é o PID legado de `etb_control.cpp`, dentro de `#if defined(EMS_HOST_TEST)`. *(Correção: a revisão anterior listava `float`/`double` em `etb_driver`, `torque_manager`, `fuel_trim`, `ecu_sched` e `nvm_boot`. Eram palavras em comentários, como "double-count".)* O SPE, portanto, não traria ganho. O custo em software que existe é a **divisão de 64 bits** (`__divdi3`/`__udivdi3`), porque o e200z6 só divide 32 bits em hardware, qualquer que seja o compilador. **A medir:** quantas dessas divisões caem nos caminhos de interrupção de dente.
* **Decisão: Book E com GCC 13 mainline e `-msoft-float`** (`RCHW = 0x005A_0000`). Reaproveita a toolchain, o `byte_order.h` e o `make host-test-be` do GPEC2A. O único ganho que restaria ao GCC da NXP seria a densidade do VLE, e isso só importa se o binário se aproximar dos 2 MB. As Fases 2.2, 2.3 e os Artefatos foram reescritos para Book E (2026-12-20).
* **`-mcpu`:** o GPEC2A usa `-mcpu=8548` no `mpc5674-check` (firmware) e `-mcpu=e500mc` no `host-test-be` (suíte no `qemu-ppc`). O GCC mainline não tem alvo `e200z6`; os dois são aproximações e-500. **Auditoria de instruções contra o e200z6 (feita em 2026-12-20, *e200z6 PowerPC Core Reference Manual*, e200z6RM Rev. 0, 06/2004):** desmontei em forma crua (`objdump -M raw`, sem mnemônicos simplificados) os 42 objetos do firmware gerados por `tools/mpc5674_check.sh` (`-mcpu=8548 -msoft-float -O2`) e as duas variantes do `src/hal/mpc5674/boot.S`. Comparei com a Tabela 3-9 do RM do núcleo (*Instructions Sorted by Mnemonic*). Resultado:
  - Firmware: 91 mnemônicos distintos, **todos** na tabela. O `.long` que aparece é dado de tabela de `switch`.
  - `boot.S`: 30 mnemônicos, **todos** presentes. O `sync 0,0` que o desmontador mostra tem o mesmo opcode do `msync` (`0x7C0004AC`).
  - O `isel` é suportado (RM 1.3, *Integer select APU*). O núcleo não tem ponto flutuante Book E nem *load/store string* (`lswi`/`lswx`/`stswi`/`stswx`, RM Tabela 3-1). O GCC não gerou nenhum dos dois.
  - **Não é preciso `-mno-isel` nem mudar o `-mcpu`.** Reaudite sempre que o código ou a versão do GCC mudar.

### 2.2 RCHW (Reset Configuration Halfword)
*(Reescrita para Book E em 2026-12-20. A versão anterior recomendava VLE = 1, `0x015A_0000`.)*
* **Campos** (RM Figura 4-3 e Tabela 4-8, iguais à Figura 2 da `AN2831`): bits 0–4 reservados (*"Write to 0"*), `WTE` (bit 5), `PS0` (bit 6, só boot externo), `VLE` (bit 7) e `BOOTID` (bits 8–15 = `0x5A`).
* **Valor: `RCHW = 0x005A`** (WTE = 0, PS0 = 0, VLE = 0), na primeira meia-palavra do bloco de boot. A palavra seguinte é o vetor de reset. O BAM procura o `RCHW` no início de cada um dos seis blocos do espaço baixo da Flash (`0x0000_0000`, `0x0000_4000`, `0x0001_0000`, `0x0001_C000`, `0x0002_0000`, `0x0003_0000`; RM Tabelas 4-4 e 4-9), e o vetor de reset é o endereço seguinte ao primeiro `RCHW` válido. Com o boot no bloco 0: `RCHW` em `0x0000_0000` e ponteiro de entrada em `0x0000_0004`.
* **Não copie o `RCHW` do GPEC2A.** O `boot_defs.h` do OpenEMS tem `RCHW_VALUE 0x085A`, que liga o bit `SWT` do MPC5674F. No MPC5565 esse bit é reservado, e o SWT do MPC5674F não existe aqui (ver 2.3).
* **`WTE = 1` (`0x045A`) é opcional.** Pela Tabela 4-8, ele faz o BAM zerar `TBU`/`TBL` e ligar o *watchdog* do núcleo e200z6 com *timeout* de 3 × 2¹⁷ ciclos do *clock* de sistema. O RM dá como exemplo cerca de 33 ms com cristal de 8 MHz (sistema a 12 MHz) e 13 ms a 30 MHz. O cristal da E83 ainda não foi medido. Se `WTE = 1`, o `crt0` precisa servir o `TSR` durante a limpeza de ECC (mesmo padrão do GPEC2A, que serve o *watchdog* a cada 1/4 da SRAM) e reprogramar o `TCR` (SPR 340) antes de subir o PLL, porque o *timeout* encurta com o *clock*. **Recomendação:** `0x005A` na bancada e `WTE = 1` só depois que o serviço do *watchdog* estiver testado. O SBC externo (Fase 1.3) já é um *watchdog* independente.
* *Nota:* `RCHW[VLE]`, flags do compilador e TLB precisam concordar. O BAM configura o atributo VLE da página de boot a partir do `RCHW[VLE]` (*"According to RCHW[VLE], the MMU boots using PowerPC Book E code or Freescale VLE code"*, RM 15). Com `0x005A` e código Book E (GCC 13 sem `-mvle`), tudo fica em Book E. Gravar `0x015A` por engano faria o núcleo decodificar Book E como VLE e gerar exceção logo no primeiro *fetch*.

### 2.3 Inicialização da MMU (TLB) e SRAM ECC (80 KB)
* **Boot via Flash/BAM vs. Boot via JTAG/RAM:** Quando o boot ocorre pela Flash interna via BAM, o próprio BAM pré-configura entradas padrão da MMU. Ao carregar código direto na SRAM via JTAG/debugger (ou ao reconfigurar atributos de cache), configure explicitamente as entradas da `TLB1` em `crt0.s`:
  1. **TLB Entry 1 — SRAM interna (`0x4000_0000`, 80 KB):** Mapear com atributo **Cache Inhibited (`I = 1`)** para garantir coerência total de memória com o **eDMA** (`eQADC` e `DSPI`).
  2. **TLB Entry 2 — Peripheral Bridge B (`0xFFF0_0000`, 1 MB):** Mapear com **Guarded + Cache Inhibited (`I = 1, G = 1`)** (cobre `eQADC`, `DSPI`, `FlexCAN`, `INTC`).
  3. **TLB Entry 3 — Peripheral Bridge A (`0xC3F0_0000`, 1 MB):** Mapear com **Guarded + Cache Inhibited (`I = 1, G = 1`)** (cobre `SIU` (`0xC3F9_0000`), `FMPLL`, `eMIOS`, `eTPU_A`).
  * **Correção (auditoria contra o *MPC5565 Reference Manual Rev. 1.0*, Tabela 1-3):** o `SIU` fica em `0xC3F9_0000`–`0xC3F9_3FFF`, dentro da **Peripheral Bridge A**, não da Bridge B — a versão anterior deste plano o colocava erroneamente na Bridge B, por contaminação com o mapa de memória do MPC5674F (porting GPEC2A). O MPC5565 também **não tem módulo `PIT`** (não consta na lista de módulos do capítulo 1.4 do manual); esse módulo existe no MPC5674F, não neste chip — ver correção na Fase 4.2 abaixo.
  * *(Um item 4 que remapeava a Flash com `VLE = 1` foi removido em 2026-12-20: o plano usa Book E.)*
  * **Revisão — a lista acima NÃO deve ser aplicada como está.** O BAM do MPC5565 já entrega, no boot pela Flash, a TLB abaixo (RM, tabela de entradas padrão do BAM):

    | Entrada | Região | Atributos | Endereço | Tamanho |
    | :-- | :-- | :-- | :-- | :-- |
    | 0 | Bridge B + BAM | I, G | `0xFFF0_0000` | 1 MB |
    | 1 | Flash interna | cache habilitado | `0x0000_0000` | 16 MB |
    | 2 | EBI | cache habilitado | `0x2000_0000` → físico `0x0000_0000` | 16 MB |
    | 3 | SRAM interna | **I** | `0x4000_0000` | 256 KB |
    | 4 | Bridge A | I, G | `0xC3F0_0000` | 1 MB |

    A lista anterior reescrevia a **entrada 1 (de onde o código está executando)** como SRAM, e o próximo *fetch* cairia em página inválida. Também pedia 80 KB, que não é tamanho de página: `TSIZE` aceita 4/16/64/256 KB, 1/4/16/64/256 MB (RM, MAS1). **Decisão recomendada:** no boot pela Flash, **não reescrever a TLB**. Com `RCHW[VLE] = 0`, o BAM já deixa a página da Flash em Book E. Ela já tem SRAM *cache-inhibited* (coerente com o eDMA) e as duas *bridges* guardadas, igual ao que o `src/hal/mpc5674/boot.S` do GPEC2A faz. O 256 KB cobrindo 80 KB de SRAM é o padrão da própria NXP. O que acontece num acesso acima de `0x4001_3FFF` (erro de barramento ou *aliasing*) **não foi verificado**; o *linker script* deve limitar a SRAM a 80 KB. A entrada 2 (EBI) pode ser invalidada se a E83 não usar barramento externo. Só ao carregar código por JTAG na SRAM é que o *script* do depurador precisa montar a TLB, e mesmo assim em entradas que não sejam a da página em execução.
  * **Faltava no `crt0`:** `IVPR` + `IVOR0..15` (vetores de exceção, alinhados a 16 bytes) e a inicialização do `INTC` (`INTC_MCR`, `INTC_CPR`, tabela de vetores em modo software ou hardware) antes de `MSR[EE] = 1`. Sem eles, a primeira exceção (inclusive o *Machine Check* de ECC que a limpeza de SRAM previne) desvia para endereço indefinido.
  * **Reaproveitar o `src/hal/mpc5674/boot.S` do GPEC2A: o que muda** (conferido em 2026-12-20 contra o RM do MPC5565, Figura 3-2 e capítulo 8):
    - **SWT:** o `boot.S` serve o SWT do MPC5674F (`LOAD_SWT`). Esse módulo não existe no MPC5565. O mais próximo é o *watchdog* do ECSM (`ECSM_SWTCR/SWTSR/SWTIR`), e o RM manda deixá-lo no estado de reset e usar o *watchdog* do núcleo. Remova o bloco do SWT, ou troque-o por serviço do `TSR` se `WTE = 1` (2.2).
    - **IVOR35:** o `boot.S` grava `SET_IVOR 531` (IVOR35, *performance monitor*). O e200z6 só tem **IVOR32–34** (SPR 528–530, SPE). Remova a linha do IVOR35. No z6, `mtspr` num SPR que não existe, em modo supervisor, gera **exceção de instrução ilegal** (e200z6RM 2.16.1, Tabela 2-40). No `boot.S` ela cairia no meio da montagem dos vetores, e o boot travaria.
    - **SPRs que existem no e200z6** (Figura 3-2): `IVPR` 63, `IVOR0–15` 400–415, `IVOR32–34` 528–530, `SRR0/1` 26/27, `TSR` 336, `TCR` 340, `TBL/TBU` (escrita) 284/285, `MCSR` 572, `HID0` 1008 e `BUCSR` 1013. Bits conferidos no e200z6RM:
      - `HID0_TBEN = 0x4000` (bit 49, Figura 2-37) **vale igual** no z6.
      - **`BUCSR_INIT = 0x206` não serve.** No e200z6 o `BUCSR` só tem `BBFI` (bit 54, `0x200`, invalida o BTB) e `BPEN` (bit 63, `0x1`, liga o BTB). Os bits 55–62 são reservados, *"should be cleared"* (Figura 2-39, Tabela 2-25). O `0x206` do GPEC2A grava `BPRED = 0b11` nesses bits reservados, porque no z7 o `BPRED` fica no `BUCSR`.
      - No z6 o **`BPRED` fica no `HID0`, bits 38–39** (Tabela 2-23: `11` desliga a aceleração nas duas direções, `0x0300_0000`).
      - Equivalente ao GPEC2A no z6: `BUCSR = 0x200` (BTB invalidado e desligado) e, se quiser também a aceleração desligada, `HID0 |= 0x0300_0000` antes do primeiro desvio previsto. Por que o GPEC2A desliga a predição (errata do z7?) tem de ser revisto antes de copiar a política. Para o z6, consulte a errata `MPC5565ACE`.
    - **Cache:** o e200z6 tem **uma** cache unificada de 8 KB (`L1CSR0`, SPR 1010), não as caches I/D separadas do e200z7. O `boot.S` não mexe na cache, mas qualquer código que use `L1CSR1` (SPR 1011) não serve aqui.
    - **Pré-busca no fim da Flash:** o `linker/mpc5674f.ld` reserva os últimos 64 B da Flash porque o e200z7 pré-busca até 64 B adiante. Para o e200z6 isso não foi verificado; manter a reserva é o lado seguro.
    - **Endereços:** `INTC`, `FMPLL`, `FLASH_BIUCR`, `SIU` e o resto vêm do RM do MPC5565, nunca do `regs.h` do GPEC2A. A Fase 2.3 já registra um erro desse tipo (o `SIU` posto na Bridge B por contaminação com o MPC5674F).
* **Limpeza de SRAM para ECC (80 KB completos):** O MPC5565 possui **80 KB de SRAM interna** (`0x4000_0000` a `0x4001_3FFF`) protegida por **ECC**. Antes de acessar qualquer variável em C ou inicializar o *Stack Pointer* (`r1`), preencha todos os **80 KB** (`0x14000` bytes) com `stmw r0, 0(rX)` em loop. São **640 iterações de 128 bytes**: o `stmw r0` grava os 32 GPRs, ou seja 16 escritas de 64 bits alinhadas. Isso inicializa os bits de verificação do ECC e evita exceções de *Machine Check* (*NXP AN5200*). É o padrão das notas da NXP e do `boot.S` do GPEC2A, que hoje usa 512 iterações por quarto de SRAM para os 256 KB do MPC5674F. *(A versão VLE anterior dizia `e_stmw` com 2560 iterações de 32 bytes.)*
* **Confirmado e refinado** por leitura integral da `AN5200.pdf` (Rev. 1, 12/2015, "Error Correcting Codes Implemented on MPC55xx and MPC56xx Devices"): a Tabela 2 confirma que a SRAM interna do MPC5565 usa Hamming/Hsiao Code na configuração **(64+8)** — granularidade de ECC de 64 bits (8 bytes), então qualquer escrita alinhada múltipla de 8 bytes serve (o `stmw r0` de 128 bytes cobre 16 palavras de ECC por iteração). Só uma observação de projeto: os dois exemplos de código oficiais da própria NXP para essa limpeza — o do `AN2865` (MPC5553/5554, 64 KB) e o do próprio `AN5200` (MPC5674F, 256 KB de L2SRAM) — usam `stmw r0, 0(r11)` escrevendo **todos os 32 GPRs** por iteração (128 bytes/iteração), não um subconjunto de 8 registradores como sugeria o cálculo anterior, da versão VLE, de `2560` iterações × 32 bytes (que corresponderia a só 8 GPRs por `e_stmw`). Nenhum dos dois é "errado" — ECC a 64 bits aceita qualquer múltiplo de 8 bytes —, mas ao escrever o `crt0.s` de verdade, seguir o padrão oficial de 32 GPRs (`640` iterações de 128 bytes para os 80 KB do MPC5565) é mais eficiente e evita o tipo de erro já visto em outro projeto deste mesmo usuário (`gpec2a_re`), onde uma rotina equivalente começando em `r7` em vez de `r0` deixou registradores sem inicializar e sobrepôs memória.

### 2.4 Clock (FMPLL) e Grade de Velocidade do Silício
* O MPC5565 é fabricado em três *speed grades*: **80 MHz** (`MPC5565xxx80`), **112 MHz** (`MPC5565xxx112`) e **132 MHz** (`MPC5565xxx132`).
* Confira a marcação física impressa no encapsulamento do MPC5565 da sua placa E83 e meça a frequência do cristal externo antes de programar `FMPLL_SYNCR` (`0xC3F8_0000`). Comece com **80 MHz** (seguro para qualquer grade) antes de escalar para 112/132 MHz.
* **Confirmado** pela Data Sheet real (`MPC5565.pdf`, Document Number MPC5565, **Rev. 3, maio de 2012** — a mesma revisão citada no cabeçalho deste plano). A Tabela 1 ("Orderable Part Numbers") lista os part numbers exatos: `MPC5565MVZ80/112/132` (encapsulamento 324 PBGA *lead-free*) e `MPC5565MZQ80/112/132` (324 PBGA SnPb), com frequência máxima (`fMAX`) de 82/114/135 MHz respectivamente — as três grades de velocidade do plano batem. A mesma Data Sheet confirma o encapsulamento **324 PBGA** (Fase 1) e as tensões `VDD` (núcleo, 1,5 V) e `VRC33`/`VDDSYN`/`VDD33` (3,3 V) citadas na Fase 1.3 — mas **não usa o termo "LVI" (Low Voltage Interrupt)** em nenhum lugar; o nome oficial NXP para o limiar de tensão do núcleo é `VPOR15` (*Power-On Reset*, 1,5 V) e a tensão de regulação do VRC (`VVRC33REG`, mínimo 3,0 V). Ajustar a terminologia da Fase 1.3 para esses nomes reais, em vez de "LVI".
* **Revisão — *wait states* da Flash (`FLASH_BIUCR`, `0xC3F8_801C`).** Faltava esse passo, e ele condiciona subir o clock. O *reset* deixa o caso mais lento (`APC = RWSC = 0b111`, `WWSC = 0b11`, *prefetch* desligado). Isso é seguro em qualquer frequência, mas lento. O registrador **não pode ser escrito enquanto se executa da Flash** (*"must not be written while executing from flash"*, RM 13.3.2.8): a escrita tem de ser feita por uma rotina copiada para a SRAM, com escrita de 32 bits. Valores da Tabela 13-14 do RM:

  | `f_sys` máx. | `APC` | `RWSC` | `WWSC` |
  | :-- | :-- | :-- | :-- |
  | até 82 MHz (80 MHz com FM de 2 %) | `0b001` | `0b001` | `0b01` |
  | até 102 MHz | `0b001` | `0b010` | `0b01` |
  | até 132 MHz | `0b010` | `0b011` | `0b01` |

  Ordem: subir o FMPLL **primeiro** com os *wait states* do *reset* e só depois reduzi-los para a linha da frequência final. Para descer o clock, fazer o inverso.
* **HAL escrita (2026-12-20): `firmware/mpc5565/clock.c/.h` e `flash_biu.c/.h`.** Não executada no chip.
  - **Limites do FMPLL** (Data Sheet Rev. 3, Tabela 12): cristal de 8–20 MHz com `PLLCFG[2]` baixo, saída do pré-divisor de 4–20 MHz, ICO de 48 MHz a `fMAX`, travamento em até 750 µs. `Fsys = Fref × (MFD + 4) / ((PREDIV + 1) × 2^RFD)` (RM Tabela 11-9).
    - Consistência: o reset (`MFD = 2`, `RFD = 2`) dá 1,5 × Fref, ou seja 12 MHz com cristal de 8 MHz, como no exemplo do RCHW.
  - **Configuração em compilação:**
    - `E83_XTAL_HZ` é **obrigatório**, porque o cristal da E83 ainda não foi medido. O build falha sem ele.
    - `E83_FSYS_HZ` tem padrão de 80 MHz; `E83_FMAX_HZ` tem padrão de 82 MHz (grade 80).
    - Os `_Static_assert` aceitam 8, 10, 16 e 20 MHz para 80 MHz e barram 12 MHz (MFD não inteiro), 25 MHz e 4 MHz (fora da faixa).
  - **`PREDIV = 0` sempre**, pela errata `e2181`: com `PREDIV` de 1 a 4 o PLL pode travar sem saída, e só desligando o chip.
  - **Modo de clock conferido na entrada.** O modo é fixado no reset pelos pinos `PLLCFG`/`RSTCFG`, que na E83 ainda não foram medidos. A rotina lê `MODE`, `PLLSEL` e `PLLREF` no `FMPLL_SYNSR` (bits 24–26) e, se o chip não estiver em *crystal reference*, retorna `E83_CLOCK_ERR_MODE` sem escrever nada.
    - Em *bypass*, o `MFD` não tem efeito.
    - Em 1:1, o `MFD` é ignorado mas o `LOCK` sobe, e a rotina daria OK a 2 × Fref.
  - **Sequência** (RM 11.4.3.1):
    1. Sem modulação de frequência; `LOLRE`, `LOLIRQ`, `LOCEN` e `LOCRE` desligados.
    2. Grava `PREDIV`/`MFD` finais com `RFD = 1`, o que dá 40 MHz intermediários.
    3. `msync`, depois espera o `LOCK` com limite de voltas.
    4. Grava `RFD = 0` (80 MHz).
    5. Limpa `LOLF` (errata `e1111`) e liga `LOLRE`, como o RM 11.4.2.5 recomenda.
    6. Liga `LOCEN` (detecção de perda de clock).
    7. Limpa `LOCF` (bit 29). Com `LOCF = 1`, ligar `LOCRE` causa reset imediato (RM Tabela 11-4).
    8. Liga `LOCRE` se `E83_CLOCK_LOSS_RESET = 1`, que é o padrão.
  - **Política de perda de clock: decisão do projeto, ainda não confirmada.**
    - Com `LOCRE`, um cristal que falha reinicia o chip, e ele só sai do reset quando o cristal voltar e o PLL travar. O motor apaga com as saídas no estado de reset.
    - Sem `LOCRE` (`E83_CLOCK_LOSS_RESET = 0`), o FMPLL passa para o auto-clock (RM 11.4.2.6.1). A frequência fica indeterminada (7,4–17,5 MHz), e injeção e ignição seguiriam com tempos errados por um fator de 5 a 10. Por isso o padrão é o reset.
  - **Falha do clock:** a sequência de referência (o `main` do `check.sh`) vai para o `e83_trap` (reset por software) e não liga o eTPU.
  - **Posições de bit conferidas por compilação:** um teste ad hoc com `_Static_assert` comparou as 22 máscaras de campo com os números de bit das Tabelas 11-4, 11-5 e 13-13 do RM. A primeira versão tinha o `LOCF` no bit 27 (que é o `LOCKS`) e foi corrigida.
  - **Ponte A:** as escritas no FMPLL já saem do reset sem buffer (`PBRIDGE_A_OPACR0`, `0b0100`), como o RM pede.
  - **Errata `e1232`:** só vale acima de 112 MHz; não se aplica a 80 MHz.
  - **`FLASH_BIUCR`** (Tabela 13-14, linha de até 82 MHz), escrito em dois passos:
    1. `0x0000_2901`: `APC = 001`, `WWSC = 01`, `RWSC = 001` e `BFEN = 1`, com o *prefetch* desligado.
    2. `0x0001_2955`: acrescenta *prefetch* só do núcleo (`M0PFE`), disparado por rajada (`DPFEN` = `IPFEN` = `01`), com `PFLIM = 010`. A tabela permite o máximo (`11`/`11`/`110`); fica o conservador até medir.
  - **A escrita do `FLASH_BIUCR` roda da SRAM:**
    - A função fica na seção `.ramfunc`, posta dentro da `.data`, e o `crt0` a copia.
    - A chamada é indireta (`bctrl`), porque a SRAM está a mais de 32 MB da Flash e o `ld` do alvo Linux não aceita `longcall` num executável estático.
    - As interrupções ficam desligadas (`MSR[EE] = 0`) durante a troca.
    - O `check.sh` exige que o corpo dessa função só tenha `msync`/`isync`/`stw`/`blr`, sem leitura da Flash.
  - **Coerência com o eTPU:** o `etpu_init.c` inclui o `clock.h` e reprova o build se `SYS_FREQ_HZ` (TCR1 = `SYS_FREQ_HZ` / 2) for diferente de `E83_FSYS_HZ`. O `check.sh` testa que o build reprova com 96 MHz.
  - **Headers em C++17:** `clock.h` e `flash_biu.h` têm `extern "C"` e usam `static_assert` em C++. O `check.sh` compila os dois com `g++-13 -std=c++17` e confere que o símbolo não sai mutilado.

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
* **Separação de arquivos na árvore de build:** No compilador do host (GCC 13 Book E, Fase 2.1), compile **apenas** os arquivos de host (`etpu_util.c` e as APIs `etpu_<func>.c`) junto com o header `etpu_set.h`. Não inclua os arquivos de microcódigo (`etpuc_*.c`), que são exclusivos do compilador ETEC/CodeWarrior.
* **Confirmado ao vivo**, usando a ferramenta oficial da NXP (`eTPU Function Selector`, `https://www.nxp.com/webapp/etpu/`, acessada em dezembro/2026): o `MPC5565` está disponível como alvo (`-Select device-` → `MPC5565`) e a própria página informa **12288 Bytes** de memória de código disponível — bate com a `EB659` e o Reference Manual. Essa é a mesma ferramenta citada no catálogo de documentação do usuário para o `AN4687`; existe também uma variante `CodeWarrior eTPU Function Selector` (`/webapp/etpu_cw/`).
* **Revisão — o Function Selector NÃO é a fonte do `etpu_set.h` deste plano.** As funções de motor que ele oferece são do **Set 2** (AN3768: `ENGINE_POSITION_CRANK/CAM`, `FUEL`, `SPARK`, `KNOCK_WINDOW`, `TOOTHGEN`; mapeamento conferido na planilha `eTPU_function_source_codes_May_2023.xlsx`). A API delas é diferente da AN4907 (`CRANK`, `CAM`, `INJ`, `FUEL`, `SPARK`, `KNOCK`, `TG`, `CRANK_EMUL`), que é a que este plano e os `etpu_*.c/.h` do repositório usam. Misturar os dois gera um `etpu_set.h` cujos números de função e *offsets* de parâmetro não batem com as APIs. A imagem certa já existe pronta: `AN4907SW/eTPU_Dev_CodeWarrior10.2.2/EngineControlSet/ETPU configuration/cpu/` (`etpu_set.h` com `FS_ETPU_ARCHITECTURE ETPU`, `FS_ETPU_ENTRY_TABLE 0x0000`, `FS_ETPU_MISC 0xc46871a4`, mais os `etpu_*_auto.h` que os headers do repositório incluem e que hoje **faltam no repositório**). A pasta irmã `ETPU2 configuration` é a do MPC5674F; não a use.

### 3.2 Conjunto Enxuto Definido (~9,0 a 9,5 KB de SCM — cabe nos 12 KB)
1. **`CRANK` (1 canal):** Roda fônica **60-2**, gerando o relógio angular `TCR2` com interpolação em hardware via **EAC (`TRR`)**.
2. **`CAM` (1 canal):** Sensor de fase para sincronismo completo de 720° via *hardware link* do `CRANK`.
3. **`FUEL` (4 canais):** Injeção sequencial PFI baseada em ângulo (`TCR2`) e tempo (`TCR1`), com compensação de *dead time* e pulso adicional de aceleração rápida.
4. **`SPARK` (4 canais):** Controle de *dwell* (tempo) e avanço de ignição (ângulo `TCR2`) com reavaliação dente-a-dente.
5. **`KNOCK` (1 canal em `eTPUA[26..31]`, com pino físico):** Gera a janela angular de detonação (`10°` a `60° DPMS`) por cilindro e, no modo `FS_ETPU_KNOCK_FM1_MODE_TRIGGER`, uma onda quadrada de período `trigger_period` (em ticks de TCR1) que dispara a `CFIFO` correspondente do eQADC a **50 kHz**. Não existe canal "interno/virtual" para isso: ver portão na Fase 1.4.
6. **`PWM` (2 a 4 canais):** Atuadores auxiliares rápidos (solenoide de boost EBC, VVT, etc.). **A AN4907 não tem PWM**, e o PWM do Function Selector é de outro conjunto. Use o **eMIOS** (24 canais, modo OPWM), que não consome SCM.

* **Medição corrigida (substitui a "medição real" da revisão anterior).** O número de "~5,07 KB" vinha do Function Selector com funções do **Set 2** e não vale para este plano (ver Fase 3.1). O tamanho real da imagem AN4907 para **eTPU1**, lido do `etpu_report.html` da configuração `ETPU configuration`, é:

  | Função | Código (B) |
  | :-- | --: |
  | `CRANK` | 3824 |
  | `INJ` | 1348 |
  | `SPARK` | 992 |
  | `FUEL` | 648 |
  | `CRANK_EMUL` | 628 |
  | `TG` | 484 |
  | `KNOCK` | 384 |
  | `CAM` | 268 |
  | `set` (erro global, `Link4`) | 84 |
  | **Total de código** | **8660** |

  Somada à tabela de entrada (`0x000`–`0x1FF`, 512 B), a imagem vai até `0x23D4` = **9172 B**, e sobram **3116 B** dos 12288. O "~9,0 a 9,5 KB" original estava certo em ordem de grandeza. O `CRANK` eTPU1 é menor que o do eTPU2 (4372 B): o total eTPU2 é 9324 B, que é o número do catálogo. `INJ`, `CRANK_EMUL` e `TG` (2460 B) não são usados pelo plano, mas **só saem recompilando a biblioteca** com o compilador eTPU (ETEC ou CodeWarrior eTPU). Com a imagem pronta, eles ficam, e cabem.
* **SDM (2,5 KB = 2560 B) — estimativa, não medido.** Os quadros de parâmetro de `*_NUM_PARMS` nos `*_auto.h` eTPU1 são: `CRANK` 88 B, `CAM` 16 B, `FUEL` 64 B, `SPARK` 56 B, `KNOCK` 32 B. Para 1 + 1 + 4 + 4 + 1 canais (alinhados a 8 B), dá ~616 B. A isso somam-se o *log* de períodos de dente (120 × 4 = 480 B com `TOOTH_PERIODS_LOG_ON`), o *log* do `CAM`, as janelas do `KNOCK`, os parâmetros de faísca simples e os globais. Total da ordem de **~1,3 KB**, com folga. Confirmar com `fs_etpu_malloc` no chip, que retorna 0 se faltar SDM.

### 3.3 Base de Tempo e Parâmetros para Roda 60-2

**Revisão:** o bloco anterior foi substituído. Seus defeitos:
- as razões fracionárias eram `0x008000`–`0x018000`, ou seja 0,002–0,006 em `UFRACT24`, quando a NXP usa 0,2–0,6;
- o `gap_ratio` estava com o sentido invertido ("1,5×");
- usava o campo inexistente `log_tooth_period`;
- faltavam `teeth_per_sync`, `tcr2_ticks_per_add_tooth`, `link_*` e `cpba*`;
- o *timeout* de 500 ms foi anotado como "~120 rpm", mas a 500 ms por dente uma roda 60-2 gira a ~2 rpm;
- presumia TCR1 = 1 MHz, que o eTPU1 não dá com prescaler 80.

Os valores abaixo seguem o `etpu_gct.c`/`etpu_gct.h` do demo oficial **AN4908** (`MPC5674F_EngineControlDemo`, roda 36-1), adaptados para 60-2 e para o eTPU1.

```c
#include "etpu_util.h"
#include "etpu_set.h"     /* AN4907SW, pasta "ETPU configuration" (eTPU1) */
#include "etpu_crank.h"

/* --- Base de tempo (eTPU1) ---
 * TCR1 = f_sys / 2 / TCR1P. Com TCR1CS so existe DIV2 no eTPU1 (TCR1CS_DIV1 e eTPU2).
 * A 80 MHz e prescaler 1: TCR1 = 40 MHz (25 ns/tick; contador de 24 bits estoura em 0,42 s). */
#define SYS_FREQ_HZ           80000000UL
#define TCR1_FREQ_HZ          (SYS_FREQ_HZ / 2UL / 1UL)
#define MSEC2TCR1(x)          ((uint32_t)((uint64_t)TCR1_FREQ_HZ * (x) / 1000UL))
#define USEC2TCR1(x)          ((uint32_t)((uint64_t)TCR1_FREQ_HZ * (x) / 1000000UL))
#define UFRACT24(x)           ((uint32_t)((x) * 0xFFFFFF))
#define FS_ETPU_ENTRY_TABLE_ADDR (((FS_ETPU_ENTRY_TABLE) >> 11) & 0x1F)  /* de etpu_gct.h (AN4908); nao esta no etpu_util.h 3.2 */

#define TEETH_TILL_GAP        58
#define TEETH_IN_GAP          2
#define TEETH_PER_CYCLE       120                     /* 720 graus */
#define TCR2_TICKS_PER_TOOTH  100
#define TCR2_TICKS_PER_CYCLE  (TEETH_PER_CYCLE * TCR2_TICKS_PER_TOOTH)  /* 12000 = 720 graus */
#define DEG2TCR2(x)           ((x) * TCR2_TICKS_PER_CYCLE / 720)

#define ETPU_CH_CRANK  0      /* OBRIGATORIO: canal 0 (angle mode no eTPU1) */
#define ETPU_CH_CAM    1      /* ajustar conforme a matriz de continuidade */

const struct etpu_config_t my_etpu_config = {
  /* mcr */   FS_ETPU_GLOBAL_TIMEBASE_DISABLE | FS_ETPU_MISC_DISABLE,
  /* misc */  FS_ETPU_MISC,
  /* ecr_a */ FS_ETPU_ENTRY_TABLE_ADDR          /* ETB: bits baixos do ECR. Nao por prescaler aqui! */
            | FS_ETPU_CHAN_FILTER_2SAMPLE
            | FS_ETPU_FILTER_CLOCK_DIV2
            | FS_ETPU_PRIORITY_PASSING_ENABLE
            | FS_ETPU_ENGINE_ENABLE,
  /* tbcr_a */ FS_ETPU_TCRCLK_MODE_2SAMPLE
            | FS_ETPU_TCRCLK_INPUT_DIV2CLOCK
            | FS_ETPU_TCR1CS_DIV2               /* unica opcao no eTPU1 */
            | FS_ETPU_TCR1CTL_DIV2
            | FS_ETPU_TCR1_PRESCALER(1)          /* TCR1 = 40 MHz */
            | FS_ETPU_TCR2CTL_FALL               /* conforme demo; conferir com a polaridade do CKP */
            | FS_ETPU_TCR2_PRESCALER(1)
            | FS_ETPU_ANGLE_MODE_ENABLE,         /* AM=1 (canal 0). _CH1/_CH2 sao eTPU2 */
  /* stacr_a */ 0,
  /* ecr_b, tbcr_b, stacr_b */ 0, 0, 0,         /* nao ha eTPU_B no MPC5565 */
  /* wdtr_a, wdtr_b */ 0, 0                      /* watchdog de thread: eTPU2; zero no eTPU1 */
};

struct crank_instance_t crank_instance = {
  ETPU_CH_CRANK,                          /* chan_num */
  FS_ETPU_PRIORITY_HIGH,                  /* priority */
  FS_ETPU_CRANK_FM0_USE_TRANS_FALLING,    /* polarity: conferir no osciloscopio (sinal condicionado) */
  TEETH_TILL_GAP,                         /* teeth_till_gap */
  TEETH_IN_GAP,                           /* teeth_in_gap (1..3) */
  TEETH_PER_CYCLE,                        /* teeth_per_cycle */
  TCR2_TICKS_PER_TOOTH,                   /* tcr2_ticks_per_tooth (1..1024) */
  0,                                      /* tcr2_ticks_per_add_tooth: roda sem dente adicional */
  FS_ETPU_CRANK_FM1_TOOTH_PERIODS_LOG_ON, /* log_tooth_periods */
  /* link_cam: 4 NUMEROS de canal, 1 por byte (header: "single Cam on channel 1, use 0x01010101") */
  (ETPU_CH_CAM << 24) | (ETPU_CH_CAM << 16) | (ETPU_CH_CAM << 8) | ETPU_CH_CAM,
  /* link_1..link_4: canais avisados em stall, 1 numero de canal por byte (demo: link_1 = sparks,
     link_2 = fuels, link_3 = knocks/inj_banks). ATENCAO: byte 0 = canal 0 = o proprio CRANK.
     Bytes sem uso devem repetir um canal ja avisado (ex.: o do CAM), nunca ficar 0.
     Deixado sem valor de proposito: nao compila ate os canais da Fase 1.4 estarem fixados. */
  LINK_1_SPARKS, LINK_2_FUELS, LINK_3_KNOCK, LINK_4_SPARE,
  0,                                      /* cpba: 0 = fs_etpu_crank_init aloca na SDM (etpu_crank.c:163) */
  0                                       /* cpba_tooth_period_log: 0 = aloca teeth_per_cycle*4 B (etpu_crank.c:181) */
};

struct crank_config_t crank_config = {
  TEETH_TILL_GAP + TEETH_IN_GAP,   /* teeth_per_sync: 60 dentes (1 volta) entre sincronismos */
  MSEC2TCR1(10),                   /* blank_time: 10 ms ignorando bordas apos a partida */
  5,                               /* blank_teeth */
  UFRACT24(0.6),                   /* gap_ratio: teste ABA, falha se 0,6 * T_falha > T_dente */
  UFRACT24(0.2),                   /* win_ratio_normal: janela de aceitacao +/-20 % */
  UFRACT24(0.5),                   /* win_ratio_across_gap */
  UFRACT24(0.2),                   /* win_ratio_after_gap */
  UFRACT24(0.5),                   /* win_ratio_after_timeout */
  MSEC2TCR1(50)                    /* first_tooth_timeout: 50 ms entre dentes (~20 rpm em 60-2) */
};
```

* **A ordem dos campos importa:** as structs da AN4907 têm membros `const`. A inicialização posicional acima segue a declaração de `firmware/etpu/lib/etpu_crank.h`. A inicialização designada também funciona em C99, mas precisa nomear `log_tooth_periods` (com "s").
* **`gap_ratio` para 60-2:** o período da falha é ~3× o de um dente, e `0,6 × 3 = 1,8 > 1` detecta com folga mesmo com aceleração forte na partida. O demo usa 0,6 com 36-1 (falha de 2×, `0,6 × 2 = 1,2`). Para 60-2 há margem para baixar até ~0,45, se aparecerem falsas detecções.
* **Unidades nas demais funções:** todo tempo em `USEC2TCR1`/`MSEC2TCR1` (inclusive `KNOCK.trigger_period = USEC2TCR1(20)` = 800 ticks a 40 MHz). Todo ângulo em `DEG2TCR2`, dentro de 0..12000. `tdc_angle` dos cilindros 1-3-4-2 = `DEG2TCR2(0/180/360/540)`. Os ângulos de `FUEL`/`SPARK` relativos ao TDC são `int24` (positivo = antes do PMS).

---

## Fase 4: Aquisição Analógica (eQADC) e Detonação (Cilindro 86 mm)

O MPC5565 possui um bloco **eQADC duplo de 12 bits (40 canais)** com conversão de até **1,25 µs**, **6 filas (`CFIFO0..5`)** e suporte nativo a **eDMA**.

* **Revisão da taxa:** o RM (cap. eQADC, *Features*) dá precisão-alvo de 10 bits a 400 ksps (`ADC_CLK` = 6 MHz) e de 8 bits a 800 ksps (`ADC_CLK` = 12 MHz), ambas **"for differential conversions"**. Os 1,25 µs correspondem a 800 ksps com **8 bits** efetivos, em diferencial. Para entradas *single-ended* (0–5 V, o caso dos sensores da E83) o RM não dá número melhor que esse. Os 12 bits são a resolução do conversor, não a precisão nessa taxa. Para detonação a 50 kHz × 1 canal, use `ADC_CLK` = 6 MHz (10 bits efetivos), com folga larga. O *sample time* padrão é de 2 ciclos, e 8/64/128 são opcionais.
* **Gatilho de hardware das filas** (RM Tabela 6-132, selecionado em `SIU_ETISR.TSELn`):

  | Fila | eTPU | eMIOS | ETRIG |
  | :-- | :-- | :-- | :-- |
  | `CFIFO0` | `eTPUA[30]` | `eMIOS[10]` | `ETRIG[0]` |
  | `CFIFO1` | `eTPUA[31]` | `eMIOS[11]` | `ETRIG[1]` |
  | `CFIFO2` | `eTPUA[29]` | `eMIOS[15]` | `ETRIG[0]` |
  | `CFIFO3` | `eTPUA[28]` | `eMIOS[14]` | `ETRIG[1]` |
  | `CFIFO4` | `eTPUA[27]` | `eMIOS[13]` | `ETRIG[0]` |
  | `CFIFO5` | `eTPUA[26]` | `eMIOS[12]` | `ETRIG[1]` | Escolha a fila pelo canal disponível, não o contrário.

### 4.1 Errata Oficial de Silício (`MPC5565ACE`)
* **Errata `e652`:** O canal interno de calibração de 50% (Canal 42) retorna aproximadamente **20 mV abaixo** do valor real.
* **Ação obrigatória:** Utilize os canais de calibração de **25% e 75%** com *Long Sample Time* (`LST = 0b10` ou `0b11`, 64 ou 128 ciclos) para calcular o ganho e o *offset* do ADC.
* **Verificado:** conferido ponto a ponto contra o documento oficial `MPC5565ACE.pdf` (Mask Set Errata for Mask REVA, Rev. 30 APR 2013, NXP). Texto oficial do `e652`: "The 50% reference point will actually return approximately 20mV (after calibration) lower than the expected 50% of difference between VRH and VRL. Workaround: Do not use the 50% point to calibrate the ADC. Only use the 25% and 75% points for calibration." O `e651` vizinho confirma a exigência de `LST` de 64/128 ciclos para o canal de 25% (canal 44). A mesma errata confirma de forma independente a SRAM de **80 KB** (`e4026`: "SRAM size is now 80 Kbytes instead of 64K") e não lista nenhum erratum sobre `PIT` ou `SIU_ISEL`, reforçando que esses dois módulos não existem no MPC5565.

### 4.2 Fila 1 — Sensores Gerais (MAP 3/4 bar, TPS1/2, APP1/2, ECT, IAT, Bateria)
* Configure a `CFIFO1` disparada periodicamente a cada **1 ms**, com o **eDMA** transferindo os resultados da `RFIFO1` direto para um vetor na SRAM (na seção `.dma_buffers` não cacheada).
* **Correção:** a versão anterior citava um módulo `PIT` (*Periodic Interrupt Timer*) como fonte do disparo periódico. O MPC5565 **não tem módulo PIT** — ele não consta na lista de módulos do capítulo 1.4 do *Reference Manual Rev. 1.0* (existe no MPC5674F, usado no porting GPEC2A, não aqui). No MPC5565, gere o disparo periódico por um canal do **eMIOS** em modo contador/*Modulus Counter* (ou por um canal eTPU dedicado), não por um PIT inexistente.
* **Revisão:** para a `CFIFO1` o gatilho de hardware tem de ser **`eMIOS[11]`** (ou `eTPUA[31]`/`ETRIG[1]`), pela Tabela 6-132. Um canal eMIOS qualquer não serve. Alternativa sem restrição de canal: disparo por software (`EQADC_CFCRn[SSE]`) a partir de uma interrupção periódica do eMIOS ou do *decrementer* do núcleo.

### 4.3 Fila 0 (Alta Prioridade) — Detonação para Cilindro de 86 mm
* **Frequência Central ($f_0$):** Para cilindro de **86 mm**, o 2º modo harmônico de ressonância acústica fica em **$f_0 = 6.662\ \text{Hz}$** (evitando ruídos mecânicos de baixa frequência de válvulas/tuchos).
  * **Revisão:** 6,66 kHz é o **1º modo circunferencial (1,0)** da fórmula de Draper, $f = 1{,}841\,c/(\pi B)$, não um "2º harmônico". Com $B$ = 86 mm, o valor depende da velocidade do som no gás quente: dá 6,1 / 6,5 / 6,8 kHz para $c$ = 900 / 950 / 1000 m/s. Trate 6662 Hz como ponto de partida e **calibre $f_0$ no motor** (FFT de um evento de detonação real). O $Q$ = 3,5 (banda de ~1,9 kHz) tolera esse erro.
  * **Pré-condição de hardware:** confirme se a E83 tem um CI condicionador de detonação dedicado (filtro/integrador analógico com interface SPI). Se tiver, o sinal que chega ao ADC pode já vir filtrado ou retificado, e o biquad em software não se aplica do jeito descrito.
* **Amostragem ($F_s$):** O canal `KNOCK` do eTPU abre a janela angular (`10°` a `60° DPMS`) e dispara a `CFIFO0` a **$F_s = 50\ \text{kHz}$** ($T_s = 20\ \mu\text{s}$), transferindo as amostras via **eDMA** para a SRAM. *(Revisão: `CFIFO0` exige o `KNOCK` em **`eTPUA[30]`**; outro canal de 26–31 muda a fila, conforme a tabela da introdução da Fase 4: 31→`CFIFO1`, 29→2, 28→3, 27→4, 26→5.)*
* **Correção sobre a citação da `AN4209`:** lida por completo, a `AN4209` ("Knock Filter", Rev. 1, 09/2011) é escrita **especificamente para o MPC5674F** e descreve o filtro de detonação usando os **8 blocos de Decimation Filter em hardware** (`DECFILT_A`–`H`) ligados ao `EQADC_A`/`EQADC_B` desse chip — um recurso que **não existe no MPC5565** (zero ocorrências de "decimation" no *Reference Manual Rev. 1.0* do MPC5565; o eQADC de 1ª geração deste chip não tem filtro de decimação embutido). Isso não invalida a abordagem deste plano — o filtro biquad IIR em software (`knock_process_window`, Q15) é justamente o caminho certo **porque** o MPC5565 não tem a alternativa em hardware da `AN4209` — mas a citação da `AN4209` deve ser lida como inspiração de projeto (técnica de filtro de detonação), não como referência de registrador/implementação válida para este chip.
* **Remoção Dinâmica de Offset DC e Filtro Passa-Banda IIR Biquad (Q15, $f_0 = 6.662\ \text{Hz}$, $Q = 3,5$):**
  * Em vez de subtrair uma constante fixa (`2048`) que sofre deriva térmica nos resistores de bias da E83 e gera transiente inicial (*ringing*) no filtro IIR, calcule a **média DC instantânea da própria janela** antes de filtrar:

```c
#include <stdint.h>

/* Coeficientes Q15 para f0 = 6662 Hz @ Fs = 50 kHz (Q = 3.5).
 * Conferido numericamente (revisao 2026-12-20): pico em 6662 Hz, ganho 1,000, Q(-3 dB) = 3,50.
 * KNOCK_A1 (-39173) nao cabe em int16: manter os produtos em int64 como abaixo. */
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
* `firmware/mpc5565/mpc5565_e83.ld`: mapa de memória (2 MB de Flash, **80 KB de SRAM**, RCHW). *(O texto original chamava o arquivo de `linker.ld` e pedia `.dma_buffers`; ver a revisão abaixo.)*
* `firmware/mpc5565/crt0.S`: *startup* **Book E** (`RCHW = 0x005A`; o texto original dizia VLE, `0x015A0000`).
  - Mantém a TLB do BAM, com a SRAM já *cache-inhibited*.
  - Faz a limpeza ECC dos **80 KB** com `stmw r0` (640 × 128 B).
  - Monta o `IVPR` e os IVOR0–8, 10–15 e 32–34.
  - **Não** inicializa o FMPLL: ele fica para a HAL, porque depende do cristal.
* `etpu_init.c`: Inicialização completa do `eTPU_A` (1ª geração, limite **12 KB SCM**) com `CRANK`, `CAM`, `FUEL`, `SPARK` e `KNOCK` @ 50 kHz.

**Revisão (estado real em 2026-12-20):**
- **`crt0.S` e *linker script* escritos em 2026-12-20**, em `firmware/mpc5565/`: `crt0.S`, `boot_defs.h`, `mpc5565_e83.ld` e `check.sh`. Conteúdo:
  - **Boot:** só pela Flash, Book E, `RCHW = 0x005A`.
  - **Inicialização:** BTB invalidado e desligado (`BUCSR = 0x200`). ECC dos 80 KB com 640 × `stmw r0`. Cópia da `.data`, zera a `.bss` e roda os construtores.
  - **Vetores:** `IVPR` e IVOR0–8, 10–15 e 32–34. O IVOR9 não é gravado: a interrupção não existe no z6, e o manual não diz se o SPR 409 existe.
  - **INTC:** modo vetor por software, 232 vetores, tabela alinhada em 2 KB.
  - **MCSR:** limpo sem nunca gravar 1 num bit. O e200z6RM Rev. 0 dá o registrador como R/W, sem *write-1-to-clear*.
  - **Mapa:** Flash 2 MB − 64 B, SRAM 80 KB, pilha de 8 KB no topo (`0x4001_4000`).
  - **Trap:** exceção sem *handler*, ou fonte do INTC sem ISR, faz **reset de sistema por software** (`SIU_SRCR[SSR]`, `0xC3F9_0010` bit 0, RM Tabela 4-3; `CRE` fica em 1). Com `WTE = 0` não há *watchdog* para tirar o chip de um laço, e um eTPU já configurado continuaria disparando. Para depurar por JTAG, monte com `-DE83_TRAP_HANG`, que mantém o laço.
  - **Fica para a HAL em C:** FMPLL (depende do cristal), `FLASH_BIUCR` (rotina na SRAM) e cache.
  - **Cabe na RAM (medido em 2026-12-20):** pelo `mpc5674-check` do OpenEMS, `engine`/`drv`/`app` somam **39.875 B** de `.data`+`.bss`. Somando o *backend* TIM5 que o eTPU substitui (2.290 B), dá cerca de 42 KB dos **72 KB** disponíveis (80 KB menos 8 KB de pilha). Falta somar o `main` e a HAL do E83. A Flash usada é de cerca de 195 KB dos 2 MB.
  - **Verificação (`check.sh`), só estática:** monta e linka com um `main` de teste que tem `.data`, `.bss`, `.rodata` e um construtor, com `--orphan-handling=error`. Confere:
    - o RCHW e o vetor de reset;
    - os vetores dentro dos 64 KB do `IVPR` e a tabela do INTC;
    - a posição das seções e que `_sidata` é a LMA da `.data`;
    - os mnemônicos contra a Tabela 3-9 do e200z6 (`e200z6_mnemonics.txt`) e os SPRs contra a lista conferida.
  - **Teste negativo:** a verificação reprova RCHW `0x085A`, IVOR35, IVOR9, `lwsync` (`0x7C2004AC`), tabela do INTC desalinhada e `_sidata` errado.
  - **Limite:** um erro de lógica nos laços de cópia ou de zeragem passa na verificação estática. Isso só aparece executando no chip ou num simulador de sistema.
  - **Não executado no chip.**
- O texto original de `linker.ld` acima pedia uma seção `.dma_buffers`. Ela não foi criada: a SRAM inteira já é *cache-inhibited* na TLB do BAM, então qualquer buffer em `.bss` serve ao eDMA.
- O ponto de partida natural é `linker/mpc5674f.ld` e `src/hal/mpc5674/boot.S`, do OpenEMS (porting GPEC2A, Book E). Eles já fazem RCHW, ECC da SRAM e cópia da `.data` sem reescrever a TLB do BAM.
- Mudam no MPC5565: tamanhos (2 MB/80 KB), endereços de periféricos, FMPLL, `FLASH_BIUCR` e `IVOR`/`INTC`. E também:
  - `RCHW` passa a `0x005A`. O `0x085A` do GPEC2A liga um bit que no MPC5565 é reservado.
  - Sai o serviço do SWT, porque o módulo não existe.
  - Sai o `IVOR35`, porque o e200z6 só tem IVOR32–34.
  - A limpeza de ECC fica em 640 × 128 B.
  - O `BUCSR` passa a `0x200`, porque o `0x206` grava bits reservados do z6, e o `BPRED` vai para o `HID0` (bits 38–39). O `HID0_TBEN` fica igual.
  - As instruções foram auditadas contra o e200z6RM: todas suportadas (Fase 2.1).
  
  Detalhes na Fase 2.3.
- **Local dos fontes eTPU (2026-12-21):** a biblioteca da AN4907 está em `firmware/etpu/lib/` e o `etpu_init.c` em `firmware/etpu/e83/`, com nomes sem o sufixo de hash. São os únicos que o `check.sh` lê. As cópias com hash que ficavam em `public/assets/aistudio/` foram removidas no mesmo dia (estão no histórico do git). O mapeamento está em `firmware/etpu/ORIGEM.txt`.
- O `etpu_init.c` foi **reescrito em 2026-12-20** a partir do `etpu_gct.c` da AN4908. O que foi feito:
  - **Canais:** CRANK no canal 0 e KNOCK no 30, com `#error` se violados. CAM/FUEL/SPARK são provisórios, com `#warning` até `E83_PINOUT_CONFIRMADO`.
  - **Unidades e endereços:** TCR1 = 40 MHz, todos os tempos via `USEC2TCR1`, endereços do eTPU no MPC5565.
  - **Segurança:** FUEL e SPARK sobem com `GENERATION_DISABLED`, para não haver *dwell* nem injeção antes do sincronismo.
  - **Verificação:** compila sem avisos com `powerpc-linux-gnu-gcc-13 -Wall -Wextra` contra os headers AN4907 e o `etpu_set.h` eTPU1. O link parcial fecha (`etpu_code` = 9172 B). Os valores calculados foram conferidos no `qemu-ppc`.
  - **Não foi executado no chip.** A decisão de fase pelo CAM (`fs_etpu_crank_set_sync`) fica para a aplicação.
- **Headers eTPU1 no repositório (2026-12-20):** `firmware/etpu1/` traz o `etpu_set.h`, os nove `etpu_*_auto.h` de `AN4907SW/.../ETPU configuration/cpu/` e o `typedefs.h` do demo AN4908, copiados sem alteração. Origem e SHA-256 estão em `ORIGEM.txt`. `firmware/mpc5565/rt.c` traz `memcpy`/`memmove`/`memset` para o build sem libc.
- O `check.sh` agora compila e linka `crt0` + `rt.c` + biblioteca eTPU + `etpu_init.c`:
  - sem avisos, fora o `#warning` de pinagem provisória;
  - sem símbolos indefinidos;
  - `etpu_code` = 9172 B (a imagem do eTPU2 reprova);
  - 54 mnemônicos, todos do e200z6;
  - cerca de 20 KB de Flash e 424 B de `.data`+`.bss`.
- **INTC e base de tempo (2026-12-21):** `firmware/mpc5565/intc.c/.h` e `timebase.c/.h`. Verificação estática, nada executado no chip.
  - **Tabela de ISRs na SRAM:** fica no início da `.data` (0x4000_0000, alinhamento de 2 KB de graça), e o `crt0` copia a imagem com as 232 entradas em `e83_trap`. `e83_intc_install(vetor, handler, prioridade)` grava a entrada, faz `msync` e só então a `INTC_PSRn` (RM 10.3.1.6: não mudar a PRIn com o pedido ativo, então o periférico só liga a interrupção depois). Prioridade 0 é recusada, porque nunca passa do CPR.
  - **Também no `intc.h`:** pedidos por software 0–7 (`INTC_SSCIRn`), teto de prioridade com as barreiras do RM 10.5.5.2 (só sobe: pedir menos que o CPR atual não muda nada) e `e83_irq_enable`/`save`/`restore` (`wrteei`/`wrtee`).
  - **Errata conferida (`MPC5565ACE`) para INTC, decrementer, time base e HID0:** nada se aplica a este código. Só a `e1031` toca no assunto: CINV/CLFC da cache abortados por interrupção externa mesmo com `MSR[EE] = 0`; o contorno sobe o CPR a 15 com `e83_intc_raise_priority(15)`. Vale quando a cache for ligada.
  - **`MSR[EE]`:** o `crt0` agora liga só o `MSR[ME]`. O `main` chama `e83_irq_enable()` depois de clock, INTC e base de tempo, como o `clock.h` já pedia (antes o `crt0` ligava `EE` antes do `main`).
  - **Tick pelo decrementer (IVOR10):**
    - Handler próprio em assembly (`e83_dec_isr`), com o mesmo quadro de 80 B do externo, que agora é uma macro compartilhada.
    - Limpa `TSR[DIS]` **antes** de chamar o C, para um handler que passe do período não perder o evento seguinte.
    - Não lê o `IACKR` nem escreve o `EOIR`: o DEC é exceção do núcleo, não fonte do INTC.
    - Inicialização: `DIE` desligado, `DECAR` e `DEC` = `E83_FSYS_HZ`/`E83_TICK_HZ` (80000 para 1 ms), `DIS` limpo, `DIE` + `ARE` ligados, com o `TCR` lido e regravado (o `WRC` trava quando ≠ 0).
    - Período: pela leitura do CORE 2.9.5, `DECAR` ciclos por evento. Se o silício usar `DECAR` + 1, o tick erra 12,5 ppm.
  - **`millis()`/`micros()`:** mesmo contrato do OpenEMS (`uint32_t`, `extern "C"`, dão a volta), calculados do TB de 64 bits (`mfspr` 269/268/269 com releitura), não do contador do tick. Só valem depois do `e83_clock_init()`, porque o TB conta no clock do sistema.
  - **Bits conferidos por `_Static_assert` a cada build:** `TCR[DIE]` = bit 37, `TCR[ARE]` = bit 41, `TSR[DIS]` = bit 36, e o `TSR_DIS_H` do `crt0` igual a `TSR[DIS]`.
  - **`check.sh`:**
    - Tabela no início da SRAM, 232 × 4 B, com a imagem inicial toda em `e83_trap`.
    - IVOR10 desvia para `e83_dec_isr`, que grava `0x0800_0000` no SPR 336 antes de chamar o C e não toca no INTC.
    - O `e83_tick_isr` forte vence o fraco do `crt0`.
    - SPRs novos na lista: 22, 54, 268, 269, 336 e 340.
    - Headers em C++17, com `millis()`/`micros()` `noexcept` como no `hal/stm32h562/system.h` do OpenEMS (o `check.sh` redeclara os dois assim e reprova se divergir).
  - **Testes negativos, rodados uma vez à mão (não fazem parte do `check.sh`):** seis erros injetados reprovaram pelo motivo certo: DEC indo para o trap, tabela na Flash (ASSERT do linker), SPR 409 no lugar do TSR, `DIE`/`DIS` trocados (`_Static_assert`), `TSR_DIS_H` errado e `TSR` limpo depois do C.
  - **Medição:** crt0 + HAL + eTPU = 22,6 KB de Flash e 1,4 KB de `.data`+`.bss` (a tabela ocupa 928 B da SRAM).
- **Teste de link do OpenEMS na E83 (2026-12-21):** `firmware/openems_link/link_openems.sh`. Só link e auditoria; **não é firmware executável**.
  - **Fonte fixa:** OpenEMS no commit `ad80a13` (`firmware/openems_link/OPENEMS_COMMIT`), extraído por `git archive`, então edições não commitadas no repo do OpenEMS não entram e o repo dele não é tocado. O script exige `OPENEMS_DIR`; o `check.sh` da E83 continua independente dele.
  - **O que entra:** os 40 fontes de `engine`/`drv`/`app` da passada 1 do `tools/mpc5674_check.sh` (listas do `Makefile` do próprio commit, sem o backend TIM5 `ecu_sched.cpp` e `ckp.cpp`), recompilados com as flags da E83 (`-msdata=none -fno-pic`, mais `-fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit`) e sem define de alvo. Também entram o crt0, a HAL da E83, o eTPU e os stubs.
  - **Link sem `--gc-sections`**, com `--orphan-handling=error`, `--no-undefined` e `-lgcc`: pior caso de tamanho, todo símbolo tem de resolver. Nenhum `.text` foi descartado (o mapa só descarta `.eh_frame`, comentários e grupos COMDAT repetidos). Sem `__cxa_*`, `.fini_array`, `.got` nem `.plt`.
  - **Resultado:** Flash 173.268 B de 2 MB (8%); RAM `.data`+`.bss` 41.616 B de 72 KB livres fora a pilha de 8 KB (56%). 99 mnemônicos distintos, todos da Tabela 3-9 do e200z6; SPRs dentro da lista do `check.sh`.
  - **Seção crítica real:** com `__powerpc__` e sem `EMS_HOST_TEST`, o `hal/critical_section.h` do OpenEMS usa `mfmsr`/`wrteei` (`MSR[EE]`), não um no-op.
  - **Contrato que falta, em quatro grupos (140 símbolos):**
    1. **Já fornecido pela E83:** `millis` (`timebase.c`), `memcpy`/`memset` (`rt.c`) e `__divdi3`/`__udivdi3` (libgcc).
    2. **HAL do chip em stub, 62 funções:** ADC (10), CAN (7), NVM (15), SD (5), PWM `tim4`/`tim12` (4), GPIO auxiliar (4), ETB (5) e EWG (4), flex fuel (2), sistema/cache (6: `system_clock_ok`, `chip_idcode`, `icache_*`). São os drivers da E83 a escrever.
    3. **Contrato do adaptador eTPU, 69 símbolos:** os 67 do agendador/CKP (24 funções `ecu_sched_*`, 11 `ckp_*`, 23 variáveis de diagnóstico do CKP e 9 de `sched_internal`) mais `engine_ticks` e `tim5_ic_set_capture_polarity`. É o próximo trabalho de verdade: ligar CRANK/CAM/FUEL/SPARK do eTPU à interface que o `engine` espera.
    4. **Cola do `main`, 4 variáveis** que o `main_stm32.cpp` define (`g_cycle_schedule_drop_count` e `g_dbg_rev_limit_*`). Hoje vêm do `main` portado e do adaptador (ver "Porte do `main`").
  - **Stubs (`e83_openems_stubs.cpp`):** incluem os headers do OpenEMS que declaram cada símbolo, então o compilador confere tipos de retorno e de variável (a mangling não confere). Cada função chama `e83_trap()`, que reinicia o chip se um stub rodar. Testado uma vez à mão: tirar um stub dá `undefined reference` e trocar um tipo não compila.
  - **Não executável:** o link usa o `main` portado (`firmware/openems_main/main_e83.cpp`, ver "Porte do `main`"); o primeiro stub de HAL que ele alcança reinicia o chip.
  - **A RAM medida não inclui** o estado que o `main` portado e o adaptador eTPU vão acrescentar.
- **Adaptador eTPU do agendador/CKP do OpenEMS (2026-12-21):** `firmware/openems_port/`. Implementa os 69 símbolos do contrato (mais os que o `main` portado vai chamar: `ECU_Hardware_Init`, `ckp_stall_poll`, `ecu_sched_on_stall`, `ckp_set_cmp_ref_half`, `ckp_get_cam_lost_count`). **Compilado e linkado, NÃO executado**; a cola nunca rodou.
  - **Duas camadas.** `etpu_port_math.h` é pura (conversões, estados, decodificação do came), com teste de host (`test_etpu_port_math.cpp`, 93 casos, x86 e `qemu-ppc` big-endian). `etpu_port.cpp` é a cola que lê e escreve o eTPU pela API AN4907.
  - **Teste da cola.** `test_etpu_port_glue.cpp`, 79 casos, compila a cola no PC contra falsos da API eTPU, do INTC e do TB (`hostfake/`). Os falsos imitam o que se lê em `etpu_crank.c`/`etpu_cam.c`: o CRANK acumula o erro e o zera; o CAM sobrescreve e zera. Cobre:
    - sincronismo SEEK → HALF → PRE (came com ruído, com polaridade errada e válido, conferindo o `tcr2_adjustment`) → FULL;
    - fase pelo TCR2;
    - FUEL e SPARK reescritos só quando mudam, com corte por cilindro, HSR ocupado, retardo por cilindro e multi-spark;
    - bordas de came entre leituras;
    - RPM por ciclo;
    - estol com o erro preservado para `ckp_stall_poll`;
    - virabrequim ativo.

    O teste pegou um estouro de 32 bits no piso de partida, que virava ~1235 rpm em vez de 130. Corrigido, com `static_assert`. **Não prova nada sobre o eTPU real.** Os dois testes rodam no `link_openems.sh`.
  - **Constantes compartilhadas.** Base de tempo, roda 60-2, PMS e canais saíram do `etpu_init.c` para `firmware/etpu/e83/etpu_e83_cfg.h`. As instâncias e configurações ficam declaradas em `etpu_e83.h`. O adaptador usa os mesmos valores.
  - **Unidades.** O `ECU_SCHED_CLOCK_HZ` do OpenEMS é fixo em 62,5 MHz (`ecu_sched.h`, não se edita). Por isso dwell e largura de injeção chegam em ticks de 16 ns e vão ao TCR1 (40 MHz) pela razão exata 16/25, saturados em 24 bits. O `engine_ticks()` sai do TB de 80 MHz pela razão exata 25/32. O ângulo usa 0,1° = 5/3 tick de TCR2 (0,06°/tick). `static_assert` em todas as razões.
  - **Ângulo.** TCR2 = ângulo de motor do OpenEMS: 0 = PMS de compressão do cilindro 0. Os PMS do `etpu_init.c` (1-3-4-2, cilindro k = cilindro k-1 do OpenEMS) batem com `kFiringOrder {0,2,3,1}`. O `tcr2_adjustment` do `set_sync` = `trigger_tooth0_engine_deg × 10 + trigger_fine_x10`, mais 360° conforme a volta. Se a calibração do gatilho mudar com o motor sincronizado, o deslocamento entra nos ângulos de saída (`output_shift_x10`), sem novo sincronismo.
  - **Dono único do estado.** `fs_etpu_crank_get_states` e `fs_etpu_cam_get_states` zeram os erros no eTPU. O do CRANK os acumula (`|=`) na struct; o do CAM sobrescreve (`=`) e é tratado no mesmo `refresh()`. Por isso toda leitura passa por um `refresh()` com `MSR[EE] = 0` sobre uma struct persistente, e cada consumidor limpa só o bit que tratou. O `ERR_STALL` é consumido só por `ckp_stall_poll`.
  - **Sincronismo.** IRQ do CRANK na fonte 68 do INTC (canal n = 68 + n, RM Tabela 10-9). Em `PRE_FULL_SYNC`, `decode_cam_log` exige exatamente uma borda na polaridade usada. Sem borda ou com mais de uma, não sincroniza, e o CRANK refaz o log. **Não copiamos o demo AN4908**, que tem `~(x & mask)` (sempre verdadeiro) no teste de fase. O padrão real do came da E83 é **[BANCADA]**; só essa função muda.
  - **Borda do came em FULL_SYNC.** O CRANK zera o log a cada ciclo. Um ciclo novo desde a última leitura aparece de dois jeitos: o `tooth_counter_cycle` volta ou o `log_idx` recua. Com uma borda por ciclo, o `log_idx` fica em 1 quase o tempo todo, e um reset seguido de borda nova entre duas leituras passaria despercebido sem esse critério. Num ciclo novo, o `refresh()` lê primeiro a sobra do ciclo anterior (`[max(anterior, idx), log_count)`) e depois o ciclo atual. Na janela de microssegundos entre a volta do contador e o reset do CAM, uma borda pode ser repetida (mesmo ângulo), mas nenhuma é perdida.
  - **Ângulo depois do estouro do TCR2.** O TCR2 tem 24 bits, não volta a zero em `FULL_SYNC`, e 2^24 não é múltiplo do ciclo (12.000 ticks). Fase e ângulo do came são lidos em relação ao `eng_cycle_tcr2_start` (`tcr2_in_cycle`), como o FUEL e o SPARK; o resto do TCR2 absoluto andava 73° a cada 1.398 ciclos.
  - **Conferência da fase em `FULL_SYNC`.** A volta é decidida uma vez, em `PRE_FULL_SYNC`. Depois, cada borda ativa do came tem de cair na volta de referência (travada no `set_sync`, com a polaridade). Três bordas na outra volta, em ciclos seguidos, na mesma posição e sem borda certa no meio, cortam injeção e ignição, o estado vai para `LOSS_OF_SYNC` e conta como came perdido (vira `CMP_SIGNAL_FAULT`). O corte dura até o stall, sem segundo `set_sync`: saltar o TCR2 com eventos agendados não é seguro. Borda a menos de 12° da falha não decide, e came ausente não conta. Testado no host, não no chip.
  - **Mudanças no motor OpenEMS.** Ficam em `firmware/openems_link/patches/`, aplicadas sobre o commit fixo; havendo patch, o teste de link roda a suíte de host do OpenEMS. O primeiro (M1) reduz o prime numa partida repetida e vem desligado (page0[446] = percentual, [447] = janela em segundos).
  - **CLT em falha (M14, patch 0002).** Em vez de 90 °C fixo, a CLT é estimada: última leitura válida desta energização ou, sem nenhuma, a IAT, até 90 °C, subindo 10 °C por minuto com o motor girando. A estimativa fica só em RAM: um reset com o motor quente recomeça pela IAT e a mistura fica rica por um tempo. **[BANCADA]** a taxa; o ADC da E83 ainda é stub.
  - **Temperaturas antes do primeiro tick lento (corrigido no `main_e83`).** Até o primeiro `sensors_tick_100ms` a CLT e a IAT publicadas eram 0,0 °C. O `openems_init` agora faz uma leitura depois da conversão de ADC do passo 6b. Sem efeito no chip enquanto o ADC for stub; o driver eQADC precisa entregar CLT, IAT e VBATT convertidos antes dela. O `main` do STM32 não mudou.
  - **Pedal no fundo bloqueia o prime (M16, patch 0008).** Vale já nos primeiros dentes, sem rpm. Na E83 só terá efeito quando o prime for ligado.
  - **Transição partida → marcha (M2, patch 0003).** O pulso caía cerca de 40% de um passo para o outro (medido no host). Com page0[448] o pulso de marcha é multiplicado pela razão partida/marcha, levada a 1,0 nesse número de voltas (o modelo de filme X-τ não vê o combustível extra); corte, parada ou volta à partida encerram, e STFT/LTFT esperam. Desligado por padrão. **[BANCADA]** o número de voltas.
  - **Pós-partida por voltas (M3, patch 0004).** Com page0[449] (rotação de referência ÷ 10) a duração da tabela vira voltas, com teto de 4 vezes o tempo; sem rpm (parada ou perda de sincronismo) termina passado o tempo da tabela. Desligado por padrão. **[BANCADA]** a rotação de referência. Os eixos de temperatura da partida e de IAT ficaram de fora.
  - **Sem aprendizado com CLT em falha (M17, patch 0005).** LTFT, LEARN e X-τ param; o STFT continua corrigindo pela lambda e é zerado quando o sensor volta. Desde o patch 0006 (M18), MAP e IAT em falha também bloqueiam. Desde o patch 0007, a média da IAT descarta amostra fora de faixa. Aberto: o aprendizado de detonação segue com MAP em falha.
  - **RPM.** O RPM volta a volta vem do intervalo entre IRQs do CRANK em `FULL_SYNC` (um por ciclo, mesmo dente), medido em `engine_ticks()`. O primeiro intervalo depois da entrada em `FULL_SYNC` é descartado.
  - **Saídas.** FUEL e SPARK são reescritos por cilindro só quando algo muda, a partir do `commit_calibration`, no contexto do laço e nunca no IRQ. HSR ocupado deixa o valor pendente para o próximo commit. O `compensation_time` do FUEL passou a 0. O pulso que chega ao commit já é `(fluxo + tempo_morto × n) / n` por abertura (`fuel_calc.cpp`, `inj_cycle_pw_us`/`inj_pulse_pw_us`), e o backend do STM32 não soma nada antes de armar.
  - **Diferenças em relação ao backend TIM5:**
    - Sem pré-sincronismo: injeção e centelha só em `FULL_SYNC`, então a partida perde as voltas de wasted spark e de injeção simultânea.
    - Corte por cilindro = `generation_disable` do canal; o pulso em curso termina, como o contrato pede.
    - Multi-spark (`mspark_plan`, calculado por cilindro a cada commit):
      - Carga entre faíscas de **pelo menos 3 ms**, piso da E83 decidido pelo usuário em 2026-12-21. O piso do OpenEMS é 2,8 ms a 12 V e cai com a tensão.
      - Pausa de 1° no período de dente atual e limite de 18° ATDC a partir da faísca principal (com o retardo do cilindro), com o span arredondado para cima, como no STM32.
      - A ordem OFF → ON de cada faísca extra foi conferida no microcódigo (`etpuc_spark.c`, `SPARK_ScheduleMultiPulse_NoReturn`).
      - Com 3 ms e 10° de avanço, cabem 2 extras a 600 rpm, 1 a 1000 rpm e nenhuma a 1500 rpm (o teto do OpenEMS).
    - Prime pulse no estilo da MS42, decidido pelo usuário em 2026-12-21 (Funktionsrahmen da MS42, cap. 2, 2.2.1.1.1: primeira injeção no evento de sincronismo, em grupo escolhido pelo nível do came):
      - O OpenEMS continua decidindo a largura (curva de partida + tempo morto, teto `crank_prime_max_pw_us`) e os bloqueios (flood clear, proteções, limitador, teste de saídas). O adaptador decide só quando e em quais injetores.
      - `prime_on_tooth` é chamado de `refresh()`, um por dente novo (diferença do `tooth_counter_gap`). Em SEEK vai com período 0: o OpenEMS só marca atividade e não conta. Com isso o pedido chega `crank_prime_tooth` dentes depois da falha.
      - O pedido só é atendido em `FIRST_HALF_SYNC` ou `PRE_FULL_SYNC`. Em `FULL_SYNC` é recusado, porque o FUEL já injeta e trocar o pad cortaria um pulso agendado.
      - Grupo: os 2 cilindros cuja admissão (PMS − 360°) começa nos próximos 360° (`prime_group_mask`), pela volta que o nível do came indica (IPS do canal CAM, travado no IRQ da falha, em `FIRST_HALF_SYNC`/`PRE_FULL_SYNC`, como a MS42; não no disparo, dentes depois, quando uma borda de meia lua já pode ter invertido o nível). Com `kPrimeCamLevel = kUnknown`, que é o padrão, vão os 4. A máscara de corte vale; a largura é por injetor.
      - Pads do injetor em GPIO durante o pulso: PCR primeiro e GPDO = 1 depois; no fim, GPDO = 0 e depois o PCR volta ao eTPU (o RM diz que o GPDO não vale com o pad em outra função). Exige injetor ativo em nível alto (`FS_ETPU_FUEL_FM0_ACTIVE_HIGH`).
      - O eMIOS 15 em modo MC (sem saída, 1 µs por tick, fonte 66 do INTC, prioridade 13) termina o pulso. O contador só anda com GTBE; o do eTPU, ligado por `e83_etpu_start`, também liga o eMIOS (RM cap. 17, nota do `ETPU_MCR[GTBE]`). GPRE = n divide por n + 1, sobre o clock do sistema (tabela 16-6). `ecu_sched_watchdog_poll` é a retaguarda: fecha 1 ms depois do previsto. Estol e teste de saídas também fecham.
      - O FUEL de um cilindro no prime fica desligado até o pad voltar; volta no commit seguinte.
      - Não portado da MS42: a curva `TIPR_CST` própria, o fator de nova partida, a altitude e o rearme por chave desligada. São calibração e lógica do OpenEMS, que é só leitura.
      - Desligado (`E83_INJ_PADS_VERIFIED = 0`) até a matriz de pinos confirmar os pads: com 0 é no-op contado e nenhum pad é escrito. O teste de host roda com 1.
    - Teste de saídas é no-op contado. Não reinicia o chip, porque vem de comando da UI.
    - Janela do came e skip após silêncio são ignorados (a biblioteca não traz `update_cam_window`).
    - A polaridade do CRANK é fixa no `etpu_init.c`; a do came vale na decodificação.
    - Diagnósticos só do backend de software (fila, osciloscópio, contadores de pino, `gap_diag`) devolvem zero.
    - `g_diag_isr_count` é uma cota inferior das bordas (mudanças vistas pelo laço), com `g_diag_last_*_edge_tick` em `engine_ticks()`.
  - **INTC.** O `crt0.S` (passo 9) já deixa CPR = 0 e o VTBA da tabela antes de qualquer `MSR[EE]`. A fonte 68, com prioridade 12, interrompe.
  - **IRQs mascarados.** CAM e KNOCK têm o CIE ligado no `etpu_init.c`, mas a fonte no INTC fica com prioridade 0 e não interrompe.
  - **[BANCADA] Pendências:**
    - Pads (SIU_PCR) de CRANK/CAM/FUEL/SPARK, que dependem da matriz de pinos; `ecu_sched_outputs_safe_early` fica vazio até lá.
    - Padrão do came. A conferência da fase supõe uma borda ativa por ciclo, a mais de 12° da falha (VVT incluído).
    - Polaridades.
    - Conferir no motor que o `tcr2_adjustment` põe o PMS do cilindro 0 no TCR2 0.
    - As janelas de KNOCK do `etpu_init.c` estão na ordem de ignição (1, 3, 4, 2), e o `g_cyl_retard_x10` é indexado por cilindro. Quem ligar o knock tem de mapear a janela i para o cilindro certo.
    - Ângulos de saída: FUEL em [0°, 720°), como os 380° do `etpu_init.c`; SPARK em (−360°, 360°].
    - Prime: conferir `kInjPad` (provisório: ETPUA[2..5] em PCR116..119, PA = 01; alternativa PCR181..184, PA = 10), o SRC/ODE do PCR e depois ligar `E83_INJ_PADS_VERIFIED`.
    - Prime: medir o came. Só um came de nível (meia lua) permite trocar `kPrimeCamLevel` de `kUnknown` (ou `e83_prime_set_cam_level`, sem recompilar); num came estreito o nível na falha é o mesmo nas duas voltas.
    - Prime: conferir que a matriz de pinos não usa o eMIOS 15. Os drivers futuros do eMIOS têm de manter o GPRE em 1 µs por tick.
    - ~~O port do `main` tem de chamar `ecu_sched_watchdog_poll` do tick de 1 ms~~: feito no `main_e83.cpp` (`e83_tick_hook`).
  - **Tamanho.** Com o adaptador e o prime, o teste de link dá Flash 180.756 B (8%) e RAM 41.928 B (56% dos 72 KB fora a pilha). São 100 mnemônicos, todos do e200z6. Os stubs ficam só com as 62 funções de HAL e as 4 variáveis do `main`.
- **Porte do `main` (2026-12-21):** `firmware/openems_main/main_e83.cpp`, cópia do `src/main_stm32.cpp` do commit fixado, com a mesma ordem de inicialização e os mesmos slots do laço (2/10/20/50/100/500 ms, transporte e ETB a 2 ms). **Compilado e linkado, NÃO executável:** a HAL do chip ainda é stub que reinicia o chip, e o primeiro que o boot alcança é o `etb_driver_pins_safe_early` (passo 1a).
  - **Desvios, marcados com `E83:` no código:**
    - Clock pelo `e83_clock_init` + `e83_flash_biu_init`. Sem lock do FMPLL, segue sem eTPU (`ECU_Hardware_Init` só com o clock bom), com DTC `CLOCK_FAULT` e `millis()` errado (TB no clock do reset). Diferente do STM32, onde o agendador sempre sobe: aqui o adaptador não toca o eTPU sem `e83_etpu_init` OK (`s_etpu_ready`; os `cpba` seriam 0 e o `get_states` escreveria perto do endereço 0). O laço lê SEEK e não escreve saída.
    - `e83_timebase_init` + `e83_irq_enable` no lugar do SysTick e do `cpsie i`.
    - `e83_tick_hook` (1 ms, `MSR[EE] = 0`) chama `ecu_sched_watchdog_poll`, como o `ecu_sched_systick_hook` do STM32.
    - Removidos por não existirem na E83: LED, USB CDC e a espera de 300 ms, `tim5_ic_init`, `out_oc_hw_init`, `nvm_boot_first_op` (errata do STM32), `cs_prof_init`, NVIC, SD e datalog.
    - `iwdg_kick` chama `e83_wdt_kick` (ver "Watchdog do núcleo e identificação do chip" abaixo); a condição de kick pelo slot do ETB ficou como no original.
    - Transporte: UART pela HAL genérica (`hal/uart.h`, driver do eSCI A com os pads desligados) e tuning pelo CAN (`EMS_TUNING_CAN=1`).
  - **No adaptador:** `ecu_sched_set_inj_pw_ticks`, `ecu_sched_set_presync_inj_auto` (guardado; o eTPU não tem pré-sincronismo), `ecu_sched_dwell_watchdog` (vazio: o eTPU limita o dwell), `ecu_sched_inj_watchdog` (retaguarda do prime) e os contadores `g_late_event_count`, `g_calibration_clamp_count` e `g_cycle_schedule_drop_count` (zero).
  - **No `main`:** `system_clock_ok` (real: resultado do `e83_clock_init`), `iwdg_kick`, `g_flash_write_faults` e `g_dbg_rev_limit_*`.
  - **Stubs:** 57 funções de HAL no porte do `main` (50 depois do driver do CAN, 43 depois do da UART). Eram 62; entraram UART (7), `adc_idle_poll`, NVM adaptativa (3), `flex_fuel_init`, `ac_request_init`/`ac_request_poll` e `etb_driver_pins_safe_early`; saíram `system_clock_ok` e `chip_idcode` (agora no `sysinfo.c`) e as 18 de NVM (agora no `nvm_e83.cpp`).
  - **Guarda:** o `link_openems.sh` reprova se o `main_e83.cpp` mencionar `stm32h562` (headers de registrador do STM32 compilariam sem `TARGET_STM32H562`). O `.init_array` continua vazio (o `link_openems.sh` confere; o log da NVM tem construtor `constexpr`); o `crt0.S` já o percorre.
  - **Tamanho:** Flash 200.308 B (9%), RAM 46.208 B (62% dos 72 KB fora a pilha), com a NVM inteira.
- **Watchdog do núcleo e identificação do chip** (item 14, parte 1; compilado e linkado, **não executado no chip**):
  - **Qual watchdog:** o MPC5565 só tem o do núcleo e200z6 (TCR/TSR, CORE 2.9.1–2.9.2). Com `TCR[WRC] = 0b10`, o terceiro estouro sem kick reinicia o chip e liga `SIU_RSR[WDRS]` (RM 4.4.2.3.5). O RCHW continua `0x005A` (`WTE = 0`): quem liga é o `main`, não o BAM.
  - **`firmware/mpc5565/watchdog.{h,c}`:** `e83_wdt_start(N)`, `e83_wdt_set_period(N)` e `e83_wdt_kick()` (TSR ← ENW|WIS). O TCR é lido e regravado com `MSR[EE]` desligado (DIE/ARE do tick ficam), `WIE = 0` (sem IVOR12) e kick antes e depois de trocar o bit observado. Os `_Static_assert` conferem os campos contra a Fig. 2-24/2-25 e os períodos contra a Tabela 2-16.
  - **Janelas:** o reset vem entre 2P e 3P depois do último kick (P = 2^(64−N) ciclos do TB). No boot, N = 36: reset entre 6,7 e 10,1 s, contra os 10 s do IWDG do STM32. Antes do laço, N = 39: reset entre 0,84 e 1,26 s, contra os 0,8 s. Sem o FMPLL o TB conta no clock do reset e as janelas só ficam mais longas.
  - **`main_e83.cpp`:** `e83_reset_cause_capture()` primeiro; `e83_wdt_start(E83_WDT_N_BOOT)` logo depois do `e83_timebase_init()`; `e83_wdt_set_period(E83_WDT_N_RUN)` no ponto onde o STM32 estreita o IWDG.
  - **`firmware/mpc5565/sysinfo.{h,c}`:** `chip_idcode()` devolve o `SIU_MIDR` cru (`0xC3F9_0004`): PARTNUM `0x5565` nos bits 31:16 e a revisão da máscara nos bits 7:0. No STM32 o comando `'i'` manda o `DBGMCU_IDCODE`, com REV_ID nos bits 31:16; uma ferramenta que decodifique REV_ID lê errado na E83. `e83_last_reset` guarda `SIU_RSR` e `TSR[WRS]`, que separa watchdog (`0b10`) de reset do depurador (`WDRS` com `WRS = 0`). Ainda não há comando de protocolo para ler a causa.
  - **Guarda:** o `link_openems.sh` reprova se `e83_tick_isr`, `e83_tick_hook` ou `ecu_sched_watchdog_poll` chamarem o kick (o tick roda com o laço travado), e se `chip_idcode` não vier do `sysinfo.c`. Teste de mutação: um `iwdg_kick()` no `e83_tick_hook` reprova o link.
  - **Bancada:**
    - uma parada no JTAG não congela o TB (a menos que `DBCR0[FT]` esteja ligado): a placa reinicia parada no depurador;
    - um stub que caia em `e83_trap` já reinicia por software; um laço travado passa a reiniciar pelo watchdog;
    - o apagamento de um setor da Flash pode passar de 0,84 s: a NVM tem de dar kick durante o apagamento ou apagar na janela longa do boot.
  - **Pendente:** o watchdog externo do SBC da placa (pulso por GPIO ou SPI, Fase 1.3) continua dependendo da matriz de pinos.
- **NVM: onde fica na Flash** (item 14, parte 2, etapa a: decisão e linker; driver ainda não escrito):
  - **Decisão:** log de registros em dois blocos de 64 KB do espaço baixo, L4 (A, `0x0002_0000`) e L5 (B, `0x0003_0000`), com troca A/B. O código e os vetores foram para o M0 (`0x0004_0000`); em L0 fica só o RCHW com o vetor de reset; L1–L3 (112 KB) ficam livres. Detalhes e fontes em `firmware/mpc5565/nvm_layout.h`.
  - **Por quê:**
    - ciclos: blocos de 16/48/64 KB aguentam 100 mil ciclos, os de 128 KB só 1000 garantidos (DS Tabela 15);
    - RWW: L4 e L5 formam a partição 2. Sem código nas partições 1–2, gravar e apagar não trava a busca (RM 13.4.2.2);
    - tamanho: as páginas de calibração somam ~3,3 KB e o setor adaptativo ~0,7 KB. O layout de 13 setores de 8 KB do STM32 não se aplica: cada gravação vira um registro anexado.
  - **Restrições para o driver:**
    - apagar 64 KB leva 415 ms típico e até 5 s (DS Tabela 14), mais que a janela de 0,84 s do watchdog em marcha: apagamento não bloqueante, ou kick pelo `nvm_burn_service_hook` (que já dá kick);
    - o flush adaptativo do OpenEMS só roda com o motor parado (`main_e83.cpp`);
    - erro de ECC não corrigível numa leitura vira IVOR1/IVOR2 (adendo do RM), hoje reset pelo `e83_trap`. Uma queda de energia no meio de uma gravação levaria a um laço de reset no boot: a leitura da NVM precisa tratar essa exceção;
    - o cabeçalho de bloco não pode ter `0x5A` no byte 1, para o BAM não o tomar por RCHW (ele procura nos seis blocos do espaço baixo).
  - **Conferências:** o linker reprova código abaixo do M0; o `check.sh` compara os símbolos `e83_nvm_block_a/b` com o header e reprova seção carregada entre o RCHW e o M0 (mutação com o código em `0x4000` reprova).
  - **Etapa (b), feita: log de registros** (`firmware/openems_port/nvm_log.{h,cpp}`, camada pura que fala com a Flash por quatro funções `e83_nvm_port_*`):
    - formato: cabeçalho de bloco com geração, commit gravado só depois da cópia, registros {id, tamanho, seq, CRC dos dados, CRC do cabeçalho} com o cabeçalho antes dos dados; vale o bloco com commit e maior geração e, nele, o registro válido de maior seq de cada id;
    - cada programação é conferida por leitura; uma falha gasta o espaço e fecha o bloco (nada é programado por cima);
    - um cabeçalho ruim fecha o bloco, mas a varredura continua procurando cabeçalhos válidos, para não perder os registros bons que vêm depois;
    - leitura de prefixo (o OpenEMS lê só a versão de layout da página 0 em `ui_protocol_pages.cpp`);
    - compactação não bloqueante (`service(allow_erase)`): apagamento por polls, cópia de um registro por chamada; `allow_erase = false` não começa apagamento, mas deixa terminar um que já começou;
    - teste de host (`test_nvm_log.cpp`, no `link_openems.sh`, x86 completo e qemu-ppc por amostra): Flash falsa que impõe as regras do MPC5565 (doubleword apagado, página de 32 B, sem leitura nem programa durante o apagamento, doubleword rasgado lê com erro); queda de energia em cada uma das 3112 operações do roteiro, com três padrões de rasgo (4002 religamentos); falha transitória de programa e apagamento, inclusive silenciosa (responde OK com dado errado); cabeçalho estragado depois; `allow_erase`. Nove mutações do log: oito reprovam, e a que passa é equivalente (parar a compactação quando o commit falha: o próximo NoSpace pede de novo).
    - `nvm_log.o` já compila com as flags do alvo, mas ainda não entra no link (a auditoria de mnemônicos do e200z6 só o cobre na etapa d).
  - **Para a etapa (c):** a leitura protegida tem de rodar com MSR[EE]=1. Com EE=0 o erro de ECC vira IVOR1, que no e200z6 é impreciso (CSRR0 "best effort"); com EE=1 vira IVOR2, preciso (SRR0 = o load, ESR[XTE]). O tratador só retoma se SRR0 estiver na rotina de leitura da NVM. Que ler um doubleword apagado dá 0xFF sem erro de ECC não está escrito no RM: confirmar na bancada.
  - **Etapa (c), feita: driver da Flash** (`firmware/mpc5565/flash_nvm.{h,c}` mais o `e83_dsi_isr` e o `e83_nvm_safe_copy` no `crt0.S`):
    - programa síncrono de até 4 doublewords (limite de 20 ms, aborta com EHV = 0); apagamento começado em `erase_start` e terminado nos polls (limite de 6 s), sem bloquear o laço;
    - cada operação destrava só L4/L5 (LMLR e SLMLR, com as senhas), desliga o prefetch da BIU antes de começar (RM 13.4.1.10) e restaura os dois no fim; msync entre as escritas de controle (Bridge A, guarded) e as do array;
    - gravar e apagar só depois de `e83_nvm_flash_init(1)`, com o PLL travado (errata e605: nada abaixo de 25 MHz);
    - leitura protegida: com MSR[EE] = 1, o erro de ECC vira DSI preciso; o `e83_dsi_isr` só retoma se SRR0 for o `lwz` da cópia (usa SPRG0–2) e manda o resto para o `e83_trap`. O `check.sh` confere o desvio do IVOR2, a comparação com o endereço do `lwz` e a queda no trap (as duas mutações reprovam);
    - o LMSR não é zerado depois do apagamento: o RM não diz se ele volta a ser gravável depois do interlock, e cada apagamento o grava de novo dentro da janela;
    - teste de host (`test_flash_nvm.cpp`, no `link_openems.sh`): modelo do módulo de Flash que impõe a ordem do RM (PGM/ERS só parado, interlock, LMSR antes do interlock, EHV com prefetch desligado e bloco destravado, PGM/ERS limpos só com DONE = 1, aborto que leva alguns polls, escrita do MCR sem tocar nos w1c, leitura com EE = 1 e nunca com operação em curso), mais o log de ponta a ponta sobre o driver com os blocos de 64 KB. Das onze mutações do driver, todas reprovam. O modelo vem da mesma leitura do RM que o driver: um erro de leitura do RM passaria pelos dois;
    - o driver e o `nvm_log` entram no link do OpenEMS e na auditoria do e200z6. A imagem de referência do `check.sh` (bring-up) só referencia as funções: não grava nem apaga a Flash.
  - **Bancada, nesta ordem** (também no `flash_nvm.h`): (1) primeiro um programa, nunca um apagamento: um doubleword em `0x0002_0000` e a leitura de volta (se a ordem dos bits de LLOCK/LSEL estivesse invertida, L4 continuaria travado e o resultado seria PEG = 0, sem dano); (2) ler um bloco recém-apagado: 0xFF sem erro de ECC; (3) doubleword rasgado sem tirar a energia (programa abortado com EHV = 0 antes de DONE): `ecc_faults` sobe e a placa não reinicia; (4) tempo do laço durante um apagamento, com o prefetch desligado.
  - **Etapa (d), feita: contrato de NVM do OpenEMS** (`firmware/openems_port/nvm_e83.cpp`, no lugar das 18 funções em stub e do `hal/stm32h562/flash.cpp`):
    - mesma semântica do STM32 para quem chama: shadows e flags de sujo dos mapas adaptativos, flush da imagem do "setor 0" (mesmo layout: LTF3 + CRC, EtbCalRecord, NvmDtcRecord) com limite de 60 s e pedido imediato, páginas de calibração 0..10 gravadas na hora;
    - ids do log: 0 = imagem adaptativa (704 B), 1..11 = páginas 0..10; reserva de 8 KB (um jogo inteiro de páginas, ~3,3 KB, mais a imagem e os cabeçalhos);
    - a compactação roda pelo caminho de flush do `main`, sem mudar o laço: `nvm_adaptive_maps_dirty()` também responde true quando o log pede serviço, `nvm_adaptive_flush_active()` é a compactação em curso, e o flush chama `service(true)`. Como o `main` só chama o flush com o motor parado ou com uma compactação em curso, um apagamento novo nunca começa com o motor girando; um já começado termina;
    - gravar calibração durante a compactação falha sem desligar o ETB (o chamador tenta de novo, como no STM32 durante o flush do setor 0); fora dela, desliga o ETB (mola de limp-home) durante a gravação síncrona, como o STM32;
    - `nvm_boot_first_op` não roda (`ran = 0`): é da errata ES0565 do STM32;
    - `main_e83.cpp` chama `e83_nvm_flash_init(g_clock_ok)` logo depois do `e83_flash_biu_init()`. Na Flash virgem, a primeira operação é o cabeçalho do bloco A em `0x0002_0000`, um programa (o item 1 da bancada);
    - teste de host (`test_nvm_e83.cpp`, no `link_openems.sh`) sobre o log e uma Flash falsa, com o trecho de flush do laço do `main`: religar devolve os mapas, ETB e DTC; motor girando não grava; limite de 60 s e pedido imediato; os 11 tamanhos de página do OpenEMS e o prefixo da página 0; gravações de calibração com o motor girando até abaixo da reserva, sem apagamento, e a compactação quando o motor para, sem perda; compactação que termina com o motor girando. Das cinco mutações da cola, todas reprovam.
  - **Portão do apagamento** `E83_NVM_ERASE_VERIFIED` (padrão 0, como o `E83_INJ_PADS_VERIFIED` do prime): sem ele, `e83_nvm_port_erase_start` só devolve falso (o `link_openems.sh` confere que o corpo é `return false`). Motivo: sem o portão, o próprio firmware apagaria no primeiro boot se L4/L5 tivessem conteúdo da GM (compactação para formatar), e com o mapeamento de LSEL invertido o bloco "B" seria L0, que guarda o RCHW. Com o portão desligado e L4/L5 com conteúdo, a NVM cai nos defaults (nada carrega, nada grava). Liga-se depois dos itens 1–2 da bancada. O procedimento de gravação do firmware deve apagar L4/L5; se não apagar, o primeiro boot com o portão ligado apaga (com o motor parado).
  - **Relé do pós-funcionamento:** o `power_latch.cpp` do OpenEMS segura o relé principal depois da chave enquanto `nvm_adaptive_maps_dirty()` for true (até a carência de máx. + 60 s) e nunca solta com `nvm_adaptive_flush_active()`. Por isso o "sujo" só anuncia trabalho possível: compactação só conta se puder rodar (portão ligado, PLL travado, menos de 3 falhas de apagamento desde o boot), e se o log recusa a imagem sem como compactar, o flush desiste e o sujo deixa de ser anunciado até a próxima mudança. O teste de host cobre o caso (L4/L5 com conteúdo estranho e portão desligado) e três mutações dessa lógica reprovam.
  - **Restrição:** a leitura da NVM liga MSR[EE]. Nada de `nvm_load_*` em seção crítica ou ISR (hoje só o boot e o laço chamam).
- **CAN (item 14, parte 3; compilado, linkado e testado no host, não executado no chip):** `firmware/openems_port/can_e83.{h,cpp}` implementa o `hal/can.h` no FlexCAN A (RM cap. 21).
  - CAN 2.0B clássico, 500 kbps do clock do sistema (80 MHz, PRESDIV 9, 16 tq, amostra em 75%). Sem o FMPLL travado (`e83_can_clock_ok(0)`) o módulo não é tocado.
  - **Portão dos pads** `E83_CAN_PADS_VERIFIED` (padrão 0): sem ele o driver não escreve registrador nenhum. FlexCAN A usa PCR83/84; que o transceptor da placa esteja ali é suposição até a continuidade. FlexCAN B: trocar `E83_CAN_BASE` e os PCR (85/86; a Tabela 6-44 do RM chama o PCR86 de CNTXB: conferir). O C é recusado (errata e1964).
  - O FlexCAN2 não tem FIFO: fila de 32 MBs (`MCR[MBFEN]`, máscara zero), polling. Um MB FULL fica livre assim que o C/S é lido e destravado (RM 21.4.3.2, nota 1), então o lote inteiro é lido para RAM e ordenado pelo time stamp (até 131 ms sem drenar). Só ID padrão de dados chega. Um MB de TX. Bus-off só volta pelo `can0_recover()`.
  - Errata e2424: o `CLK_SRC` é trocado com HALT ligado e FRZACK conferido.
  - Limites: perda no SMB com MB travado não tem indicação no chip (RM 21.4.4.3); só `OVERRUN` é contado.
  - Teste de host (`test_can_e83.cpp`, no `link_openems.sh`) contra um modelo do módulo; as mutações do driver reprovam. O modelo vem da mesma leitura do RM.
  - **Bancada:** confirmar o transceptor nos pads, compilar com `-DE83_CAN_PADS_VERIFIED=1`, ver o bit time no osciloscópio e então trocar quadros. Stubs: 50.
- **Teto do dwell no SPARK (lacuna A1 de `docs/comparacao_openems_ms42.md`), feito:** o SPARK trata `dwell_time_max` como tempo-limite: ao atingi-lo, a faísca principal sai antes do `end_angle` (AN4907, erro `MAX_DWELL_APPLIED`). O valor fixo de 5 ms do `etpu_init.c` adiantava a faísca da partida com bateria baixa (6,3 ms pedidos pelo OpenEMS a 9 V). Agora o adaptador recalcula o teto a cada commit com `dwell_max_tcr1`: 1,4 × o pedido (o fator do watchdog de dwell do `ecu_sched.cpp`), com folga mínima de 2 ms para desaceleração dentro do dwell e limite absoluto de 9 ms (decisão do projeto; um `static_assert` garante que fica acima dos 8 ms de `kMaxDwellTimeMs`, o maior dwell que o OpenEMS pede). Mudar o dwell já reaplica a configuração (`sa.time`). Testes de matemática e de cola; quatro mutações reprovam.
