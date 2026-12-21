# OpenEMS × MS42 (Funktionsrahmen): comparação de funcionamento e lacunas para a E83

> **Status:** versão enxuta para repo público (sem fórmulas nem calibração do FR). Levantamento feito em 2026-12-21 a partir da leitura do texto. Nada foi medido em motor; nenhuma lacuna listada aqui está implementada.

## O que foi comparado

- **MS42.** Fonte: o Funktionsrahmen da Siemens, edição de 1997. Sistema de referência:
  - BMW 6 cilindros, carga por MAF (medidor de massa de ar);
  - duas bancadas e duas sondas lambda de banda estreita, uma em cada bancada (índice `_i`);
  - válvula de marcha lenta ISA.
  - O documento é proprietário. Aqui só há resumos em palavras próprias, nomes de variáveis e números de seção. Nenhuma fórmula, tabela, valor de calibração ou trecho do texto foi reproduzido.
  - A edição do FR pode não bater com a calibração gravada no binário: a escala da curva TIPR já divergiu uma vez.
- **OpenEMS.** Commit fixado `ad80a13`. Todos os apontadores `arquivo:linha` sem prefixo são relativos a `src/` desse commit. Sistema-alvo:
  - 4 cilindros;
  - MAP/speed-density, com ETB (borboleta eletrônica);
  - lambda de banda larga via CAN.
- **E83.** Os apontadores com prefixo `firmware/` são deste repo.
- **Fora do alcance:** OBD/diagnóstico, controle de tração (ASR), caixa automática, evaporativo (canister), ar secundário e aquecedor das sondas.

Mapa do FR (capítulos do documento):

| Capítulo | Conteúdo |
|---|---|
| CHAP_2 | Entradas e saídas (basic software): virabrequim/came 1.2.3–1.2.4, knock 1.1.2, injeção 2.2.1, ignição/dwell/multispark 2.2.2 |
| CHAP_4 | Variáveis de sistema e carga |
| CHAP_5 | Estados de operação (LV_ES, LV_ST, LV_IS, LV_PL, LV_PU, LV_PUC, …) |
| CHAP_6 | Ignição e controle de knock |
| CHAP_7 | Injeção e lambda |
| CHAP_8 | Marcha lenta (ISA) |
| CHAP_9 | Auxiliares: A/C 2, coletor variável 3, ventoinhas 5, limite de rotação 6, de velocidade 7 |

## Como ler as prioridades

Cada lacuna tem uma **prioridade** e um **onde**.

**Prioridade:**
- **Alta:** afeta partida, segurança do motor ou dirigibilidade, e é viável com os sensores da E83.
- **Média:** qualidade de calibração ou de conforto.
- **Baixa:** só emissões, ou ganho pequeno.

**Onde:**
- **[adaptador E83]:** cabe neste repo, em `firmware/openems_port/` ou `firmware/etpu/`. É tempo, saída e aquisição.
- **[motor OpenEMS]:** estratégia. Exige mudar o OpenEMS, que neste projeto é só leitura; a decisão é do usuário.
- **[sem hardware]:** depende de sensor ou atuador que o alvo não tem, ou que a matriz de pinos da E83 ainda não confirmou.

## 0. As citações "MS42 §" do próprio OpenEMS

O OpenEMS cita seções da MS42 nos comentários. Conferidas contra este FR:

