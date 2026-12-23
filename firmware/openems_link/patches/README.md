# Patches sobre o OpenEMS

Mudanças no motor OpenEMS usadas só pela E83. O `link_openems.sh` aplica os `*.patch` deste diretório, em ordem de
nome, sobre o `git archive` do commit fixo (`../OPENEMS_COMMIT`), falha se algum não aplicar e, havendo patch, roda a
suíte de host do próprio OpenEMS. O repositório original do OpenEMS não é alterado.

- `0001-partida-repetida-prime.patch`: prime reduzido e decaimento de partida continuado depois de uma tentativa que não
  pegou (M1 da comparação com a MS42). Desligado por padrão (page0[446] e [447]).
- `0002-clt-em-falha-estimada.patch`: com o sensor de água em falha, a CLT é estimada (última válida ou IAT, subindo até
  90 °C com o motor girando) em vez de 90 °C fixo (M14). Sempre ativo; só age em falha.
- `0003-transicao-partida-marcha.patch`: na saída da partida, a razão entre o pulso de partida e o de marcha vai a 1,0
  em N voltas (M2). Desligado por padrão (page0[448]).
- `0004-pos-partida-por-voltas.patch`: o enriquecimento pós-partida decai por voltas em vez de tempo (M3, em parte).
  Desligado por padrão (page0[449]).
- `0005-clt-em-falha-sem-aprendizado.patch`: com o sensor de água em falha, LTFT, LEARN e X-τ não aprendem; o STFT segue e é
  zerado na volta do sensor (M17). Sempre ativo; só age em falha.
- `0006-map-iat-em-falha-sem-aprendizado.patch`: o mesmo bloqueio para MAP e IAT em falha (M18); o STFT só é zerado quando o
  último dos três sensores volta. Sempre ativo.
- `0007-iat-amostra-fora-de-faixa.patch`: amostra de IAT fora de faixa não entra na média; sem leitura boa publica o substituto de
  25 °C. Sempre ativo.
- `0008-pedal-no-fundo-bloqueia-prime.patch`: com o pedal no limiar de desafogar, o prime é descartado mesmo antes de haver rpm
  (M16). O corte da injeção normal continua só na partida. Sempre ativo.
- `0009-falha-de-ignicao-por-janelas.patch`: o detector de falha de ignição passa a comparar janelas de 60° que terminam no
  PMS (perda de velocidade no curso de cada cilindro contra a do curso 360° antes, nos mesmos dentes). O critério antigo,
  contra o período previsto, nunca disparava. Sempre ativo; limiar provisório, sem dados de motor.
- `0010-saida-do-corte-por-queda-de-rotacao.patch`: o corte de desaceleração termina antes da rotação de saída quando a
  rotação cai depressa (M8, em parte; sem a função de interceptação). Desligado por padrão (page0[450]).
- `0011-partida-so-conta-combustivel-que-saiu.patch`: a partida repetida (0001) só trata a tentativa como abastecida se o
  agendador aceitou o prime ou está de fato injetando (M20). Sem efeito no STM32.

Formato: `diff -u` com caminhos `a/` e `b/` (`patch -p1 -F0`).
