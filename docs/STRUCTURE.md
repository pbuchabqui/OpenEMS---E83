# Estrutura do repositório

```
OpenEMS---E83/
├── README.md
├── docs/
│   ├── README.md
│   ├── STRUCTURE.md
│   ├── comparacao_openems_ms42.md
│   └── planejamento.md
├── firmware/
│   ├── mpc5565/          # boot, clock, flash, INTC, base de tempo, watchdog, ID do chip, driver da NVM, linker, check.sh
│   ├── openems_link/     # teste de link do OpenEMS (commit fixo) com stubs
│   ├── openems_port/     # adaptador eTPU do agendador/CKP do OpenEMS, log de registros da NVM
│   ├── openems_main/     # main do OpenEMS portado (linkado, não executável)
│   ├── etpu1/            # headers gerados AN4907 (DO NOT EDIT)
│   └── etpu/
│       ├── ORIGEM.txt
│       ├── README.md
│       ├── lib/          # API C NXP (canônico; versionado no git)
│       └── e83/          # etpu_init.c da placa (canônico)
└── public/assets/aistudio/  # plano completo + PDF de análise (export AI Studio)
```

## Fontes eTPU canônicos

| Caminho | Conteúdo |
|---------|----------|
| `firmware/etpu/lib/` | Biblioteca AN4907 (API `.c`/`.h`) + `knock_filter.c` |
| `firmware/etpu/e83/` | `etpu_init.c` específico da E83 |
| `firmware/etpu1/` | `*_auto.h`, `etpu_set.h`, imagem (DO NOT EDIT) |

O `check.sh` lê os fontes eTPU só de `firmware/etpu/lib` e `firmware/etpu/e83`.

## Convenções

- **NXP / Freescale** (`DO NOT EDIT`): `firmware/etpu1/`, `firmware/etpu/lib/` (exceto `knock_filter.c`)
- **Código próprio**: `firmware/mpc5565/`, `firmware/etpu/e83/`, `knock_filter.c`