| Citação no OpenEMS | Onde | Neste FR | Veredito |
|---|---|---|---|
| Dwell 2D, §2.2.2.2.1 `IP_TD__VB__N_32` | `engine/calibration.h:80`, `engine/engine_calc.cpp:280`, `engine/ign_calc.h:67` | 2.2.2.2.1, controle de dwell por tensão e rotação (`IP_TD__VB__N_32`) | **confere** |
| Watchdog de dwell, §2.2.2.1.3, TD × 1,4 | `engine/ecu_sched.cpp:56` | 2.2.2.1.3, watchdog proporcional ao dwell | **confere** |
| Gradiente de TPS, §2.2.6.2, `C_TPS_GRD_MAX` | `drv/sensors.cpp:92` | 2.2.6.2 (aplicativo da borboleta); `C_TPS_GRD_MAX` existe | **confere** |
| Multispark, §2.2.3 | `engine/calibration.h:89`, `engine/ecu_sched.h:136`, `engine/engine_calc.cpp:290` | 2.2.3 é a saída de consumo **FCO**; multispark é 2.2.2.1.4 e 2.2.2.2.2 | **número errado** |
| FCO, §2.2.7 | `app/can_stack.cpp:29` | FCO é 2.2.3 | **número errado** |
| Correção de ignição por IAT, §2.2.4 | `engine/calibration.h:200` | 2.2.4 é a saída de rotação ESS; IAT/CLT na ignição é CHAP_6 1.2.2 `IGA_TIA_TCO` | **número errado** |
| CLT/aquecimento de catalisador, §2.2.4.2 / `TI_CH` | `engine/calibration.h:204` | `TI_CH` é CHAP_7 1.2.3.3; `IGA_CH` é CHAP_6 1.2.3 | **número errado** |
| Anti-jerk, §2.2.4 | `engine/calibration.h:208` | CHAP_6 1.2.5 `IGA_AJ` | **número errado** |
| Corte por cilindro e limitador, §2.2.5 / `PAT_INH_IV` | `engine/ecu_sched.h:144`, `engine/calibration.h:213` | 2.2.5 é a sobretensão primária `V_DUR_IGC_CYL`. Padrão de corte: 2.2.1.1.3.1 `INH_SWI_IV` e CHAP_7 1.2.4 `PAT_INH_IV`. Limitador: CHAP_9 6 | **número errado** |
| Corte em desaceleração = "MS42 `TI_PUR`" | `engine/fuel_calc.cpp:484`, `engine/engine_calc.cpp:418` | `TI_PUR` (CHAP_7 1.2.3.8) é **redução** de combustível na desaceleração, para compensar a evaporação do filme. O **corte** é `LV_PUC` (CHAP_5 1.2.5) com `L_INH_IV_[CYL]` (2.2.1.1.3.2) | **conceito trocado** |
| Altitude, `TI_FAC_ALTI` | `engine/fuel_calc.cpp:471` | CHAP_7 1.2.3.10 | confere (nome) |
| LTFT aditivo, `TI_AD_ADD_MMV` | `engine/engine_calc.cpp:465` | CHAP_7 1.3.5. Na MS42 é um termo único por bancada, dependente da rotação; no OpenEMS é um mapa de células | nome confere, forma difere |

**Conclusão.** Os números do capítulo 2.2.2 (dwell) e do 2.2.6 batem com este FR. O resto não bate. Ou o OpenEMS citou outra edição, ou citou de memória. Os rótulos "MS42" do código não provam que a lógica foi copiada; a comparação abaixo foi feita função por função.

## 1. Estados de operação (CHAP_5)

A MS42 gira em torno de uma máquina de estados explícita:
- **estados básicos:** `LV_ES` (parado), `LV_ST` (partida), `LV_IS` (marcha lenta), `LV_PL` (carga parcial), `LV_PU` (desaceleração) e `LV_PUC` (corte na desaceleração);
- **funções sobrepostas:** `LV_FL` (plena carga), `LV_AE` (aceleração), `LV_PUR`, `LV_INF`, `LV_REAC`, `LV_ST_ES`, `LV_REST`, pós-partida `LV_TI_AST`/`LV_IGA_AST`, `LV_WUP` e aquecimento de catalisador.

Quase toda correção dos CHAP_6/7 é condicionada a um desses estados. O OpenEMS não tem esse objeto. Cada módulo decide sozinho a partir de rpm, APP, CLT e sync.

