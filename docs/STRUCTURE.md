# Estrutura do repositório

```
OpenEMS---E83/
├── README.md
├── docs/
│   ├── README.md
│   ├── STRUCTURE.md
│   └── planejamento.md
├── firmware/
│   ├── mpc5565/          # boot, clock, flash, linker, check.sh
│   ├── etpu1/            # headers gerados AN4907 (DO NOT EDIT)
│   └── etpu/
│       ├── ORIGEM.txt
│       ├── README.md
│       ├── lib/          # API C NXP (canônico; versionado no git)
│       └── e83/          # etpu_init.c da placa (canônico)
└── public/assets/aistudio/  # plano completo + legado AI Studio (fontes não usados pelo build)
```

## Fontes eTPU canônicos

| Caminho | Conteúdo |
|---------|----------|
| `firmware/etpu/lib/` | Biblioteca AN4907 (API `.c`/`.h`) + `knock_filter.c` |
| `firmware/etpu/e83/` | `etpu_init.c` específico da E83 |
| `firmware/etpu1/` | `*_auto.h`, `etpu_set.h`, imagem (DO NOT EDIT) |

O `check.sh` **só** lê `firmware/etpu/lib` e `firmware/etpu/e83`. Não há fallback para `public/assets/aistudio/`.

## Convenções

- **NXP / Freescale** (`DO NOT EDIT`): `firmware/etpu1/`, `firmware/etpu/lib/` (exceto `knock_filter.c`)
- **Código próprio**: `firmware/mpc5565/`, `firmware/etpu/e83/`, `knock_filter.c`
