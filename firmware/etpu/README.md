# eTPU — Engine Control (AN4907 / AN4908)

```
etpu/
  ORIGEM.txt     mapeamento dos fontes NXP
  lib/           API C da biblioteca eTPU (Freescale/NXP) — canônico
  e83/           inicialização específica da placa E83 — canônico
```

Headers gerados (`*_auto.h`, `etpu_set.h`) ficam em `../etpu1/`.

**Não editar** os arquivos NXP em `lib/` (copyright Freescale/NXP).
Código próprio da E83: `e83/` e `lib/knock_filter.c`.

O `firmware/mpc5565/check.sh` usa **somente** estes caminhos.