| Função MS42 | OpenEMS | Diferença | Prioridade · onde |
|---|---|---|---|
| `LV_ST`: entra por rpm; sai para IS/PL acima de `IP_N_MAX_TOL_ST__TCO` (limiar por CLT); conta segmentos `CYCNR_ES_ST` | `detect_cranking` `engine/quick_crank.cpp:129`: limiares de entrada e saída fixos, com histerese | Limiar de saída fixo, não por CLT. Os eventos são contados em voltas (`g_crank_revs_x1000`), equivalente ao contador de segmentos | Baixa · [motor OpenEMS] |
| Reset com motor girando (CHAP_5 1.1.2.2): acima de `IP_N_MAX_TOL_ST__TCO`, pula a partida e vai direto ao estado corrente | Sem tratamento explícito. Depois de um reset com motor girando, o `quick_crank` decide pelo rpm medido | Equivalente na prática, se o rpm sair acima do limiar de crank. Na E83 o sync do eTPU recomeça do zero | Baixa · [adaptador E83]: testar na bancada um reset em giro |
| `LV_ST_ES`, partida abortada: congela `CYCNR_ES_ST`; se a nova partida vier antes de `C_T_MIN_ECU_REST`, continua o decaimento de onde parou e aplica `IP_TIPR_FAC_ST_ES__TCO` no prime | Ausente. Cada entrada no crank zera as voltas (`engine/quick_crank.cpp:314`) e o prime rearma depois de 200 ms parado (`kPrimeIdleResetMs`, `:73`) | **Lacuna.** Partidas repetidas e curtas reinjetam a dose cheia de partida e o prime inteiro: risco de afogar o motor frio | **Alta** · [motor OpenEMS]. O prime em si é do adaptador: um fator por partida repetida caberia em `ecu_sched_fire_prime_pulse` (`firmware/openems_port/etpu_port.cpp:698`), mas o certo é no `quick_crank` |
| `LV_REST`, nova partida a quente: `TCO_REST` gravado na NVM; é restart se a CLT caiu menos que `C_TCO_DIF_MAX_REST`. Fatores `TI_ST_REST` e `IP_TI_AST_REST__TCO` | `g_crank_hot` `engine/quick_crank.cpp:320`: CLT ≥ limiar, ou parada recente na mesma energização | Mesmo objetivo. A MS42 compara com a CLT da parada (gravada), o OpenEMS usa a CLT absoluta | Média · [motor OpenEMS] |
| `LV_PU`/`LV_PUC`, entrada e saída do corte: limiar por CLT e por A/C ligado, gradiente de rotação (`C_N_GRD_MIN`) e histerese grande ao entrar, reduzida depois de `C_CYCNR_HYS_PUC` | `fuel_decel_cut_update` `engine/fuel_calc.cpp:569`: APP fechado, CLT, vácuo (MAP), inibição pós-troca de marcha, entrada deslocada por CLT, histerese fixa de TPS/CLT/MAP | O OpenEMS tem gates que a MS42 não tem (MAP, marcha). Faltam o **gradiente de rotação** (saída antecipada em queda rápida para não morrer) e o limiar por A/C ligado | Média · [motor OpenEMS] |
| `LV_PU_PUC_TRA_FAST`, desaceleração rápida (CHAP_5 1.2.3): decide se corta já ou espera | Ausente | Ligado ao retardo `IGA_PU_PUC` | Baixa · [motor OpenEMS] |
| `LV_INF`, função de interceptação, e o limiar `C_N_MAX_INF` | Ausente | Amortece a volta à lenta vindo do corte em rotação baixa. Ligado à lacuna do gradiente de rotação acima | Média · [motor OpenEMS] |
| `LV_TI_AST`/`LV_IGA_AST`, pós-partida | `afterstart` `engine/quick_crank.cpp:32/42`: multiplicador por CLT que decai linearmente no tempo | Ver §2 | — |
| `LV_WUP`: aquecimento até `TI_WUP` = 1 | `corr_clt` `engine/fuel_calc.cpp:195` | Ver §3 | — |
| Power latch: `PWL_DLY_CTR`, `C_T_MAX_ECU` | `run_power_latch` `engine/auxiliaries.cpp:490` | Equivalente | — · E83: depende da NVM (item 14) |

## 2. Partida e pós-partida

| Função MS42 | OpenEMS / E83 | Diferença | Prioridade · onde |
|---|---|---|---|
| **Primeira injeção** `TIPR` (2.2.1.1.1; CHAP_7 1.1.1.1.1 e 1.2.1.1): no evento de sync no gap, semi-grupo escolhido pelo nível do came, uma vez por tentativa; dose por temperatura, com correções | `prime_on_tooth` `engine/quick_crank.cpp:194` conta `crank_prime_tooth` dentes; na E83 o adaptador dispara um grupo pelo came latched (`prime_group_mask` `firmware/openems_port/etpu_port_math.h:229`, `ecu_sched_fire_prime_pulse` `etpu_port.cpp:698`) | **Já portado no estilo MS42** (commits `e009d69`, `dd50dc7`), compilado desligado (`E83_INJ_PADS_VERIFIED`, `etpu_port.cpp:57`; `kPrimeCamLevel`, `:97`). Faltam a correção de altitude e o fator de partida repetida (§1) | Bancada: confirmar pads e nível do came · [adaptador E83] |
| **Injeção de partida** `TI_CST` (CHAP_7 1.2.1.2): por rotação e temperatura da partida, com desativação por contagem de segmentos | `quick_crank_flow_us` `engine/quick_crank.cpp:374`: REQ_FUEL × `kCrankFuelMult`(CLT) (`:22`) × `oem_crank_decay_factor_q8`(voltas) (`:336`, desligado por padrão) | A MS42 usa **rotação** como eixo e a temperatura **da partida** `TCO_ST`. O decaimento por contagem existe no OpenEMS, mas vem desligado | Média · [motor OpenEMS]: ligar e calibrar o decaimento |
| Transição partida → pós-partida com limitação de variação (CHAP_7 1.2.1.2) | Degrau: no crank o fluxo é REQ_FUEL × mult; fora dele, fluxo de marcha × afterstart (`engine/quick_crank.cpp:374`) | **Lacuna.** O pulso salta de um caminho para o outro na saída do crank | Média · [motor OpenEMS] |
| **Pós-partida** `TI_CAST` (CHAP_7 1.2.3.1): por IAT e temperatura da partida, decaimento por **segmentos**, fator de restart | `kAfterstartMultStart`/`kAfterstartDurationMs` (`engine/quick_crank.cpp:32/42`): por CLT, decaimento linear no **tempo** | Por tempo, um motor que pega em rotação baixa recebe menos ciclos de enriquecimento. Falta o eixo de IAT | Média · [motor OpenEMS] |
| Ignição na partida `IGA_ST` (CHAP_6 1.3.1) | `crank_spark_deg` fixo (`engine/engine_calc.cpp:551`) | Sem dependência de CLT ou rotação | Baixa · [motor OpenEMS] |
| **Multispark** (2.2.2.1.4, 2.2.2.2.2): **só em `LV_ES`/`LV_ST`**, CLT < `C_TCO_MAX_MPL`, sem salto de bateria (`LV_VB_JUMP`); carga e pausa calibradas, até depois do PMS, com duração limitada | `engine/engine_calc.cpp:295`: ativo sempre que rpm < `mspark_max_rpm_x10` (teto 1500 rpm, `engine/calibration.h:94`), padrão 2 faíscas extras (`engine/calibration.cpp:153`). Na E83, `mspark_plan` com carga ≥ 3 ms (`firmware/openems_port/etpu_port_math.h:132`) | **Lacuna de calibração e estratégia.** Com os padrões (`engine/calibration.cpp:152-153`), o multispark segue ativo **na marcha lenta** (800 rpm < 1500), também com o motor quente. A MS42 o limita à partida a frio. Custa aquecimento e desgaste de bobina e vela. O adaptador não deve sobrescrever: a decisão de ligar é do motor | Média · [motor OpenEMS]: baixar `mspark_max_rpm_x10` para abaixo da lenta já aproxima o comportamento; o gate por estado e CLT exige mudar o código |

