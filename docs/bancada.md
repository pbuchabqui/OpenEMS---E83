# Roteiro de bancada (E83)

Ordem de trabalho para quando houver uma placa. **Nada daqui foi executado.** O roteiro só ordena e aponta: as decisões e os números estão no [plano](../public/assets/aistudio/planejamento_baremetal_mpc5565_e83_v2_8ca42f3e.md), nas [erratas](errata_mpc5565.md) e nos cabeçalhos citados. Onde não há fonte para um limite, está escrito **a definir**.

Este repositório é público: o backup da GM, a senha, o VIN e dados de imobilizador não entram no git.

## O que falta no código antes de começar

| Falta | Trava |
|---|---|
| **Exercitar na placa a gravação e o apagamento do `bam_flasher.c`.** A tabela de blocos e os bits de trava vêm do RM (13.3.2), nunca foram usados num chip | etapa 2.4 |
| **Serviço do watchdog externo (SBC).** Há só o gancho vazio `e83_sbc_service` (`mpc5565/bancada_main.c`): a placa pode reiniciar em ciclo (plano, 1.3) | etapa 3 |
| **NVM na imagem de bancada** | etapa 5 |
| **Pads de CRANK, CAM e SPARK.** `ECU_Hardware_Init` não os configura. `E83_PINOUT_CONFIRMADO` só cala um aviso, não configura pino | etapas 7 e 8 |
| **Drivers de ETB, wastegate, GPIO, PWM e relés** (hoje HAL inerte) e o SPI dos drivers inteligentes, se a placa os usar | etapa 8 |
| **Janela e amostragem de detonação** (`knock_window_open` não tem quem chame) | etapa 9 |

## Regras que valem o tempo todo

- **Cargas desconectadas** até a etapa que as libera: borboleta, bomba de combustível, relés, **bicos e bobinas**. A HAL inerte não coloca pino nenhum em estado seguro, e pela errata e1528 saídas podem ir a nível alto enquanto a alimentação sobe.
- **Nenhum apagamento, por nenhuma ferramenta, antes do backup** (etapa 2).
- **Nunca apagar o *shadow block*.** Se for inevitável, leia antes o plano, 1.1: apagado, o chip fica censurado.
- Abaixo de 25 MHz não se grava nem apaga a Flash (errata e605): um carregador via BAM sobe o PLL antes.
- Depurando por JTAG: monte com `-DE83_TRAP_HANG`. Parar no depurador não para o watchdog do núcleo, e a placa reinicia (`mpc5565/watchdog.h`).

## 0. Preparação

Fonte com limite de corrente (valor **a definir** pela medição do consumo com o módulo original), osciloscópio, adaptador CAN, adaptador serial de 3,3 V, depurador com o conector de 14 pinos (plano, 1.2), gerador de roda 60-2 com came.

## 1. Medir sem gravar nada, com o firmware da GM ainda no chip

Depois de apagar, essa referência some.

- **Cristal:** frequência. O `clock.h` aceita 8, 10, 16 e 20 MHz. Outro valor: **parar** e rever o `clock.h`. Acima de 16 MHz, rever também a nota de primeira gravação nas erratas.
- **SBC:** qual CI, que sinal ele espera (pino ou quadro SPI), período e prazo depois da energização.
- **Energização:** o que os pinos de bico, bobina e relé fazem enquanto a alimentação sobe.
- **Comunicação:** em que pinos estão a CAN (o código supõe `CNTXA`/`CNRXA`, PCR 83 e 84) e a serial (supõe PCR 89 e 90); resistores de `RSTOUT`, `RSTCFG` e `PLLCFG` (errata, seção 1).
- **Matriz de continuidade** (plano, 1.4), sem energia: CKP até `eTPUA[0]` (obrigatório), came, bicos, bobinas, KNOCK em `eTPUA[26..31]`, sensores até os canais AN, eMIOS 15 livre, chips de SPI.

Passa se todo item acima tiver valor anotado. Se o CKP não chegar a `eTPUA[0]`, **parar**: não há modo de ângulo em hardware.

**Medida no carro, exigida antes da etapa 7** (o gerador só reproduz o que se programar nele): os sinais reais de CKP (confirmar a 60-2) e de came no ciclo de 720°. O decodificador exige **exatamente uma borda ativa de came por ciclo**; anotar também o nível do came na falha do CKP nas duas voltas.

## 2. Censura e backup

Plano, 1.1. **Esta etapa é empírica: só dá para saber em qual dos três estados de censura o chip está testando na própria placa.** Não presumir nenhum dos dois caminhos aberto antes de chegar lá.

