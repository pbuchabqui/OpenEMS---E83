#!/bin/bash
# Gera a imagem de bancada (SRAM, boot serial do BAM). NAO executada em chip. Ver docs/bancada.md, etapa 3.
#   E83_XTAL_HZ=<cristal medido em Hz> [UART_PADS=1] [TRAP_HANG=1] [BUILD_DIR=dir] ./build_bancada.sh
# Sem valor padrao para o cristal. UART_PADS=1 so depois de confirmar TXDA/RXDA na placa.
set -eu
cd "$(dirname "$0")"
: "${E83_XTAL_HZ:?defina E83_XTAL_HZ com a frequencia MEDIDA do cristal, em Hz}"
CC=${CC_PPC:-powerpc-linux-gnu-gcc-13}
OBJCOPY=${OBJCOPY_PPC:-powerpc-linux-gnu-objcopy}
NM=${NM_PPC:-powerpc-linux-gnu-nm}
OUT=${BUILD_DIR:-/tmp/e83-build}/bancada
rm -rf "$OUT"; mkdir -p "$OUT"
ARCH="-mcpu=8548 -msoft-float -msdata=none -ffreestanding -fno-pic -O2 -g0"
DEF="-DE83_XTAL_HZ=${E83_XTAL_HZ}u -DE83_UART_PADS_VERIFIED=${UART_PADS:-0}"
HANG=""; [ "${TRAP_HANG:-0}" = 1 ] && HANG=-DE83_TRAP_HANG

"$CC" $ARCH -Wa,-mregnames -x assembler-with-cpp -I. -DE83_RAM_BOOT $HANG -c crt0.S -o "$OUT/crt0.o"
"$CC" $ARCH -std=c99 -Wall -Wextra -Werror -fno-builtin -fno-tree-loop-distribute-patterns -c rt.c -o "$OUT/rt.o"
objs="$OUT/crt0.o $OUT/rt.o"
for n in bancada_main bancada clock intc timebase watchdog sysinfo uart boot_entry; do
    "$CC" $ARCH -std=c99 -Wall -Wextra -Werror -I. $DEF -c $n.c -o "$OUT/$n.o"
    objs="$objs $OUT/$n.o"
done
"$CC" $ARCH -nostdlib -nostartfiles -static -no-pie -Wl,--build-id=none -Wl,--orphan-handling=error \
    -T mpc5565_e83_ram.ld -Wl,--no-undefined -Wl,-Map,"$OUT/e83_bancada.map" $objs -lgcc -o "$OUT/e83_bancada.elf"
"$OBJCOPY" -O binary "$OUT/e83_bancada.elf" "$OUT/e83_bancada.bin"

echo "imagem: $OUT/e83_bancada.bin"
echo "carga e entrada: 0x40000000, VLE = 0, $(stat -c %s "$OUT/e83_bancada.bin") bytes"
echo "e83_bancada_status em 0x$("$NM" "$OUT/e83_bancada.elf" | awk '$3 == "e83_bancada_status" { print $1 }')"
[ "${UART_PADS:-0}" = 1 ] || echo "AVISO: E83_UART_PADS_VERIFIED=0, a imagem nao fala pela serial"
