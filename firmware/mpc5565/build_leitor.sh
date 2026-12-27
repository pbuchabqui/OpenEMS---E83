#!/bin/bash
# Gera a imagem de LEITURA da Flash para backup (SRAM, boot serial; leitor.h). NAO executada em chip. docs/bancada.md, 2.2.
#   E83_XTAL_HZ=<cristal medido em Hz> [UART_PADS=1] [CAN_PADS=1 OPENEMS_DIR=/caminho/do/OpenEMS] [BUILD_DIR=dir] ./build_leitor.sh
# Ligar o portao do caminho por onde o bam_load.py conseguiu carregar (a carga ja confirma os pinos), ou os dois.
# OPENEMS_DIR so para o CAN: de la sai o hal/can.h, no commit fixo.
set -eu
cd "$(dirname "$0")"
: "${E83_XTAL_HZ:?defina E83_XTAL_HZ com a frequencia MEDIDA do cristal, em Hz}"
CAN=${CAN_PADS:-0}; UART=${UART_PADS:-0}
[ "$CAN" = 1 ] || [ "$UART" = 1 ] || { echo "build-leitor: ligue UART_PADS=1 e/ou CAN_PADS=1; sem nenhum a imagem seria muda"; exit 1; }
CC=${CC_PPC:-powerpc-linux-gnu-gcc-13}
CXX=${CXX_PPC:-powerpc-linux-gnu-g++-13}
OBJCOPY=${OBJCOPY_PPC:-powerpc-linux-gnu-objcopy}
OUT=${BUILD_DIR:-/tmp/e83-build}/leitor
rm -rf "$OUT"; mkdir -p "$OUT/oe"
ARCH="-mcpu=8548 -msoft-float -msdata=none -ffreestanding -fno-pic -O2 -g0"
DEF="-DE83_XTAL_HZ=${E83_XTAL_HZ}u -DE83_UART_PADS_VERIFIED=$UART -DE83_CAN_PADS_VERIFIED=$CAN"

"$CC" $ARCH -Wa,-mregnames -x assembler-with-cpp -I. -DE83_RAM_BOOT -c crt0.S -o "$OUT/crt0.o"
"$CC" $ARCH -std=c99 -Wall -Wextra -Werror -fno-builtin -fno-tree-loop-distribute-patterns -c rt.c -o "$OUT/rt.o"
objs="$OUT/crt0.o $OUT/rt.o"
src="leitor_main leitor byte_link clock intc timebase watchdog"
[ "$UART" = 0 ] || src="$src uart byte_link_uart"
[ "$CAN" = 0 ] || src="$src byte_link_can"
for n in $src; do
    "$CC" $ARCH -std=c99 -Wall -Wextra -Werror -I. $DEF -c $n.c -o "$OUT/$n.o"
    objs="$objs $OUT/$n.o"
done
if [ "$CAN" = 1 ]; then
    [ -n "${OPENEMS_DIR:-}" ] || { echo "build-leitor: CAN_PADS=1 exige OPENEMS_DIR"; exit 1; }
    git -C "$OPENEMS_DIR" archive "${OPENEMS_COMMIT:-$(cat ../openems_link/OPENEMS_COMMIT)}" -- src/hal/can.h | tar -x -C "$OUT/oe"
    for f in boot_can_stream ../openems_port/can_e83; do
        "$CXX" $ARCH -std=c++17 -Wall -Wextra -Werror -I. -I../openems_port -I"$OUT/oe/src" $DEF -c "$f.cpp" -o "$OUT/$(basename $f).o"
        objs="$objs $OUT/$(basename $f).o"
    done
fi
"$CC" $ARCH -nostdlib -nostartfiles -static -no-pie -Wl,--build-id=none -Wl,--orphan-handling=error \
    -T mpc5565_e83_ram.ld -Wl,--no-undefined -Wl,-Map,"$OUT/e83_leitor.map" $objs -lgcc -o "$OUT/e83_leitor.elf"
"$OBJCOPY" -O binary "$OUT/e83_leitor.elf" "$OUT/e83_leitor.bin"

echo "imagem: $OUT/e83_leitor.bin"
echo "carga e entrada: 0x40000000, VLE = 0, $(stat -c %s "$OUT/e83_leitor.bin") bytes; serial=$UART can=$CAN"
