# Planejamento técnico (v2)

O planejamento completo e auditado contra os manuais da NXP está neste repositório em:

**[`public/assets/aistudio/planejamento_baremetal_mpc5565_e83_v2_8ca42f3e.md`](../public/assets/aistudio/planejamento_baremetal_mpc5565_e83_v2_8ca42f3e.md)** (~60 KB)

> Motivo da localização atual: o arquivo veio do export do AI Studio. A cópia canônica em `docs/` será consolidada quando a reorganização dos assets for concluída (ver [STRUCTURE.md](STRUCTURE.md)).

## Resumo das decisões críticas (2026-12-20)

### Portões de hardware do eTPU1

1. **CRANK** → canal **eTPUA[0]** (único com lógica de ângulo / EAC no eTPU1).
2. **KNOCK** (modo trigger) → apenas **eTPUA[26..31]** (roteáveis ao eQADC via `SIU_ETISR`).
3. FUEL ×4 e SPARK ×4 devem coincidir com os pads dos drivers da placa.

### Imagem eTPU

- Usar **AN4907** pasta *ETPU configuration* (eTPU1), **não** *ETPU2 configuration*.
- Tamanho real: **9172 B** (cabe nos 12 KB da SCM).
- `FS_ETPU_ARCHITECTURE ETPU`, entry table `0x0000`, MISC `0xc46871a4`.

### TCR1 no eTPU1

- `TCR1 = f_sys / 2 / prescaler`.
- Prescaler em **TBCR**, não no ECR.
- `TCR1CS_DIV1` não existe no eTPU1.

### Boot / Flash

- `RCHW = 0x005A` (Book E, WTE=0).
- Não reescrever a TLB do BAM no boot pela Flash.
- Censura: `0x00FF_FDE0` / `0x00FF_FDE2` — se ≠ `0x55AA` com boot interno, Nexus fica desligado.
- `FLASH_BIUCR` só pode ser escrito a partir da SRAM (`.ramfunc`).

### Toolchain

- Book E + GCC 13 mainline (`-mcpu=8548 -msoft-float`).
- Soft-float: custo zero no código atual do OpenEMS.

### Próximo passo bloqueante no eTPU

Reescrever `etpu_init.c` a partir do `etpu_gct.c` da **AN4908**, não remendar o código que herda macros/campos inexistentes nos `*_auto.h` do eTPU1.

---

Ver também: [STRUCTURE.md](STRUCTURE.md) · [README principal](../README.md)