## 3. Carga e combustível

| Função MS42 | OpenEMS | Diferença | Prioridade · onde |
|---|---|---|---|
| Tempo básico `TIB` por rotação e MAF (CHAP_7 1.2.2.1) | VE(rpm, MAP) × MAP × densidade(IAT) × λ alvo, em `calc_fuel_pw_us_default_fast` `engine/fuel_calc.cpp:326`; `map_estimator` | Arquitetura diferente (MAF × speed-density), escolha de projeto | — · [sem hardware] para MAF |
| Tempo total (CHAP_7 1.1.1.2.1): tempo básico com lambda e adaptações, e um fator global que reúne aquecimento, pós-partida, lenta, plena carga, aceleração, proteção do catalisador e redução em desaceleração | `engine/engine_calc.cpp:401-517`: VE × CLT × IAT, trims somados, AE somado em µs, X-τ | O OpenEMS não tem enriquecimento de **plena carga** separado: fica no λ alvo da tabela. Também não tem **proteção do catalisador** `TI_COP` (CHAP_7 1.2.3.4) | `TI_COP` média · [motor OpenEMS]. Plena carga: equivalente via tabela λ |
| Aquecimento `TI_WUP` (CHAP_7 1.2.3.2): depende da carga e rotação e da temperatura atual e da partida | `corr_clt` 1D `engine/fuel_calc.cpp:195` | A MS42 escala o aquecimento pela **carga e rotação** e pela **temperatura da partida**. O OpenEMS só pela CLT | Média · [motor OpenEMS] |
| Tempo morto `TI_ADD_DLY` por tensão (CHAP_7 1.2.3) | `corr_vbatt` `engine/fuel_calc.cpp:218`, mais as correções de pulso pequeno e ΔP | OpenEMS igual ou melhor | — |
| Altitude `TI_FAC_ALTI` (1.2.3.10) | `fuel_set_baro_bar_x100` `engine/fuel_calc.cpp:473` | Em speed-density o MAP já carrega a altitude. Equivalente | — |
| Aceleração por TPS `TI_TPS_AE` (1.2.3.6): por CLT, gradiente de TPS e carga, com re-disparo e decaimento | `calc_ae_pw_from_tpsdot` `engine/fuel_calc.cpp:408` | Equivalente na forma | — |
| Aceleração por carga `TI_MAF_AE` (1.2.3.7) e redução em desaceleração `TI_PUR` (1.2.3.8): filme de parede | X-τ com autocalibração `transient_fuel_xtau_with_autocalib` `engine/xtau_autocalib.cpp:387`; DE (tip-out) dentro de `calc_ae_pw_from_tpsdot` | O OpenEMS modela o filme de forma contínua (X-τ), que é mais geral. **Este é o equivalente real de `TI_PUR`** (não o DFCO, ver §0) | — |
| Transiente com o injetor aberto (2.2.1.1.5): corta cedo se o tempo cai; estende se sobe; **reabre** se o injetor já fechou, acima de um mínimo | E83: a cada PW novo, `fs_etpu_fuel_update_injection_time` (`firmware/openems_port/etpu_port.cpp:415`). O eTPU FUEL encurta o pulso em curso ou gera um pulso adicional, com `injection_time_minimum` e `off_time_minimum` de 200 µs (`firmware/etpu/e83/etpu_init.c:202-203`) | **Já coberto na E83.** Ponto a conferir na bancada: se o pulso adicional soma o tempo morto, como na MS42 | — · bancada |
| Fase SOI/EOI (2.2.1.1.2): início e fim da injeção programados por ângulo | `calc_eoi_lead_deg` `engine/fuel_calc.cpp:794`: EOI por rpm × CLT | O OpenEMS ancora o **fim** da injeção, como a MS42 faz com EOI | — |

