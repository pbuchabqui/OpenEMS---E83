# Pesquisa externa — família MPC55xx / E83 (log, 2026-12-28)

Busca na web para fechar lacunas do roteiro de bancada. **Nada testado em chip.**
A maior parte do que se procurava já estava em [`bancada.md`](bancada.md); este log
só registra o que a busca **confirmou contra fonte primária** e o que é **novo**.
Onde este log e o `bancada.md` divergirem, o `bancada.md` é a decisão de trabalho.

## 1. Confirmações contra fonte primária (NXP)

- **SRAM da E83 = 80 KB; E78 = 128 KB.** Datasheets NXP: MPC5565 e MPC5567 têm
  80 KB de SRAM e 2 MB de Flash; o MPC5566 (E78/E39) tem 128 KB de SRAM e 3 MB de
  Flash. Isso **confirma** a conta do `E83_LOAD_ADDR`: `0x40014000` é o fim exclusivo
  dos 80 KB da E83 (`0x40000000`+0x14000), mas é meio da SRAM no E78 — por isso
  o endereço de carga do E78 não serve como padrão na E83.
  Fonte: MPC5565FS / MPC5566FS / MPC5567FS (nxp.com, fact sheets).

- **Protocolo BAM (CAN), confirmado pela nota NXP AN4674** ("Qorivva Boot Assist
  Module Application", Rev 1, 06/2013), que é a fonte NXP do que o `bam_load.py` faz.
  O eco é **byte a byte** (ESCI) ou **mensagem a mensagem** (CAN); o host confere o
  eco antes de mandar o próximo. IDs CAN padrão (frame standard):
  | ID host→BAM | ID BAM→host (eco) | conteúdo |
  |---|---|---|
  | `0x11` | `0x01` | senha (8 bytes) |
  | `0x12` | `0x02` | endereço de início (32 bits) + tamanho (32 bits) |
  | `0x13` | `0x03` | dados (blocos de 8 bytes) |
  | `0x00` | (sem eco) | sincronização, só no autobaud |
  - **Bit VLE:** é o **MSB do campo Data Size**. MSB=1 → imagem VLE; MSB=0 → BookE.
    Casa com a errata e224 e com a nossa imagem BookE (VLE=0).
  - Senha: 8 bytes, comparada com a senha da **shadow flash** (de fábrica) ou com a
    **pública embutida no BAM** (`0xFEEDFACECAFEBEEF`), conforme o bit de fonte da
    senha. Confirma o `bancada.md` §caminho B.

- **Pinos de boot (confirmação parcial).** AN NXP: `PLLCFG[0:1]` e `BOOTCFG[0:1]` são
  travados internamente 4 clocks antes de `RSTOUT` subir, **se `RSTCFG` estiver
  asserido**; sem isso, boot interno é o padrão. `BOOTCFG = 0b01` seleciona boot
  serial FlexCAN/eSCI. Se boot interno/externo for escolhido mas não houver RCHW
  válido, cai em download serial. Casa com `bancada.md` (RSTCFG=0, BOOTCFG[1]=1,
  PLLCFG[1]=0) e com a errata e2279 (segurar RXD_A da eSCI A alto no boot por CAN).

## 2. Novo — manual Dimsport da E83 (via ecutools.vn)

"DELCO E83 IROM MPC5565 BAM GM" (DIMSPORT New Trasdata, plugin 1729). Pontos novos:

- A E83 é tratada como **IROM (ROM interna) por BAM** — mesma via de bancada que
  presumimos. Conexão **direta na placa** pelo cabo F32GN037C/D:
  `+12V` (vermelho), `GND` (preto), `CAN-L` (verde), `CAN-H` (branco),
  **`BOOT` (cinza)**, **`CNF1` (azul)**. "Ligar BOOT e CNF1 aos fios cinza e azul."
  → `CNF1` é um pino de config de boot (BOOTCFG). Confirma, por outra fonte comercial,
  os pinos que o `bancada.md` já cita de terceiros (RSTCFG/PLLCFG1/BOOTCFG1 + 200 Ω).
- **Importante:** a ferramenta exige uma **senha obtida antes por uma operação "ID"**
  (campo "System type"/"Unique identification number" do arquivo gerado). Ou seja: a
  Flash da E83 **é censurada com senha de fábrica da GM**, e ferramentas comerciais
  **recuperam essa senha por unidade** (operação de ID), não por força bruta nem pela
  pública. Isso refina o §caminho B do `bancada.md`: o caso "senha recusada" não é
  necessariamente beco sem saída comercial — há um caminho de ID que lê/deriva a
  senha por ECU; **como ele funciona não está no manual** (só o resultado). Para a
  nossa placa viva, a sequência honesta segue a do `bancada.md`.

## 3. Novo — tabela família GM → MCU (I/O Terminal)

Referência cruzada de ferramenta comercial (ioterminal.com), útil para orientação.
Todas listadas como "FLASH R/W, CAN (OBD) / BOOTPIN RECOVERY" salvo nota:

| ECU | MCU | ECU | MCU |
|---|---|---|---|
| E83 | **MPC5565** | E92 | MPC5674 |
| E87 | MPC5565 | E98 | MPC5674 |
| E78 | MPC5566 | E80 | MPC5676 |
| E39 | MPC5566 | E82 | MPC5676 |
| E39A | MPC5566 | E84 (Bosch) | MPC5676 |

(ECUs antigas com Flash externa, fora da família e200/BAM: E37 M58BW016, E38
AM29BDD160, E67 S29CD016 — só CAN/OBD, sem bootpin.)
Leitura: a E83 está no **mesmo regime de bancada** que E78/E92 (BAM + bootpin + CAN),
e a via Flash-R/W-por-CAN(OBD) que estamos implementando (`obd_backup.py`) é a mesma
que o mercado usa nessas ECUs. A E83 **não aparece** nos repositórios de comunidade
(FL0WL0W/WiCAN issue #9 é só um placeholder "MPC5565", sem dados): os buracos
(expõe o carregador? seed/key? `E83_LOAD_ADDR`?) só fecham na placa física.

## 4. Para o projeto gpec2a_re (E92/GPEC2A = MPC5674F)

Colhido de passagem; detalhe em [`../../gpec2a_re/docs/`](../../gpec2a_re/) se for usado lá:
- Censura do MPC5674F: **palavra de controle em `0x00FFFDE0`** (padrão
  `0x55AA55AA 0x55AA55AA` = não censurado); **senha de 8 bytes em `0xFFFDD8`–`0xFFFDDF`**.
- A senha de serial boot destrava **só em serial/external boot, não por JTAG** (vários
  relatos NXP/PEmicro em MPC55xx).
- **Aviso duro:** chip censurado **sem** código de recovery pré-gravado na Flash
  interna é **irrecuperável** sem trocar o chip (AN3787 + fórum NXP). Vale para
  qualquer escrita em shadow block na família.
- E92/GPEC2A em projetos GPL de terceiros: kernel em RAM carregado em `0x40010000`.

## 5. Esclarecimento de nomenclatura (SPC/MPC)

- **spc55xx** = rebadge NXP legado da linha **MPC55xx** (ex.: SPC5553 = MPC5553,
  SPC5514 = e200z0/z1). Mesma família da E83/E78.
- **ST SPC56/SPC58** é a linha de desenvolvimento conjunto Freescale+ST (Power
  Architecture e200 com VLE). SPC563M = e200z335 (powertrain, VLE); a classe SPC564A
  é da geração do MPC5674F. Não misturar datasheets/erratas das duas marcas.

## 6. Pinos reais do boot serial (MPC5565RM Rev 1.0, lido local)

Resolve os nomes "BOOT"/"CNF1" da Dimsport em sinais do MPC5565. Ball = (416 BGA / 324 BGA).

Modo de boot (Tabela 6-138): `BOOTCFG=0b00` flash interna · **`0b01` FlexCAN/eSCI (serial/BAM)** ·
`0b10`/`0b11` memória externa. O `BOOTCFG` só é amostrado se `RSTCFG` estiver **asserido** no reset.

| Sinal (mux) | GPIO | Ball 416/324 | Estado em repouso | Para boot serial |
|---|---|---|---|---|
| `RSTCFG` | GPIO210 | **P22 / Y28** | pull-up fraco → **negado** | **forçar BAIXO** (habilita amostragem de BOOTCFG/PLLCFG) |
| `BOOTCFG[0]`/IRQ2 | GPIO211 | U21 / AB26 | pull-down → 0 | deixar 0 |
| `BOOTCFG[1]`/IRQ3 | GPIO212 | **T20 / AB24** | pull-down → 0 | **forçar ALTO** → BOOTCFG=0b01 |
| `PLLCFG[1]`/IRQ5/SOUTD | GPIO209 | U20 / AA26 | pull-up | ref. a cristal: fica por conta da placa |
| `CNTXA`/TXDA | GPIO83 | Y17 / AF22 | — (VDDEH4) | CAN-H/L via transceptor (FlexCAN A) |
| `CNRXA`/RXDA | GPIO84 | AA18 / AG22 | — (VDDEH4) | idem; e2279: segurar RXD da eSCI A alto |
| `RESET` / `RSTOUT` | — | R22/AA27 · P21/W26 | — | reset de entrada / saída |

**Mapa Dimsport → MPC5565 (inferência forte, a confirmar com multímetro na placa):**
- **`CNF1` (fio azul) = `RSTCFG` (GPIO210, P22/Y28)** — "config enable": puxa baixo para o chip amostrar BOOTCFG.
- **`BOOT` (fio cinza) = `BOOTCFG[1]` (GPIO212, T20/AB24)** — puxa alto → `BOOTCFG=0b01` = boot serial.
- Só dois fios de config porque os **resistores da própria placa GM** já fixam `BOOTCFG[0]=0` e o `PLLCFG`
  (cristal presente). Em repouso o chip parte em flash interna; os dois fios o desviam para o BAM por CAN.
- CAN-H/CAN-L vão ao transceptor ligado em `CNTXA`/`CNRXA` (GPIO83/84). +12V/GND alimentam a placa.

Isso **confirma e dá número de ball** à pista de terceiros já citada em `bancada.md` (RSTCFG/BOOTCFG1/PLLCFG1
+ 200 Ω): o resistor de 200 Ω da Dimsport é série/pull no fio de boot, não um pino à parte.

## 7. Operação "ID" da Dimsport (como a senha é obtida)

A busca esclareceu o fluxo comercial (manual Dimsport E83/E78 + patente do esquema de senha GM):
- A ferramenta roda uma **operação de ID** que **lê um identificador da unidade** e o grava no campo
  "System type" (Trasdata) / "Unique identification number" (Genius) do arquivo de texto gerado.
- A senha de 64 bits **não é calculada no chip nem derivada do ID por fórmula pública**: o esquema GM é
  "o fabricante mantém a lista de todas as senhas em uso e os números de identificação correspondentes"
  (patente US5606315). Ou seja, a Dimsport **consulta um banco de senhas por unidade no backend dela**,
  casando o ID lido → senha de fábrica daquela ECU. O "como" (de onde vem a lista) não está no manual.
- **Consequência para nós:** não dá para reproduzir o caminho "ID" sem o banco da Dimsport. Permanecem
  viáveis só os caminhos que **não dependem da senha de fábrica**: (a) senha **pública** pelo BAM se a
  unidade estiver não censurada (`0x00FF_FDE2 = 0x55AA`); (b) o **leitor próprio na SRAM pelo carregador
  GMLAN de fábrica**, que lê a Flash pelo núcleo e **contorna a censura** (nosso `obd_backup.py`), se a E83
  expuser esse carregador. A operação "ID" não abre atalho novo para nós — reforça o plano do `bancada.md`.

## 8. Paralelo E78/E39 (MPC5566) — a irmã mais documentada

Levantado para comparar com a E83. Fontes: datasheet MPC5566 (NXP), kernel GPL
`FL0WL0W/KernelMPC5566` (lido local, não copiado), pôster de memória MPC55xx.

| | **E83 (MPC5565)** | **E78 / E39·E39A (MPC5566)** |
|---|---|---|
| Encapsulamento | 324 PBGA (pôster NXP) | **416 PBGA** |
| SRAM | **80 KB** (`0x40000000`–`0x4001_3FFF`) | **128 KB** (`0x40000000`–`0x4001_FFFF`) |
| Flash | 2 MB | **3 MB** |
| Sinais de boot | `RSTCFG`=GPIO210, `BOOTCFG[0:1]`=GPIO211:212, `PLLCFG[0:1]`=GPIO208:209 | **idênticos** (mesmos GPIO; família pino/código compatível) |
| Boot serial | `BOOTCFG=0b01` (Tab. 6-138) | igual |
| Endereço do kernel na RAM | **desconhecido** (`E83_LOAD_ADDR`; `0x40014000` seria o fim da SRAM, inválido) | **E78 entra em `0x40014000`** (região de código 48 K até `0x4002_0000`); **E39/E39A entram em `0x40008000`** (44 K) |
| CAN-A nos pads | CNTXA/CNRXA = GPIO83/84 = **PCR83/84** (era suposição) | kernel do E78 **restaura SIU PCR83/PCR84** antes de iniciar o FlexCAN |
| Status na comunidade | ausente (sem dados) | kernel GPL pronto, lê/apaga/grava Flash por UDS sobre o carregador de fábrica |

**O que o paralelo fixa para a E83:**
1. **Pinos de boot: mesmos sinais/GPIO.** O procedimento de bancada da E83
   (RSTCFG baixo + BOOTCFG[1] alto + CAN-A) é o mesmo do E78; muda só o **ball**
   (E78 é 416 PBGA — tirar o ball exato do ball-map do datasheet MPC5566, §pinout;
   o diagrama é figura, não extrai como tabela). Os GPIO conferem.
2. **CAN em PCR83/PCR84 confirmado por segunda fonte.** O kernel do E78 religa
   explicitamente SIU PCR83/PCR84 antes do FlexCAN (o carregador de fábrica devolve
   esses pinos a GPIO). Isso corrobora, além do RM do 5565, a suposição que estava
   em `openems_port/can_e83.cpp` (transceptor em PCR83/84). Continua a confirmar na
   placa, mas agora com duas fontes concordando.
3. **Endereço de carga: NÃO herdar do E78.** `0x40014000` é válido no E78 (128 KB de
   SRAM, sobra até `0x40020000`) mas é o **fim exclusivo** dos 80 KB da E83 — por isso
   `E83_LOAD_ADDR` é obrigatório e validado (`check_load`/linker com `#error`), nunca
   fixo. O E39/E39A, também 128 KB, usa `0x40008000` — mais uma prova de que o endereço
   é por ECU, não por família.
4. **Detalhe de init do kernel do E78** (aplicável ao nosso leitor OBD): ele preserva a
   SRAM fora das faixas que possui e **assume o mapeamento cache-inhibited que o BAM
   deixou**; não transfere heap/stack/BSS zerados. Pista para o `E83_LOAD_ADDR` e para
   não desmontar a máquina do carregador (ver risco do SBC em `bancada.md`).

## Fontes
- NXP fact sheets MPC5565/MPC5566/MPC5567; datasheet MPC5565.
- NXP AN4674 "Qorivva Boot Assist Module Application" (Rev 1, 06/2013).
- NXP AN3787 "Preventing Device Lockout via Censorship on MPC55xx/MPC563x"; fóruns NXP/PEmicro sobre uncensor do MPC5674F.
- DIMSPORT "DELCO E83 IROM MPC5565 BAM GM" (via ecutools.vn).
- ioterminal.com (tabela família→MCU).
- github.com/FL0WL0W/WiCAN-ECU-Flasher issue #9 (placeholder E83).
- Errata MPC5565ACE REVA (já em [`errata_mpc5565.md`](errata_mpc5565.md)).
