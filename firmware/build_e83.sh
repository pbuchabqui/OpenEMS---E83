#!/bin/bash
# Gera as imagens de gravar da E83, app e bootloader, para o cristal MEDIDO. NADA disso rodou em chip.
#   OPENEMS_DIR=/caminho/do/OpenEMS E83_XTAL_HZ=<Hz nominal> CAN_PADS=1 WRITE_VERIFIED=1 ERASE_VERIFIED=1 \
#       [UART_PADS=1] ./build_e83.sh
# Roda toda a verificacao do link_openems.sh com esse cristal (alguns minutos). Saida em firmware/build/e83/, so se tudo
# passar. Cada portao so vai a 1 depois de confirmado na placa (docs/bancada.md); sem os tres primeiros o bootloader
# nao conseguiria se atualizar, entao nada e gerado.
set -u
cd "$(dirname "$0")" || exit 1
die() { echo "build-e83: $*" >&2; exit 1; }
CC=${CC_PPC:-powerpc-linux-gnu-gcc-13}
OBJDUMP=${OBJDUMP_PPC:-powerpc-linux-gnu-objdump}
OUT="$PWD/build/e83"
WORK="${BUILD_DIR:-/tmp/e83-build-gravacao}"

# Imagem de uma rodada anterior nao pode ser confundida com a desta.
rm -f "$OUT"/e83_app_*.bin "$OUT"/e83_bootloader_*.bin "$OUT/manifesto.txt"

X=${E83_XTAL_HZ:-}
[ -n "$X" ] || die "defina E83_XTAL_HZ com a frequencia do cristal medido na placa, em Hz. Nao ha valor padrao"
[[ "$X" =~ ^[1-9][0-9]{0,8}$ ]] || die "E83_XTAL_HZ='$X' invalido: so digitos, em Hz (ex.: 16000000)"
for g in CAN_PADS UART_PADS WRITE_VERIFIED ERASE_VERIFIED; do
    case "${!g:-0}" in 0|1) ;; *) die "$g='${!g}' invalido: use 0 ou 1" ;; esac
done
command -v "$CC" > /dev/null || die "$CC ausente"
if ! err=$("$CC" -std=c99 -fsyntax-only -Impc5565 -DE83_XTAL_HZ="${X}u" mpc5565/clock.c 2>&1); then
    echo "$err" | grep -o 'static assertion failed.*' >&2
    die "cristal de $X Hz recusado pelo clock.h. Use o valor NOMINAL, nao a leitura do instrumento: 7999850 medido e 8000000. Com 80 MHz de sistema passam 8, 10, 16 e 20 MHz; outro cristal exige rever o clock"
fi
falta=""
for g in CAN_PADS WRITE_VERIFIED ERASE_VERIFIED; do [ "${!g:-0}" = 1 ] || falta="$falta $g"; done
[ -z "$falta" ] || die "falta confirmar na placa e passar =1:$falta. Sem isso o bootloader em L0 nunca aceitaria uma atualizacao"
[ -n "${OPENEMS_DIR:-}" ] || die "defina OPENEMS_DIR com o caminho do repositorio OpenEMS"

echo "build-e83: cristal $X Hz; verificando e compilando (alguns minutos)..."
rm -rf "$WORK"; mkdir -p "$WORK" "$OUT" || exit 1
E83_XTAL_HZ=$X CAN_PADS=1 UART_PADS=${UART_PADS:-0} BUILD_DIR="$WORK" openems_link/link_openems.sh > "$WORK/link.log" 2>&1 \
    && grep -q '^link-openems: OK' "$WORK/link.log" \
    || { grep -E 'FALHA|FAIL ' "$WORK/link.log" | head -5 >&2; die "a verificacao falhou (log: $WORK/link.log)"; }
E83_XTAL_HZ=$X CAN_PADS=1 WRITE_VERIFIED=1 ERASE_VERIFIED=1 BUILD_DIR="$WORK/boot" mpc5565/build_bootloader.sh \
    > "$WORK/boot.log" 2>&1 || die "o bootloader nao compilou (log: $WORK/boot.log)"

# O cristal so aparece no binario como MFD, na escrita do SYNCR (clock.c, passo 2c): confere nas duas imagens.
want=$(( ((80000000 / X - 4) << 7) | 8 ))
app_elf="$WORK/openems_link/e83_openems.elf"; boot_elf="$WORK/boot/bootloader/e83_bootloader.elf"
for elf in "$app_elf" "$boot_elf"; do
    n=$("$OBJDUMP" -d -M raw --no-show-raw-insn "$elf" \
        | awk '/<e83_clock_init>:/ { p = 1; next } p && /^$/ { exit } p' | grep -cE "oris +r[0-9]+,r[0-9]+,$want\$")
    [ "$n" = 1 ] || die "$(basename "$elf"): o MFD de $X Hz nao esta no binario; nada foi gerado"
done
app="$WORK/openems_link/e83_openems_app.bin"; boot="$WORK/boot/bootloader/e83_bootloader.bin"
[ $(( $(stat -c %s "$boot") % 8 )) = 0 ] || die "bootloader com tamanho que nao e multiplo de 8"

commit=$(git rev-parse HEAD)$([ -z "$(git status --porcelain)" ] || echo " + mudancas nao commitadas")
ab="e83_app_${X}hz.bin"; bb="e83_bootloader_${X}hz.bin"
cp "$app" "$OUT/$ab" && cp "$boot" "$OUT/$bb" || { rm -f "$OUT/$ab" "$OUT/$bb"; die "copia para $OUT falhou"; }
{
    echo "Imagens da E83 para cristal de $X Hz. NUNCA rodaram em chip: seguir docs/bancada.md."
    echo
    echo "$bb  gravar em 0x00000000 (L0), uma vez, por BAM/JTAG"
    echo "$ab  gravar em 0x00040000 (M0), pelo CAN: tools/boot_can_update.py"
    echo
    echo "Portoes ligados: CAN_PADS WRITE_VERIFIED ERASE_VERIFIED$([ "${UART_PADS:-0}" = 0 ] || echo ' UART_PADS')"
    echo "Sempre desligados aqui: sensores analogicos, bicos, apagamento da NVM$([ "${UART_PADS:-0}" = 1 ] || echo '; e a serial (UART_PADS=0)')"
    echo "E83: $commit"
    echo "OpenEMS: ${OPENEMS_COMMIT:-$(cat openems_link/OPENEMS_COMMIT)} + patches"
    echo
    (cd "$OUT" && sha256sum "$bb" "$ab")
} > "$OUT/manifesto.txt"
cat "$OUT/manifesto.txt"
echo "build-e83: OK, em $OUT"
