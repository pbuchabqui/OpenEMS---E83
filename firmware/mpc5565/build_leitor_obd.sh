#!/bin/bash
# Gera a imagem de LEITURA para o caminho OBD (leitor.h), religada no endereco onde o carregador de fabrica da E83
# sobe e executa (gm_prog.py / obd_backup.py). Mesmas fontes do build_leitor.sh; so muda o endereco de carga.
# NAO executada em chip. docs/bancada.md, 2.3.
#   E83_XTAL_HZ=<Hz> E83_LOAD_ADDR=0x4000xxxx CAN_PADS=1 OPENEMS_DIR=/caminho/OpenEMS [UART_PADS=1] [BUILD_DIR=dir] ./build_leitor_obd.sh
# E83_LOAD_ADDR tem de vir do carregador da E83 (ainda nao confirmado): ver docs/bancada.md.
set -eu
cd "$(dirname "$0")"
: "${E83_XTAL_HZ:?defina E83_XTAL_HZ com a frequencia MEDIDA do cristal, em Hz}"
: "${E83_LOAD_ADDR:?defina E83_LOAD_ADDR (hex) com o endereco de carga do carregador de fabrica da E83}"
CAN=${CAN_PADS:-1}; UART=${UART_PADS:-0}
[ "$CAN" = 1 ] || [ "$UART" = 1 ] || { echo "build-leitor-obd: ligue CAN_PADS=1 (ou UART_PADS=1); sem nenhum a imagem seria muda"; exit 1; }
CC=${CC_PPC:-powerpc-linux-gnu-gcc-13}
CXX=${CXX_PPC:-powerpc-linux-gnu-g++-13}
OBJCOPY=${OBJCOPY_PPC:-powerpc-linux-gnu-objcopy}
OUT=${BUILD_DIR:-/tmp/e83-build}/leitor_obd
rm -rf "$OUT"; mkdir -p "$OUT/oe"
ARCH="-mcpu=8548 -msoft-float -msdata=none -ffreestanding -fno-pic -O2 -g0"
DEF="-DE83_XTAL_HZ=${E83_XTAL_HZ}u -DE83_UART_PADS_VERIFIED=$UART -DE83_CAN_PADS_VERIFIED=$CAN"

"$CC" -E -P -undef -x c -DE83_LOAD_ADDR="$E83_LOAD_ADDR" mpc5565_e83_obd.ld.in -o "$OUT/obd.ld"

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
    [ -n "${OPENEMS_DIR:-}" ] || { echo "build-leitor-obd: CAN_PADS=1 exige OPENEMS_DIR"; exit 1; }
    git -C "$OPENEMS_DIR" archive "${OPENEMS_COMMIT:-$(cat ../openems_link/OPENEMS_COMMIT)}" -- src/hal/can.h | tar -x -C "$OUT/oe"
    for f in boot_can_stream ../openems_port/can_e83; do
        "$CXX" $ARCH -std=c++17 -Wall -Wextra -Werror -I. -I../openems_port -I"$OUT/oe/src" $DEF -c "$f.cpp" -o "$OUT/$(basename $f).o"
        objs="$objs $OUT/$(basename $f).o"
    done
fi
"$CC" $ARCH -nostdlib -nostartfiles -static -no-pie -Wl,--build-id=none -Wl,--orphan-handling=error \
    -T "$OUT/obd.ld" -Wl,--no-undefined -Wl,-Map,"$OUT/e83_leitor_obd.map" $objs -lgcc -o "$OUT/e83_leitor_obd.elf"
"$OBJCOPY" -O binary "$OUT/e83_leitor_obd.elf" "$OUT/e83_leitor_obd.bin"

echo "imagem: $OUT/e83_leitor_obd.bin"
echo "carga e entrada: $E83_LOAD_ADDR, VLE = 0, $(stat -c %s "$OUT/e83_leitor_obd.bin") bytes; serial=$UART can=$CAN"