## 4. Corte de combustível e reativação

Esta função se espalha por três capítulos: CHAP_5 1.2.5, CHAP_7 1.2.4–1.2.5 e CHAP_2 2.2.1.1.3.

| Função MS42 | OpenEMS | Diferença | Prioridade · onde |
|---|---|---|---|
| Padrão `INH_SWI_IV` / `PAT_INH_IV` (2.2.1.1.3.1, CHAP_7 1.2.4): o maior pedido entre limite de rotação, velocidade, torque e PUC progressivo vira um padrão de corte aplicado na ordem de ignição | Máscara de 4 bits por cilindro (`ecu_sched_set_inj_inhibit_mask`, `engine/ecu_sched.h:149`); rev-limit corta **tudo** (`limp_gating_update` `engine/limp_gating.cpp:136`, histerese em `:155`) | O OpenEMS não tem corte **parcial de combustível** em padrão | Ver o limitador (§8) e o PUC progressivo (abaixo) |
| **Corte progressivo e re-umedecimento** (CHAP_7 1.2.4.1): ao entrar em PUC, cortes parciais antes do corte total; ao voltar a PL, religamento parcial por rotação e marcha | Corte total. Na saída, rampa de PW `fuel_decel_cut_ramp_pw` (`engine/fuel_calc.cpp:650`), com retardo de ignição em rampa | Abordagem diferente para o mesmo solavanco. A MS42 dosa o torque por cilindros; o OpenEMS por quantidade e avanço | Baixa · [motor OpenEMS] |
| **Reativação por cilindro** `TI_ADD_REAC_SCC_[CYL]` (CHAP_7 1.2.5): enquanto o cilindro está cortado, simula o filme que evapora; na volta, injeta um extra (filme + gás residual) que decai por rotação | Na entrada do corte zera o modelo de filme X-τ (`engine/engine_calc.cpp:457`); na saída, rampa **de baixo para cima** | O OpenEMS volta **pobre** de propósito, por conforto. A MS42 volta **rica** no primeiro ciclo para a primeira combustão não falhar. Com o filme zerado, o X-τ reconstrói o filme, mas a rampa reduz a dose | Média · [motor OpenEMS]: medir no motor se há falha na retomada |
| Enriquecimento do catalisador depois do PUC (CHAP_7 1.3.7, "CAT-purge") | Ausente | Repõe o oxigênio armazenado. Só emissões | Baixa · [motor OpenEMS] |

## 5. Lambda

| Função MS42 | OpenEMS | Diferença | Prioridade · onde |
|---|---|---|---|
| Malha fechada por bancada com sonda de banda estreita: salto P, rampa I, atraso (CHAP_7 1.3.4) | STFT PI com banda larga (`engine/fuel_trim.cpp`), atraso de transporte por rpm × MAP (`interp_lambda_delay_3x3`, `:139`) | Sensores diferentes; o OpenEMS segue o alvo λ diretamente | — · [sem hardware] |
| Condições de fechamento e abertura da malha (1.3.1.1) | `post_start_elapsed` `engine/fuel_trim.cpp:324`: CLT, sonda válida, tempo pós-partida; congela em AE | Equivalente | — |
| Adaptação multiplicativa e aditiva por bancada `TI_AD_FAC_MMV`/`TI_AD_ADD_MMV` (1.3.5); a aditiva escala por 1/N (vazamento de ar na lenta) | LTFT multiplicativo **e** aditivo em mapas de células (`engine/fuel_trim.cpp:64/69`) | O OpenEMS é mais fino. Falta o termo 1/N do aditivo, que é exatamente a física de um vazamento | Baixa · [motor OpenEMS] |
| Malha da sonda pós-catalisador (1.3.6) | Ausente | Emissões | Baixa · [sem hardware] |

## 6. Ignição

