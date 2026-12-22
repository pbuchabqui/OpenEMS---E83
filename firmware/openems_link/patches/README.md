# Patches sobre o OpenEMS

Mudanças no motor OpenEMS usadas só pela E83. O `link_openems.sh` aplica os `*.patch` deste diretório, em ordem de
nome, sobre o `git archive` do commit fixo (`../OPENEMS_COMMIT`), falha se algum não aplicar e, havendo patch, roda a
suíte de host do próprio OpenEMS. O repositório original do OpenEMS não é alterado.

- `0001-partida-repetida-prime.patch`: prime reduzido e decaimento de partida continuado depois de uma tentativa que não
  pegou (M1 da comparação com a MS42). Desligado por padrão (page0[446] e [447]).
- `0002-clt-em-falha-estimada.patch`: com o sensor de água em falha, a CLT é estimada (última válida ou IAT, subindo até
  90 °C com o motor girando) em vez de 90 °C fixo (M14). Sempre ativo; só age em falha.
- `0003-transicao-partida-marcha.patch`: na saída da partida, a diferença entre o pulso de partida e o de marcha vai a zero
  em N voltas (M2). Desligado por padrão (page0[448]).
- `0004-pos-partida-por-voltas.patch`: o enriquecimento pós-partida decai por voltas em vez de tempo (M3, em parte).
  Desligado por padrão (page0[449]).

Formato: `diff -u` com caminhos `a/` e `b/` (`patch -p1 -F0`).
