# Estrutura do repositório (alvo)

```
OpenEMS---E83/
├── README.md
├── LICENSE                          # a definir
├── docs/
│   ├── README.md
│   ├── STRUCTURE.md                 # este arquivo
│   ├── planejamento.md
│   └── pinout/                      # (futuro)
├── firmware/
│   ├── mpc5565/                     # boot, clock, flash, linker, check.sh
│   ├── etpu1/                       # headers gerados AN4907 (DO NOT EDIT)
│   └── etpu/
│       ├── ORIGEM.txt
│       ├── README.md
│       ├── lib/                     # API C NXP (após ./tools/sync_etpu_lib.sh)
│       └── e83/                     # etpu_init.c específico E83
├── tools/
│   └── sync_etpu_lib.sh             # copia aistudio → firmware/etpu
└── public/assets/aistudio/          # legado AI Studio (fontes com hash)
```

## Estado atual da migração

| Item | Status |
|------|--------|
| `docs/` | ✅ |
| `firmware/mpc5565/` | ✅ estável |
| `firmware/etpu1/` | ✅ headers + imagem |
| `firmware/etpu/` layout + ORIGEM | ✅ |
| `firmware/etpu/lib/` fontes NXP | ⏳ rodar `./tools/sync_etpu_lib.sh` |
| `knock_filter.c` | ✅ em `firmware/etpu/lib/` |
| Scaffold React | permanece no root |

## Como popular `firmware/etpu/lib/`

Na raiz do repositório:

```bash
chmod +x tools/sync_etpu_lib.sh
./tools/sync_etpu_lib.sh
```

Isso remove o sufixo de hash dos arquivos exportados pelo AI Studio e coloca
nomes canônicos (`etpu_cam.c`, `etpu_util.h`, etc.).

## Convenções

- **NXP / Freescale** (`DO NOT EDIT`): `firmware/etpu1/` e `firmware/etpu/lib/`
- **Código próprio E83**: `firmware/mpc5565/`, `firmware/etpu/e83/`, `knock_filter.c`
- O `check.sh` ainda aceita fontes em `public/assets/aistudio/` (fallback) e
  prefere `firmware/etpu/lib` + `firmware/etpu/e83` quando existirem.