| Função MS42 | OpenEMS / E83 | Diferença | Prioridade · onde |
|---|---|---|---|
| Básico `IGAB` mais correções somadas (CHAP_6 1.1–1.3) | `calc_total_advance_x10` `engine/ign_calc.cpp:114`: base + IAT + CLT + lenta − anti-jerk − torque − desaceleração | Mesma estrutura aditiva | — |
| IAT e CLT fora da lenta `IGA_TIA_TCO` (1.2.2): **2D** | `calc_ign_iat_correction_x10`/`calc_ign_clt_correction_x10` (`engine/ign_calc.cpp:42/47`), duas curvas 1D somadas | Sem interação IAT × CLT | Baixa · [motor OpenEMS] |
| Correção dinâmica na lenta `IGA_DYN_COR_IS` (1.2.1) | `calc_idle_spark_correction_x10` `engine/ign_calc.cpp:240` | Equivalente | — |
| Anti-jerk `IGA_AJ` (1.2.5) | `calc_antijerk_retard_x10` `engine/ign_calc.cpp:52`, mais o surge de transmissão | Equivalente | — |
| Desaceleração `IGA_PU_PUC` (1.2.6) | `calc_overrun_spark_retard_x10` (`engine/ign_calc.cpp:125`) | Equivalente | — |
| **Limitação de gradiente do avanço** (1.3.3.x): na saída do corte (`LV_REAC`), na interceptação, com anti-jerk, depois de knock, na transição PL → IS, e geral | Ausente: o avanço calculado vai direto ao agendador (`ign_running_advance_x10` `engine/ign_calc.cpp:120` só trata a lâmpada de ponto) | **Lacuna.** Saltos de avanço viram saltos de torque, por exemplo na volta do corte quando o retardo zera | Média · [motor OpenEMS] |
| Retardo de segurança em transiente `IGA_TRA_KNK` (1.2.4) | Ausente (o anti-jerk retarda no tip-in, com outro objetivo) | Ver §7 | — |
| Dwell por tensão e rotação (2.2.2.2.1) | `dwell_ms_x10_from_vbatt_rpm` `engine/ign_calc.cpp:302`: tensão × fator de rpm | Equivalente | — |
| **Watchdog de dwell** proporcional ao dwell pedido (2.2.2.1.3) | OpenEMS: `ecu_sched_dwell_watchdog` `engine/ecu_sched.cpp:863`. E83: vazio (`firmware/openems_port/etpu_port.cpp:664`); o eTPU limita com `dwell_time_max` **fixo em 5 ms** (`firmware/etpu/e83/etpu_init.c:232`) | **Lacuna.** O padrão do OpenEMS a 9 V e 500 rpm pede 4,2 ms × 1,5 = **6,3 ms** (`engine/calibration.cpp:139/149`). O OpenEMS só limita em 8 ms (`kMaxDwellMsX10`, `engine/ign_calc.cpp:302-318`), então os 6,3 ms chegam ao eTPU, acima do teto de 5 ms, justamente na partida com bateria baixa. A AN4907 (seção do SPARK, erro `MAX_DWELL_APPLIED`) diz que, ao atingir `dwell_time_max`, o pulso termina antes do `end_angle`: a faísca saía adiantada, cerca de 1,3 ms (≈4° a 500 rpm). **Resolvido no adaptador** (A1): o teto agora segue o dwell pedido a cada commit. | Feito · [adaptador E83]: `dwell_max_tcr1` (`firmware/openems_port/etpu_port_math.h`), 1,4 × o pedido (o fator do `ecu_sched.cpp` do OpenEMS), folga mínima de 2 ms, limite de 11,2 ms (1,4 × `kMaxDwellTimeMs`). Falta confirmar na bancada o limite térmico da bobina |
| Dwell em rotação baixa `LV_LOW_N` (2.2.2.1.2): checa a cada dente se o dwell começa nos dois próximos | eTPU SPARK agenda por ângulo, com a velocidade estimada pelo CRANK | O eTPU recalcula por dente; equivalente `[não verificado em bancada]` | Baixa · [adaptador E83] |

## 7. Knock

Na E83, a aquisição é eTPU KNOCK em eTPUA[26..31], que dispara o eQADC (`firmware/etpu/e83/etpu_init.c:56`). O caminho até `knock_adc_update` ainda é stub.