> **Não existe como verificar sem tentar conectar.** Confirmado pela própria Lauterbach (fabricante de depuradores para essa família de chip, nota de suporte pública): a implementação de depuração do MPC5XXX não expõe um estado de censura por fora — quando censurado, o depurador só fica travado, sem distinguir isso de cabo errado ou defeito. Nenhum serviço de diagnóstico CAN/UDS expõe esse bit (ele vive só no *shadow block*, lido pelo núcleo no boot). Testar a leitura **é** o próprio teste, e os pinos de JTAG ficam na placa interna, não no conector do chicote — então verificar exige o mesmo acesso físico que abrir o módulo.
>
> Único jeito de reduzir a incerteza **antes** de abrir, sem garantia: ler a *Calibration ID*/CVN pelo OBD normal (não abre nada) e comparar com relatos de terceiros sobre a mesma versão/ano. Relatos de fórum (não verificados por nós, 2015–2017) indicam que **a censura varia entre unidades/anos da E83** — tem relato de JTAG aberto (leitura confirmada com ferramenta PE Micro) e relato de JTAG fechado na mesma família. Um documento de terceiros (não lido por completo, só a referência) cita `RSTCFG`, `PLLCFG1`, `BOOTCFG1` e um resistor de 200 Ω para a E83 num procedimento de "recuperação de boot pin" — pista a confirmar na placa real, não um valor adotado aqui.

### 2.1 Caminho A — JTAG direto

> **Qual depurador comprar, se chegar a precisar (pesquisa de 2026-12-26, nada testado):** o núcleo é e200z6 Power Architecture. A opção mais segura é o **P&E Micro Multilink Universal/FX** (~US$ 200-400): é o que a própria NXP e a Lauterbach citam como testado nessa família de chip. Um projeto aberto chamado "Flashy" (MIT, duas placas Adafruit baratas) cita a E83 numa tabela de referência, mas **não é ferramenta de JTAG** — é um leitor CAN/OBD-II, e a própria evidência que ele dá pra JTAG na E83 é só "citado no arquivo de configuração de uma ferramenta comercial de terceiro chamada USBJTAG", sem teste ao vivo próprio; não confirma nada sobre JTAG funcionar ou não na E83. Outras opções levantadas: Lauterbach LA-3736 (profissional, custa muito mais, provavelmente fora de linha pra esse chip específico); Macraigor usbWiggler (relato de comunidade de 2009 dizendo que funcionava bem nessa família, mas o fabricante foi descontinuado há anos, sem garantia de achar/suportar hoje); clones genéricos de JTAG tipo J-Link/Olimex (mais baratos, US$ 50-150, mas sem garantia de suporte ao e200z6 — checar compatibilidade antes de comprar). Nenhuma dessas opções foi comprada ou testada; decidir só depois do teste do caminho B (BAM, gratuito) na bancada.
>
> **Opção mais barata, com ressalva: "u-Link NT" (antigo "USBJTAG NT"), `usbjtag.com`.** Probe comercial chinês, usado pela comunidade de reflash de ECUs GM (pcmhacking.net), faz JTAG de verdade (não só BDM) em várias ECUs irmãs da E83 — a própria página do produto lista `E38 (MPC561), E67, E40, E39, E39A, E78, T87A, E80, E92, MPC5675K`. **A E83 (MPC5565) não aparece nessa lista**, apesar do fabricante cobrir quase toda a família MPC da GM — o que reforça (sem confirmar) a dúvida já registrada acima sobre o BAM, e é motivo a mais pra testar com cautela. Preço não encontrado no site (provável US$ 100-300 pelo nicho, não confirmado). Se for cogitar essa opção, vale perguntar direto ao fabricante (fórum `usbjtag.com/phpbb3`) se dá pra adicionar suporte à E83/MPC5565 antes de comprar.
>
> **Não existe opção DIY/código aberto para isso — e não é por falta de gente tentando.** O núcleo fala um protocolo de depuração proprietário da Freescale/NXP por cima do JTAG (chamado Nexus/OnCE); a parte elétrica é JTAG padrão (IEEE 1149.1, dá pra montar um cabo barato com qualquer adaptador FT2232H, uns US$ 20-30), mas sem a tabela de comandos desse protocolo não dá pra fazer nada com ele. Busquei no GitHub por projetos que implementem isso (termos como "e200 OnCE", "Nexus JTAG", "MPC5554/5565/5567 OpenOCD") e não achei nenhum. Um fio antigo da lista de e-mail do kernel Linux confirma o motivo: a Freescale/NXP nunca documentou publicamente os comandos desse protocolo, por isso a comunidade open-source (OpenOCD incluso) nunca conseguiu dar suporte a ele — só ferramentas comerciais (P&E, Lauterbach, iSYSTEM), que compraram/receberam a documentação direto da fabricante. Conclusão: o caminho JTAG, se vier a ser necessário, vai exigir comprar uma dessas ferramentas comerciais mesmo.

1. Ligar o depurador (conector de 14 pinos, plano 1.2) com `BOOTCFG` no boot normal (interno) e tentar ler um endereço qualquer da Flash (por exemplo o `RCHW` em `0x0000_0000`).
2. **Se a leitura vier normalmente:** o chip não está censurado para esse caminho (estado *Internal–Uncensored*, plano 1.1). Ler a Flash inteira (2 MB, `0x0000_0000`–`0x001F_FFFF`) **e** o *shadow block* **duas vezes**, calcular o hash de cada leitura (ex.: SHA-256) e comparar.
3. **Se a leitura falhar, vier só `0xFF`/`0x00` ou o depurador não conectar ao núcleo:** o Nexus está desligado (estado *Internal–Censored* — a meia-palavra alta da censura, `0x00FF_FDE0`, não é `0x55AA`). A Flash continua habilitada *para o núcleo* (o firmware da GM roda normalmente); só a leitura *externa* por JTAG está bloqueada. Ir para o caminho B.

