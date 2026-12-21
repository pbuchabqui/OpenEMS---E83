# Estrutura do repositório (alvo)

```
OpenEMS---E83/
├── README.md
├── LICENSE                          # a definir
├── docs/
│   ├── README.md                    # índice da documentação
│   ├── STRUCTURE.md                 # este arquivo
│   ├── planejamento.md              # planejamento técnico completo (v2)
│   └── pinout/                      # (futuro) matriz de continuidade
├── firmware/
│   ├── mpc5565/                     # boot, clock, flash, linker, check.sh
│   │   ├── crt0.S
│   │   ├── mpc5565_e83.ld
│   │   ├── boot_defs.h
│   │   ├── clock.c / clock.h
│   │   ├── flash_biu.c / flash_biu.h
│   │   ├── rt.c
│   │   ├── check.sh
│   │   └── e200z6_mnemonics.txt
│   ├── etpu1/                       # headers gerados AN4907 (DO NOT EDIT)
│   │   ├── ORIGEM.txt
│   │   ├── etpu_set.h
│   │   ├── etpu_*_auto.h
│   │   └── typedefs.h
│   └── etpu/                        # (futuro) lib + init específico E83
│       ├── lib/                     # etpu_util, crank, cam, fuel, spark, knock
│       └── e83/                     # etpu_init.c específico da placa
├── tools/                           # (futuro) scripts host-test, disasm
└── public/assets/aistudio/          # legado AI Studio (fontes eTPU + PDF)
```

## Estado atual da migração

| Item | Status |
|------|--------|
| `docs/planejamento.md` | ✅ movido / copiado |
| `firmware/mpc5565/` | ✅ estável |
| `firmware/etpu1/` | ✅ headers + imagem no lugar certo |
| Fontes `.c` da lib eTPU | ainda em `public/assets/aistudio/` (hash no nome) |
| Scaffold React (AI Studio) | permanece no root; não faz parte do firmware |

## Convenções

- **NXP / Freescale**: arquivos com aviso `DO NOT EDIT` e `All Rights Reserved` ficam em `firmware/etpu1/` (headers) e, no futuro, em `firmware/etpu/lib/`.
- **Código próprio**: tudo o mais em `firmware/mpc5565/` e (futuro) `firmware/etpu/e83/`.
- O `check.sh` ainda referencia `public/assets/aistudio/` para os `.c` da biblioteca. Quando os fontes forem copiados para `firmware/etpu/lib/`, o script será atualizado.