| Função MS42 | OpenEMS | Diferença | Prioridade · onde |
|---|---|---|---|
| Janela, amplificação, ruído e limiar por cilindro (CHAP_2 1.1.2.2.x) | Modo 0 conta amostras acima do limiar; modo 1 (`oem_knock_mode`) normalizado com ruído por cilindro (`knock_cycle_complete` `engine/knock.cpp:225`) | O modo 1 é a forma MS42 | — |
| Retardo por **intensidade** em dois níveis e por rotação; recuperação por rotação (CHAP_6 1.4.2) | Passo fixo de 2° (`kRetardStepX10`, `engine/knock.cpp:35`); recuperação de 0,1° depois de 10 ciclos limpos (`:38/42`) | Sem intensidade e sem dependência de rotação | Média · [motor OpenEMS] |
| Limite absoluto por ponto de operação e CLT (1.4.1.5) | Teto fixo de 10° (`kRetardMaxX10`, `engine/knock.cpp:36`) | Sem mapa nem CLT | Baixa · [motor OpenEMS] |
| Limite **relativo** à média dos cilindros `C_IGA_DIF_MAX_MIN_KNK` (1.4.1.4) | Ausente | Evita que um cilindro com sensor ruim divirja demais | Baixa · [motor OpenEMS] |
| **Transiente**: sem avanço de recuperação durante `LV_TRA_KNK_ACT`, com retardo de segurança `IGA_TRA_KNK` (CHAP_6 1.2.4) | Ausente | **Lacuna.** O knock de tip-in é detectado depois que acontece | Média · [motor OpenEMS] |
| Adaptação por cilindro `ID_IGA_AD_[CYL]__N_KNK__MAF_KNK` com um longo conjunto de condições: fora da lenta, sem dinâmica, sem erro de sensor (1.4.4) | Aprendizado por célula e cilindro (`engine/knock.cpp:323`), à taxa `oem_knock_learn_rate` | Faltam as condições de **dinâmica** (rotação e TPS) para aprender só em regime | Baixa · [motor OpenEMS] |
| Modo de emergência com sensor, came ou virabrequim em falha (1.4.1.1/1.4.3) | Sensor morto congela retardo e aprendizado (`knock_sensor_dead`, `engine/knock.cpp:362`) | A MS42 aplica um retardo de segurança; o OpenEMS **congela** | Média · [motor OpenEMS] |

## 8. Limite de rotação e de velocidade (CHAP_9 6–7)

| Função MS42 | OpenEMS | Diferença | Prioridade · onde |
|---|---|---|---|
| Corte **progressivo** de combustível acima de um limiar, aumentando com o tempo; corte **imediato** acima de um segundo limiar; retomada progressiva | Corte total de combustível com histerese (`engine/limp_gating.cpp:155`). Pulo de faísca progressivo abaixo do teto (`engine/engine_calc.cpp:322`), desligado por padrão (`spark_skip_window_rpm_x10 = 0`). Teto suave via ETB (`engine/torque_manager.cpp:348`) | A máscara do pulo vai só à ignição (`engine/limp_gating.cpp:330-336`): o pulo de **faísca** com injeção mantida manda combustível cru ao escape, ruim para o catalisador. A MS42 pula **combustível**. O ETB cobre o caso comum | Média · [motor OpenEMS]: preferir padrão de injeção ao pulo de faísca |
| Limite reduzido **com o veículo parado** (`LV_N_MAX_FCUT`, proteção do catalisador) | Ausente | Precisa da velocidade (CAN) | Baixa · [motor OpenEMS] |
| Limite reduzido por **falha** (ISA, TPS + MAF, velocidade, virabrequim) | Limp a 3000 rpm com falha de MAP, CLT, óleo ou sobretemperatura (`kLimpRpmLimit_x10`, `engine/engine_calc.h:11`; `engine/engine_calc.cpp:271`) | Mesma ideia, conjunto de falhas diferente | — |
| Limite de velocidade do veículo (CHAP_9 7) | Ausente no motor; `torque_manager` lê a velocidade por CAN | Recurso de veículo | Baixa |

## 9. Marcha lenta (CHAP_8)

A MS42 atua uma válvula ISA. O OpenEMS atua a borboleta eletrônica (`torque_manager`).

| Função MS42 | OpenEMS | Diferença | Prioridade · onde |
|---|---|---|---|
| Pré-controle `ISAPWM` por CLT, marcha engatada, A/C, aquecimento de catalisador (1.2–1.5) | Piso do integrador mais somas fixas para ventoinha, marcha e A/C (`engine/torque_manager.cpp:657`) | Equivalente simplificado | — |
| Dashpot `ISAPWM_DHP` (1.6) | Dashpot por curva, com τ (`engine/torque_manager.cpp:698`) | Equivalente | — |
| Regulador PID com limites de I e D (1.7) | **Só I** no ar, em passos, com banda morta de ±5 rpm (`engine/torque_manager.cpp:657`). A malha rápida é a de ignição (`calc_idle_spark_correction_x10`, `engine/ign_calc.cpp:240`) | O ar não tem P nem D, mas a correção por ignição compensa degraus de carga no curto prazo. Na MS42 o D também entra no PUC (`ISAPWM_D_IS`) | Média · [motor OpenEMS] |
| **Adaptação** da lenta, gravada (1.8, 1.10) | O integrador parte da abertura de partida a cada start (`engine/torque_manager.cpp:593`) e não é gravado | Cada partida reaprende do zero | Média · [motor OpenEMS]; na E83 depende da NVM |
| Antecipação do A/C: liga a correção de ar **antes** de engatar o compressor (CHAP_9 2, `LV_RLY_ACCOUT_CTRL`) | `torque_idle_set_ac_load` (`engine/torque_manager.cpp:188`) soma ar quando o A/C está ligado; o relé do compressor não é do ECU; na E83 `ac_request_*` é stub | Sem atraso de engate | Baixa · [sem hardware] até a matriz de pinos |
| Correção por carga elétrica `ISAPWM_EL_LOAD` (1.13) | Ausente | — | Baixa · [motor OpenEMS] |