Passa (caminho A) se as duas leituras forem idênticas. **Sem isso, não seguir para o apagamento.** Isso prova a leitura, não que o backup restaura o módulo.

### 2.2 Caminho B — boot serial (BAM), se o JTAG estiver bloqueado

A meia-palavra baixa da censura (`0x00FF_FDE2`) é **independente** da alta: controla só o boot serial (`BOOTCFG` = boot serial), não o boot interno testado no caminho A. Por isso vale tentar mesmo com o caminho A bloqueado — mas só dá para saber o resultado testando.

1. Preparar o boot serial como na etapa 3 e carregar a imagem mínima de bancada com o `tools/bam_load.py`. Ela já prova, sozinha, se o BAM aceita carga e execução nesse módulo, sem tocar na Flash: confere o eco de cada byte e, **só pela serial**, envia um byte extra ao fim para verificar se o contador de tamanho do BAM parou de esperar dados (O'Flynn 2020/937, 4.1); pelo CAN essa sonda não roda, porque um quadro sem quem o confirme (ACK) é erro de barramento, não sinal do BAM.
2. **Se carregar e rodar,** a senha pública do RM foi aceita, o que cabe em dois casos com consequências opostas (RM, Tabela 15-3):
   - `0x00FF_FDE2 = 0x55AA`: o chip comparou com a senha gravada na Flash, e a GM deixou a de fábrica. **Flash habilitada**: dá para fazer o backup.
   - `0x00FF_FDE2 ≠ 0x55AA`: o chip comparou com a senha pública. **Flash desabilitada**: a carga funciona, mas o backup por este caminho não.

   Com `BOOTCFG` = 01, o bit `DISNEX` do `SIU_CCR` separa os dois (ligado no primeiro caso). A imagem de leitura confere os dois campos e não toca na Flash bloqueada.
3. **Backup.** Gerar a imagem de leitura, carregar e ler (`mpc5565/leitor.h`, `tools/le_flash.py`; testados só no PC). Ela não tem código que grave ou apague. Ligar o portão do caminho que já aceitou a carga: a carga confirma aqueles pinos.
   ```
   cd firmware/mpc5565
   E83_XTAL_HZ=<cristal> UART_PADS=1 ./build_leitor.sh        # pelo CAN: CAN_PADS=1 OPENEMS_DIR=...
   tools/bam_load.py serial /dev/ttyUSB0 <cristal> /tmp/e83-build/leitor/e83_leitor.bin
   tools/le_flash.py serial /dev/ttyUSB0 ~/backup_e83_1
   ```
   Pelo CAN com o CYD, trocar `serial` por `can`: a taxa muda sozinha. Com SocketCAN, passar o `can0` para 500 kbit/s entre a carga e a leitura (o `bam_load.py` mostra o comando). O programa lê tudo duas vezes, compara e confere se o conteúdo faz sentido. São minutos: sem o SBC inibido, a placa pode reiniciar no meio. Antes, `le_flash.py <via> <porta> --vigia 5` mostra se ela reinicia sozinha, sem ler a Flash.
4. **Se o `bam_load.py` disser que a senha foi recusada** (o chip ecoa a senha e se cala), `0x00FF_FDE2` é `0x55AA` e a GM gravou uma senha própria de 64 bits, que não temos e **não há como adivinhar**. Este caminho termina aqui; o mesmo vale para o backup se a Flash estiver desabilitada.

Passa (caminho B) se o `le_flash.py` terminar com "completo" (saída 0): duas leituras idênticas, nenhum trecho com erro de ECC, identificador de boot presente e *shadow block* coerente com a senha aceita. **"INCOMPLETO" não libera o apagamento.** Mesma ressalva do caminho A: prova a leitura, não a restauração.

> **Senha aceita não é Flash liberada (O'Flynn, *BAM BAM!! On Reliability of EMFI for in-situ Automotive ECU Attacks*, ePrint 2020/937, §5.3):** num ataque por EMFI antes do fim do eco da senha, o BAM passa a aceitar a senha pública (~48% de aceitação) mas continua censurado — nenhum código carregado chega a rodar. Por isso a prova do caminho B é `DISNEX` + leitura real da Flash em `le_flash.py`, nunca o eco da senha ou o aceite da carga. O mesmo paper confirma o protocolo de 8 bytes de senha + 8 de cabeçalho + N dados (§2.1), os endereços do *shadow block* (`0xFFFDD8` senha privada, `0xFFFDE0` censura, `0xFFFDE2` fonte da senha serial; §4.1) e a impossibilidade de desbloquear por EMFI a configuração de senha pública (§5.2) — o que faz dos caminhos abaixo o fallback correto, sem investir em equipamento de EMFI. Para endurecimento futuro da nossa própria imagem, §5.4 recomenda censurar com senha pública (`0xFFFDE0`/`0xFFFDE2` = `0xFFFF`, `0xFFFDD8` = `0xFFFF` + aleatório), o que por sua vez desabilita o acesso à Flash pelo carregador BAM e deixa o bootloader CAN de 2 estágios (2.5) como única via de atualização. Hoje não tocamos no *shadow block*.

### 2.3 Se A e B falharem os dois

Dois recursos pela tomada de diagnóstico CAN, os dois atrás do seed/key e com o firmware da GM intacto (pesquisa à parte, fora deste repositório):

- **Leitura simples** (UDS `$22`/`$23`): normalmente devolve só blocos de calibração, não o *bootloader* nem o sistema operacional. Último recurso parcial, **não substitui o dump completo**.
- **Carregador de fábrica + leitor na RAM** (em estudo, não confirmado): se a E83 expuser o carregador GMLAN de programação pela CAN, dá para subir o nosso próprio leitor para a SRAM e deixá-lo rodar no núcleo, devolvendo a Flash inteira pela CAN. Como a leitura é feita pelo núcleo, **contorna a senha de censura** que barra os caminhos A/B — pode ser melhor que o BAM para o backup. A camada do PC já existe e é testada contra um simulador: `tools/isotp.py` (ISO-TP), `tools/uds.py` (UDS), `tools/gm_prog.py` (subir e executar o kernel) e `tools/obd_backup.py` (fluxo completo); o leitor religado para esse caminho sai de `build_leitor_obd.sh`. Falta confirmar, numa E83 viva: que ela expõe o carregador, o seed/key de diagnóstico (fica fora deste repositório; `obd_backup.py` recebe por `--key-file`) e o endereço de carga (`E83_LOAD_ADDR`; 0x40014000 é do E78, que tem 128 KB de SRAM — a E83 tem 80 KB). **Nada testado em ECU real.** Base: um projeto GPL para a E78 (ECU irmã) faz isso; aqui é implementação própria, sem copiar.

  > **Risco a confirmar — o salto para o leitor pode matar quem atende o watchdog externo (SBC).** Observação de terceiros sobre a E78/MPC5566 (fórum, não confirmada na E83): o kernel em RAM deles **não** reinicia porque **deixa viva a interrupção (eMIOS) do carregador de fábrica**, que é quem atende o chip de alimentação (SBC) com seu *keep-alive*. O nosso leitor é mais invasivo: o `crt0.S` (RAM-boot) faz `MSR = 0` (mascara `EE`, toda interrupção), re-aponta `IVPR/IVOR` e **reseta o `INTC`** (`MCR`/`CPR`/`IACKR` para a nossa tabela), e o `main` re-trava o FMPLL e assume o watchdog do núcleo. Ou seja, ao saltar para o leitor **desmontamos justamente a máquina (`MSR[EE]`, `IVPR`, `INTC`, FMPLL) que o carregador de fábrica usaria para atender um SBC por interrupção**. Se a E83 tiver esse SBC com prazo curto atendido assim, o backup pode reiniciar no meio. É **condicional** (não sabemos se a E83 tem esse SBC, nem se é atendido por interrupção) e **não dá para confirmar sem esquema/dump/placa**. Alternativa, se o risco se confirmar: um leitor OBD **coexistente** — só leitura, CAN por *polling*, **preservando** as interrupções e a RAM que a GM deixou — que dispensa conhecer o CI do SBC, mas depende de saber qual RAM o carregador da E83 usa. Não implementado; decidir com a placa viva.

**Primeiro contato pela OBD (só leitura), antes de qualquer outra coisa:** `tools/obd_probe.py <porta>`. Com a E83 na bancada (fora do carro) ou com o motor desligado, ele escuta o barramento (passivo, lista os IDs para ver se não colidem com os nossos), pede o seed (`0x27 01`, que não altera a ECU) e, se for dado `--key-file`, mostra a key candidata nas duas ordens de bytes sem enviar; só com `--try-key` ele envia a key para ver se destrava (também não grava nada). Ele **não** cala o barramento, não entra em programação, não sobe nada e não apaga/grava. É o que diz se a E83 expõe o diagnóstico e qual seed/key usa, antes de pensar em backup ou gravação.

Se nem isso resolver, decidir com calma se vale apagar sem backup completo (perda permanente do firmware original) ou parar o projeto nesse módulo.

### Depois de qualquer um dos dois caminhos

**Sem o hash batendo nas duas leituras completas (Flash + *shadow block*), parar aqui: nenhum apagamento.** Guardar os dois arquivos de dump (iguais) fora do git — este repositório é público (regra do topo deste documento).

### 2.4 Gravação do firmware novo, pelo mesmo caminho B (sem JTAG)

Só depois do backup confirmado (acima). O caminho B que já provou aceitar carga e execução (2.2) serve também para **gravar** a Flash de verdade, sem precisar do depurador: uma imagem separada (`mpc5565/bam_flasher.h/.c/_main.c`) roda na SRAM e recebe, pela eSCI ou pelo CAN (gerar com `UART_PADS=1` e/ou `CAN_PADS=1`), um comando de cada vez — programar um trecho pequeno ou apagar um bloco inteiro — em vez de só reportar status. O lado do PC é `mpc5565/tools/bam_flash_sender.py`. Uso: `bam_flash_sender.py serial|can <porta> ping`, `erase <índice>` e `program <endereço> <arquivo>`.

- **Dois portões, nenhum ligado por padrão** (`E83_BAM_FLASH_WRITE_VERIFIED` e `E83_BAM_FLASH_ERASE_VERIFIED`, nunca o mesmo portão — regra do caminho B de leitura, 2.2): com os dois em 0 a imagem responde `F` a tudo, sem tocar em registrador. Ligar só depois de confirmar na placa, com **um programa pequeno** (não um apagamento) num bloco conhecido, que o bit de bloco está certo — mesma ordem do `flash_nvm.h` para L4/L5.
- **Alcança a Flash de 2 MB inteira** (L0–L5, M0/M1 e H0–H11), pela Tabela 13-3 do RM: L0 16 KB, L1 e L2 48 KB, L3 16 KB, L4 e L5 64 KB, os demais 128 KB. L0–L5 e M0/M1 usam o par LMLR + SLMLR; H0–H11 usam só o HLR, com senha própria. **Nada foi exercitado na placa.** Uma versão anterior trazia L1–L3 errados; hoje um teste compara a tabela com o RM.
- **Nunca o *shadow block*:** recusado na faixa de endereço, nos dois portões, independente da tabela de blocos.
- Protocolo simples (`bam_flasher_cmd.c`): `'S'` pinga, `'P' endereço tamanho dado crc` programa até 32 B (uma página) e devolve o crc do que foi lido de volta, `'E' índice crc` apaga um bloco inteiro pelo índice da tabela. O crc cobre também o endereço, o tamanho e o índice; um quadro inválido é descartado inteiro, para que o resto dele não seja lido como comando. Cada etapa é conferida por hash; o `bam_flash_sender.py` reenvia até três vezes antes de desistir.

### 2.5 Bootloader de 2 estágios (atualizar sem BAM/JTAG depois da primeira gravação)

Um bootloader fixo em L0 (estágio 1) atualiza por CAN o OpenEMS, que fica de M0 em diante (estágio 2). **Nada disso rodou na placa.** O `link_openems.sh` compila e audita o estágio 1 e roda os testes de host dele; o `check.sh` não o cobre, porque ele depende do `hal/can.h` do OpenEMS.

- **Protocolo** (`mpc5565/boot_proto.h`): a cada boot, 200 ms à espera de `W` pelo CAN; o PC repete o `W` até receber `K`. Depois, `S`/`P`/`E` como na seção 2.4 e `J` para saltar. Os dois IDs de CAN são **inventados para a bancada**: varrer o barramento antes de usar com o chicote ligado.
- **O estágio 1 recusa gravar ou apagar abaixo de M0** (ele mesmo e a NVM), antes de chegar ao motor de Flash.
- **Só salta para um app inteiro**: M0 começa com um cabeçalho de 16 B (`boot_image.h`: magic, entrada, tamanho, CRC-32), conferido a cada boot com leitura protegida contra ECC. App apagado, incompleto ou corrompido: fica no modo de atualização. O CRC lê a imagem toda (~210 KB) e atrasa o boot; estimativa de dezenas a poucas centenas de ms, além da janela, **a medir na placa**.
- **Imagens a gravar**: `firmware/build_e83.sh` gera as duas, com o cristal medido, em `firmware/build/e83/`:
  ```bash
  OPENEMS_DIR=/caminho/do/OpenEMS E83_XTAL_HZ=<medido na etapa 1> \
      CAN_PADS=1 WRITE_VERIFIED=1 ERASE_VERIFIED=1 ./build_e83.sh     # UART_PADS=1 só com TXDA/RXDA confirmados
  ```
  Usar o valor **nominal** (7.999.850 Hz medidos são 8000000). Aceita 8, 10, 16 e 20 MHz. Sem o cristal, ou sem os três portões confirmados, ele recusa. Sensores analógicos, bicos e apagamento da NVM saem sempre desligados: cada um exige mudança de código ou medição antes (etapas 5, 6 e 8).
- **Só gravar o bootloader depois de confirmar o cristal**, por um dos dois caminhos: a imagem de bancada (etapa 3), gerada com o mesmo `E83_XTAL_HZ`, mostrando 1 s entre linhas no osciloscópio; **ou**, pelo CAN, a carga aceita a cristal/40 e a imagem de leitura respondendo a 500 kbit/s (`le_flash.py can <porta> --vigia 5`), que mede cristal e PLL contra o relógio do adaptador. Com o cristal errado em L0 o CAN sai na taxa errada, e só BAM ou JTAG recuperam.
- Nunca gravar um `.bin` do ELF inteiro: ele começa em `0x0` e passaria por cima do estágio 1 e da NVM. O `app_verificacao_8mhz.bin` do `link_openems.sh` também não é para gravar.
- **Salto**: espera a última resposta sair, para o CAN e entrega o chip como num reset; o app refaz tudo, inclusive o FMPLL.
- **Não prende a ECU**: 30 s sem comando válido e com app válido, salta. As esperas de TX têm limite e o bus-off é recuperado.
- **`CAN_PADS=1` no `build_bootloader.sh` é obrigatório para gravar em L0**, e só depois de confirmar o transceptor em CNTXA/CNRXA. Sem isso a imagem não ouve o CAN e nunca aceitaria uma atualização. Os portões de gravação e apagamento (2.4) valem aqui também.
- **Tamanho**: 15.288 B de 16.384 (L0), com os três portões ligados.
- **Atualizar pelo PC** (Linux, adaptador com SocketCAN, só na bancada): ligar a interface com `sudo ip link set can0 up type can bitrate 500000 restart-ms 100`, rodar `mpc5565/tools/boot_can_update.py can0 e83_app_<cristal>hz.bin` e desligar e ligar a ECU quando ele pedir. Ele confere o arquivo antes de tudo, apaga só os blocos da imagem, grava o cabeçalho por último e termina com o bootloader conferindo o CRC. Se parar no meio, a ECU fica esperando: rodar de novo. Testado no PC contra o código do bootloader, com quadros perdidos e corrompidos e queda no meio; **nunca com a placa nem com um adaptador CAN real**.
- **Ainda falta**:
  - confirmar no chip que regravar uma página com o mesmo dado é aceito (acontece quando só a resposta se perde);
  - testar o ciclo completo na placa.

### 2.6 Terceiro caminho comercial: I/O Terminal (ECUTools)

Achado ao pesquisar opções de JTAG/BAM: a **I/O Terminal** (`ecutools.eu`) é uma ferramenta comercial fechada que a própria fabricante lista como compatível com `"ACDELCO E83 MPC5565 FLASH R/W. CAN (OBD) /BOOTPIN RECOVERY"` — ou seja, grava a Flash principal por CAN/OBD (sem abrir o módulo) com um modo de recuperação por pino de boot. Preço de tabela no site: US$ 139 (unidade base) + US$ 261 (módulo "Multitool Opel/GM ECU") ≈ US$ 400. **Nada comprado ou testado**; a ferramenta é desenhada para ler/gravar calibração de fábrica da GM, sem confirmação de que aceite firmware bare-metal/customizado nem de como trata o *shadow block*/segurança de acesso — perguntar à fabricante antes de comprar, se algum dia for necessário.

## 3. Imagem mínima, na SRAM

A imagem existe e **nunca rodou**. Ela não lê nem escreve a Flash e não liga saída nenhuma (`mpc5565/bancada.h`).

```
cd firmware/mpc5565
E83_XTAL_HZ=<medido na etapa 1> UART_PADS=1 ./build_bancada.sh     # UART_PADS=1 só com TXDA/RXDA confirmados
```

Antes de carregar:

- **Boot serial.** Com o firmware da GM intacto, depende de pinos da placa: `RSTCFG` **em nível baixo** (sem isso o chip ignora `BOOTCFG` e parte da Flash), `BOOTCFG[0:1]` = 0 e 1, e `PLLCFG` indicando referência a cristal (com `RSTCFG` baixo eles passam a valer; errados, mudam o clock e a taxa do BAM). Onde ligar na placa: **a definir**; ver e488. A senha depende da censura encontrada na etapa 2 (RM, capítulo do BAM; plano, 1.1). Ver erratas e224 (a imagem é BookE, VLE = 0), e1722 e, para carga por CAN, e2279.
  - **Dúvida em aberto, não confirmada por nós:** uma página de referência de ECUs de um projeto terceiro de chip-tuning (que já acertou, de forma independente, o mapa de memória da E83 — Flash 2 MB, endereço do módulo de Flash, *shadow row* — tudo batendo com o que este repositório já tinha confirmado sozinho) lista, para várias ECUs da GM, se o BAM funciona como interface de programação. Para a E83 especificamente, marca JTAG como disponível e **BAM como não disponível** — diferente de outras ECUs com chip da mesma família (MPC5566) que aparecem com BAM disponível. A página não explica o motivo nem mostra teste ao vivo, e não é garantia: fica registrado aqui só como um motivo a mais para não contar com o caminho serial antes de testar na placa real, e para testar JTAG primeiro, se/quando o módulo for aberto.
- **Pinos a forçar na partida.** Pelos resistores internos do chip (RM, tabela de sinais), em repouso `RSTCFG` e `PLLCFG[0:1]` ficam altos e `BOOTCFG[0:1]` baixos. Para boot serial com cristal bastam três: **`RSTCFG` = 0, `BOOTCFG[1]` = 1 e `PLLCFG[1]` = 0**. Os resistores da placa podem mudar isso: medir os cinco. São os mesmos três pinos da pista de terceiros citada na etapa 2.
- **Interface: CAN ou serial.** O BAM escuta as duas e fica com a primeira que falar.

  | | CAN A (`CNTXA`/`CNRXA`) | Serial (`TXDA`/`RXDA`) |
  |---|---|---|
  | Adaptador | CYD com transceiver (abaixo), ou USB-CAN com SocketCAN nativo e taxa livre (`gs_usb`/candleLight) | USB-serial TTL com nível selecionável de 3,3 e 5 V |
  | Não serve | ELM327; firmware `slcan` (as taxas padrão não incluem 200 e 400 kbit/s) | RS-232; adaptador só de 3,3 V se a placa usar 5 V |
  | Onde ligar | CANH/CANL, se o transceptor da placa for o da CAN A (**a confirmar**) | nos dois sinais, na placa |
  | Taxa com 8 / 10 / 16 / 20 MHz | 200 / 250 / 400 / 500 kbit/s | 9600 / 12000 / 19200 / 24000 baud |

  - **Tensão da serial:** `TXDA`, `RXDA` e os pinos de boot são alimentados por `VDDEH6`, que o RM admite de 3,3 a 5 V. **Medir antes de ligar** e escolher o nível do adaptador igual.
  - **CAN:** o transceptor pode estar em repouso (controlado pelo SBC), e a e2279 pede `RXDA` em nível alto. O barramento precisa de terminação.
  - As duas exigem abrir o módulo, por causa dos pinos de boot.
  - **CYD (ESP32-2432S028R) como adaptador CAN** (`firmware/adaptador_can_cyd`; grava e fala com o PC num CYD real; o autoteste do transceiver ainda **não** passou). Gravar **apaga o que estiver no CYD**:
    ```
    cd firmware/adaptador_can_cyd && pio run -t upload
    ../mpc5565/tools/can_port.py /dev/ttyUSB0        # autoteste, com o transceiver ligado e a ECU desconectada
    ```
    | CN1 do CYD | Transceiver |
    |---|---|
    | GPIO22 | TX (CTX, D, TXD) |
    | GPIO27 | RX (CRX, R, RXD) |
    | 3,3 V e GND | alimentação do **SN65HVD230** |

    TJA1050 e MCP2551 precisam de 5 V e de um divisor no RX: o ESP32 não aceita 5 V. Fontes públicas divergem sobre o GPIO22 no CN1 (ele também está no P3): conferir a serigrafia; o autoteste acusa e, se falhar, lê os pinos e aponta o fio suspeito. Antes de ligar à ECU: GND comum e, com tudo desligado, cerca de 60 Ω entre CANH e CANL.
    **Tela e toque:** com o canal fechado, **Testar** repete o autoteste nas quatro taxas sem parar (aprovado = nenhuma falha em 30 s; uma rodada isolada pode passar por sorte) e **Medir** segura o sinal dominante por 20 s, para o multímetro no módulo. Os dois transmitem: só com a ECU desconectada. Com o canal aberto a tela mostra taxa, quadros e erros, e o PC tem sempre prioridade. A tela não apaga nem grava a ECU. Painel ILI9341 ou ST7789, escolhido pelo ID lido; `pio run -e cyd_captura` gera uma versão que devolve a imagem do painel ao PC.
  - **Pelo CAN funcionam a carga, o backup e a gravação.** A imagem de bancada (etapa 3) só responde pela serial; ver abaixo o que a substitui.
- **Carga** (`mpc5565/tools/bam_load.py`, testado só contra um simulador):
  ```
  tools/bam_load.py serial /dev/ttyUSB0 <cristal em Hz> e83_bancada.bin --monitor
  tools/bam_load.py can /dev/ttyUSB0 <cristal em Hz> e83_leitor.bin      # CYD; com SocketCAN, can0
  ```
  O eco completo não prova que a imagem executou, e RX ligado em TX também o produz: a prova é o relatório da imagem.
- **SBC.** Durante a carga **ninguém o atende**, e o gancho no firmware não resolve isso. Se ele reiniciar a placa em dezenas de milissegundos, a carga nunca termina: é preciso inibi-lo por fora, de um modo **a definir** quando o CI for identificado.
- **Watchdog do núcleo.** O BAM já o liga e só o renova depois da senha. Por isso a imagem é pequena (teto de 16 KB); um envio lento demais reinicia o chip no meio.

O que aparece na eSCI A:

1. Antes do PLL, uma linha na taxa em que o BAM acabou de falar (cristal ÷ 832; 9615 baud com 8 MHz), terminada em `clk=vou_ligar_o_pll`.
2. Depois, em 115200, uma linha por segundo e o eco do que for enviado; enquanto chegam bytes o relatório é adiado, para não se misturar ao eco. Com `clk=modo_nao_cristal` a serial continua na primeira taxa; com `clk=pll_nao_travou` a taxa fica indefinida.

Passa se: `midr` for `5565` na metade alta e `10` no byte baixo (errata e622; outro valor: refazer o cruzamento de erratas), `clk=ok`, o intervalo entre linhas for de 1 s no osciloscópio (confirma o cristal) e as linhas continuarem, com `seq` subindo, pelo tempo **a definir** pelo prazo do SBC.

**As linhas pararam = provável reinício.** A imagem só existe na SRAM: qualquer reset volta ao BAM, que fica esperando nova carga. Para ver a causa, recarregue sem desligar e sem apertar reset, e leia `rsr` e `wrs` na primeira linha (`mpc5565/sysinfo.h`). Há prazo: o watchdog que o BAM liga reinicia o chip em cerca de 67 s com cristal de 8 MHz (menos com cristal maior) e troca a causa registrada pela dele.

Sem linha nenhuma: conferir o que a carga ecoou, os pinos e o SBC. O estado também fica na struct `e83_bancada_status` (o build imprime o endereço), legível só se o depurador funcionar.

## 4. Serial e CAN

| Portão | Ligar depois de | Passa se | Fonte |
|---|---|---|---|
| `E83_UART_PADS_VERIFIED` | confirmar TXDA/RXDA nos pinos (uma carga pela eSCI com eco correto já confirma) | o eco da imagem de bancada volta a 115200 sem perda | `mpc5565/uart.h` |
| `E83_CAN_PADS_VERIFIED` | confirmar o transceptor em `CNTXA`/`CNRXA` | quadros a 500 kbps recebidos por **outro nó** (sem ele não há ACK) | `openems_port/can_e83.h` |

## 5. NVM (L4/L5)

Fonte: `mpc5565/flash_nvm.h`. Para o **nosso driver de NVM**, nunca um apagamento antes de um programa dar certo. Nesta ordem:

1. Ler `0x0002_0000` e exigir `0xFF`. Se houver dados da GM ali, um `PEG = 0` no passo seguinte não distingue bloco travado de doubleword não apagado.
2. **Um programa** de um doubleword e a leitura de volta. Se vier `PEG = 0` com o endereço apagado, o bloco continua travado: rever a ordem dos bits de LLOCK/LSEL. Sem dano.
3. Doubleword rasgado (abortar um programa antes de `DONE`) e leitura: `ecc_faults` sobe e a placa **não** reinicia.
4. Só então `E83_NVM_ERASE_VERIFIED=1`. Apagar um bloco, ler `0xFF` sem erro de ECC e medir o tempo do laço durante o apagamento (até 5 s).

Se 1 não der `0xFF` (L4/L5 com dados da GM), o primeiro apagamento vem do procedimento de gravação, já com o backup da etapa 2.

**Muda junto:** o `link_openems.sh` falha de propósito com o apagamento ligado (conferência de `e83_nvm_port_erase_start`); ajustar a conferência no mesmo commit.

## 6. Sensores analógicos

Portão `E83_ADC_PINS_VERIFIED` (`openems_port/adc_e83.h`). Antes de ligar:

- mapa AN real no lugar dos números provisórios (`E83_AN_*`);
- referência VRH, divisores e escala de cada entrada: o OpenEMS converte MAP e bateria supondo 0 a 3,3 V na placa dele;
- AN12 a AN15 não são aceitos (errata e1773).

Passa se cada sensor lido bater com a tensão medida no pino (tolerância **a definir**) e um sensor desligado aparecer como falha.

## 7. Roda simulada: CRANK, came e fase

Depende do código de pads de CRANK e CAM. Plano, Fase 6, item 2 (600 a 8000 rpm).

- Antes: ter a medida no carro dos sinais de CKP e came (etapa 1).
- O ângulo avança exatamente uma volta de contagens por volta (errata e644).
- Partida com dentes ruins e sinal fraco: janelas de dente ajustadas só em modelo (A5 na [comparação](comparacao_openems_ms42.md)).
- Fase certa e, com o came invertido de propósito, corte e DTC (A4).
- Reset com a roda girando: sem partida nem prime (A3).
- Com o came medido, decidir `kPrimeCamLevel` (`openems_port/etpu_port.cpp`); até lá fica `kUnknown` e o prime vai nos quatro.

## 8. Saídas, com carga simulada (nunca bicos ou bobinas)

- **Polaridade:** `etpu/e83/etpu_init.c` supõe FUEL e SPARK **ativos em nível alto**. Confirmar o que cada driver faz antes de ligar qualquer pad. Polaridade trocada na ignição deixa a bobina carregando fora de hora.
- **`E83_INJ_PADS_VERIFIED=1` não liga só o prime:** entrega os quatro pads de bico ao eTPU, e a injeção passa a acionar em sincronismo completo. Conferir antes os pads em `kInjPad` (`openems_port/etpu_port.cpp`), o valor de SRC/ODE e o eMIOS 15.
- Largura e ângulo de injeção no osciloscópio contra o pedido; fim do pulso de prime pelo eMIOS e pela retaguarda.
- Ignição (depende do código de pads de SPARK): ângulo e tempo de carga, inclusive com bateria baixa (A1) e com o multispark.
- Borboleta, bomba e relés: dependem dos drivers que faltam.

## 9. Motor: o que ainda falta

Não é uma etapa pronta. Plano, Fase 6, itens 3 e 4, mais:

- pontos a começar no carro, vindos de modelo ou de decisão sem medição: entrada e saída do corte de desaceleração +200 rpm (`sim_corte`, ver [planejamento](planejamento.md)); multispark só até perto de 600 rpm no começo (M12);
- desligados até calibrar: M1, M2, M3 e o patch `0010` (este também tem um defeito conhecido com oscilação da transmissão);
- limiar de falha de ignição provisório; detonação sem entrada, ou seja, **sem proteção**: não aplicar pressão de turbo.
