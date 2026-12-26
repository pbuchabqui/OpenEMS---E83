#!/bin/bash
# Gera a imagem do estagio 1 do bootloader de 2 estagios (bootloader.h, boot_proto.h), em L0 (boot direto pela
# Flash). NAO executada em chip. Ver docs/bancada.md.
#   OPENEMS_DIR=/caminho/do/OpenEMS E83_XTAL_HZ=<cristal medido em Hz> \
#       [CAN_PADS=1] [WRITE_VERIFIED=1] [ERASE_VERIFIED=1] [BUILD_DIR=dir] ./build_bootloader.sh
# Sem valor padrao para o cristal. WRITE_VERIFIED/ERASE_VERIFIED=1 so depois de confirmar na bancada (bam_flasher.h).
# CAN_PADS=1 so depois de confirmar o transceptor em CNTXA/CNRXA (can_e83.h). Sem ele a imagem nao ouve o CAN.
# OPENEMS_DIR: so para extrair hal/can.h no commit fixo (OPENEMS_COMMIT), igual ao openems_link/link_openems.sh;
# can_e83.cpp (openems_port/) implementa esse contrato para a FlexCAN da E83.
set -eu
cd "$(dirname "$0")"
: "${E83_XTAL_HZ:?defina E83_XTAL_HZ com a frequencia MEDIDA do cristal, em Hz}"
[ -n "${OPENEMS_DIR:-}" ] || { echo "build-bootloader: OPENEMS_DIR nao definido, NADA foi gerado"; exit 1; }
COMMIT=${OPENEMS_COMMIT:-$(cat ../openems_link/OPENEMS_COMMIT)}
git -C "$OPENEMS_DIR" cat-file -e "$COMMIT^{commit}" 2>/dev/null \
    || { echo "build-bootloader: commit $COMMIT nao existe em $OPENEMS_DIR"; exit 1; }
CC=${CC_PPC:-powerpc-linux-gnu-gcc-13}
CXX=${CXX_PPC:-powerpc-linux-gnu-g++-13}
OBJCOPY=${OBJCOPY_PPC:-powerpc-linux-gnu-objcopy}
NM=${NM_PPC:-powerpc-linux-gnu-nm}
OUT=${BUILD_DIR:-/tmp/e83-build}/bootloader
rm -rf "$OUT"; mkdir -p "$OUT/oe"
git -C "$OPENEMS_DIR" archive "$COMMIT" -- src/hal/can.h | tar -x -C "$OUT/oe"
ARCH="-mcpu=8548 -msoft-float -msdata=none -ffreestanding -fno-pic -O2 -g0"
DEF="-DE83_CAN_PADS_VERIFIED=${CAN_PADS:-0} -DE83_XTAL_HZ=${E83_XTAL_HZ}u -DE83_BAM_FLASH_WRITE_VERIFIED=${WRITE_VERIFIED:-0} -DE83_BAM_FLASH_ERASE_VERIFIED=${ERASE_VERIFIED:-0}"
PORT=../openems_port

"$CC" $ARCH -Wa,-mregnames -x assembler-with-cpp -I. -c crt0.S -o "$OUT/crt0.o"
"$CC" $ARCH -std=c99 -Wall -Wextra -Werror -fno-builtin -fno-tree-loop-distribute-patterns -c rt.c -o "$OUT/rt.o"
objs="$OUT/crt0.o $OUT/rt.o"
for n in bam_flasher clock flash_biu intc timebase watchdog; do
    "$CC" $ARCH -std=c99 -Wall -Wextra -Werror -I. $DEF -c $n.c -o "$OUT/$n.o"
    objs="$objs $OUT/$n.o"
done
for f in bootloader bootloader_main boot_can_stream; do
    "$CXX" $ARCH -std=c++17 -Wall -Wextra -Werror -I. -I"$PORT" -I"$OUT/oe/src" $DEF -c "$f.cpp" -o "$OUT/$f.o"
    objs="$objs $OUT/$f.o"
done
"$CXX" $ARCH -std=c++17 -Wall -Wextra -Werror -I. -I"$PORT" -I"$OUT/oe/src" $DEF -c "$PORT/can_e83.cpp" -o "$OUT/can_e83.o"
objs="$objs $OUT/can_e83.o"

"$CC" $ARCH -nostdlib -nostartfiles -static -no-pie -Wl,--build-id=none -Wl,--orphan-handling=error \
    -T mpc5565_e83_boot1.ld -Wl,--no-undefined -Wl,-Map,"$OUT/e83_bootloader.map" $objs -lgcc -o "$OUT/e83_bootloader.elf"
"$OBJCOPY" -O binary "$OUT/e83_bootloader.elf" "$OUT/e83_bootloader.bin"

echo "imagem: $OUT/e83_bootloader.bin"
echo "$(stat -c %s "$OUT/e83_bootloader.bin") bytes de 16384 (L0)"
[ "${CAN_PADS:-0}" = 1 ] || echo "AVISO: E83_CAN_PADS_VERIFIED=0, a imagem NAO ouve o CAN e nunca aceitaria uma atualizacao: nao gravar em L0"
[ "${WRITE_VERIFIED:-0}" = 1 ] || echo "AVISO: E83_BAM_FLASH_WRITE_VERIFIED=0, todo 'P' responde F sem tocar a Flash"
[ "${ERASE_VERIFIED:-0}" = 1 ] || echo "AVISO: E83_BAM_FLASH_ERASE_VERIFIED=0, todo 'E' responde F sem tocar a Flash"