## 10. Auxiliares no alcance

| Função MS42 | OpenEMS | Diferença | Prioridade · onde |
|---|---|---|---|
| Bomba: prime de alguns segundos na energização; desliga com atraso depois de desligar a chave | `run_pump_control` `engine/auxiliaries.cpp:459`: prime de 2 s (`kPumpPrimeMs`, `:60`), liga com rpm > 0, desliga 2 s depois de parar (`:63`) | Equivalente | — · E83: GPIO da bomba pendente (matriz de pinos) |
| Ventoinhas: duas saídas, três velocidades, CLT + A/C + velocidade + pressão do A/C (CHAP_9 5) | `run_fan_control` `engine/auxiliaries.cpp:413`: dois relés com histerese, mais PWM por CLT | Sem pressão do A/C nem velocidade | Baixa · [sem hardware] |
| Coletor variável `LV_VIM` (CHAP_9 3) | Ausente | Só se o motor-alvo tiver | — · [sem hardware] |
| VANOS (fora deste FR) | `engine/auxiliaries.cpp:327`, malha do came | — | — |

## 11. Resumo: lacunas priorizadas

**O que pode ser feito neste repo, no adaptador E83:**

| # | Lacuna | Seção | Prioridade |
|---|---|---|---|
| A1 | ~~`dwell_time_max` fixo em 5 ms abaixo do dwell de partida com bateria baixa (6,3 ms a 9 V e 500 rpm): a faísca saía adiantada~~. **Feito:** teto proporcional ao dwell pedido (1,4×, folga de 2 ms, limite de 11,2 ms). Falta o limite térmico da bobina na bancada | §6 | Feita |
| A2 | Prime: ligar só depois de confirmar na bancada os pads dos injetores, o nível do came e o eMIOS 15 | §2 | Alta (bancada) |
| A3 | Reset com motor girando: comportamento do sync e do `quick_crank` | §1 | Baixa |

**O que exige mudar o OpenEMS (decisão do usuário):**

| # | Lacuna | Seção | Prioridade |
|---|---|---|---|
| M1 | Partida abortada (`LV_ST_ES`): continuar o decaimento e reduzir o prime em partidas repetidas | §1 | **Alta** |
| M2 | Transição partida → marcha sem degrau (`IP_TI_LGRD_AST__TCO`) | §2 | Média |
| M3 | Pós-partida e decaimento de partida por **ciclos**, e não por tempo; eixo de temperatura da partida `TCO_ST`; ligar `oem_crank_decay` | §2 | Média |
| M4 | Aquecimento 2D (carga × CLT, com `TCO_ST`) | §3 | Média |
| M5 | Limitação de gradiente do avanço (saída do corte, PL → IS) | §6 | Média |
| M6 | Knock: retardo de transiente (`IGA_TRA_KNK`), passo por intensidade e rotação, retardo de segurança com sensor em falha | §7 | Média |
| M7 | Marcha lenta com P/D e adaptação gravada | §9 | Média |
| M8 | Saída do DFCO por gradiente de rotação; função de interceptação | §1 | Média |
| M9 | Reativação rica por cilindro depois do corte (ou medir se a rampa pobre falha) | §4 | Média |
| M10 | Limitador por padrão de injeção, e não por pulo de faísca | §8 | Média |
| M11 | Corrigir os rótulos "MS42 §" errados e o `TI_PUR` trocado (§0) | §0 | Baixa (higiene) |
| M12 | Multispark só na partida e a frio (MS42 `LV_ES`/`LV_ST` + `C_TCO_MAX_MPL`). Hoje fica ativo na lenta; calibração imediata: `mspark_max_rpm_x10` | §2 | Média |
| M13 | Proteção do catalisador `TI_COP`, CAT-purge, limite com veículo parado | §3, §4, §8 | Baixa |

**Onde o OpenEMS é igual ou melhor:**
- tempo morto, ΔP e pulso pequeno;
- modelo de filme X-τ contínuo com autocalibração;
- LTFT em mapa (multiplicativo e aditivo);
- gates do DFCO por MAP e marcha;
- proteções de óleo, trilho e duty do injetor;
- ruído de knock normalizado por cilindro (modo 1);
- dwell 2D;
- dashpot.

**Já coberto na E83, no estilo MS42:**
- primeira injeção por grupo, pelo nível do came, no evento de sync (compilada desligada até a bancada);
- correção de PW em voo com pós-injeção (2.2.1.1.5) pelo eTPU FUEL.
