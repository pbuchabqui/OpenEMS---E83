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
│   │   └── tools/        # ferramentas do PC: backup/gravação de bancada (BAM) e backup pela OBD (diagnóstico)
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

## Caminhos de backup (`firmware/mpc5565/tools/`)

Dois caminhos independentes para tirar a Flash antes de qualquer gravação. **Nada testado em ECU real.**

- **Bancada (BAM):** `bam_load.py` sobe o leitor para a SRAM pelo BAM e o executa; `le_flash.py` puxa a Flash e o shadow pelo protocolo do leitor (`S`/`I`/`R`). `bam_flash_sender.py` grava/apaga (atrás de portões desligados por padrão). Barra o shadow.
- **OBD (diagnóstico):** `obd_probe.py` faz o primeiro contato **só leitura** (escuta o barramento, pede o seed; não grava). `obd_backup.py` sobe o **mesmo** leitor pelo carregador de fábrica GMLAN e puxa a Flash pela OBD — lê pelo núcleo, então contorna a senha de censura. Camada própria: `isotp.py` (ISO-TP), `uds.py` (UDS), `gm_prog.py` (subir/executar o kernel). O leitor religado para esse endereço sai de `build_leitor_obd.sh`.

O seed/key de diagnóstico e os dumps **não entram no git** (ver `docs/bancada.md`). `obd_backup.py`/`obd_probe.py` recebem a senha por `--key-file`, de um diretório privado.

## Convenções

- **NXP / Freescale** (`DO NOT EDIT`): `firmware/etpu1/`, `firmware/etpu/lib/` (exceto `knock_filter.c`)
- **Código próprio**: `firmware/mpc5565/`, `firmware/etpu/e83/`, `knock_filter.c`
