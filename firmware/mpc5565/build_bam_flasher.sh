#!/bin/bash
# Gera a imagem de GRAVACAO via BAM (SRAM, boot serial). NAO executada em chip. Ver docs/bancada.md.
#   E83_XTAL_HZ=<cristal medido em Hz> [UART_PADS=1] [WRITE_VERIFIED=1] [ERASE_VERIFIED=1] [BUILD_DIR=dir] ./build_bam_flasher.sh
# Sem valor padrao para o cristal. UART_PADS=1 so depois de confirmar TXDA/RXDA na placa; sem ele a imagem e muda.
# WRITE_VERIFIED/ERASE_VERIFIED=1 so depois de confirmar na bancada (bam_flasher.h).
set -eu
cd "$(dirname "$0")"
: "${E83_XTAL_HZ:?defina E83_XTAL_HZ com a frequencia MEDIDA do cristal, em Hz}"
CC=${CC_PPC:-powerpc-linux-gnu-gcc-13}
OBJCOPY=${OBJCOPY_PPC:-powerpc-linux-gnu-objcopy}
NM=${NM_PPC:-powerpc-linux-gnu-nm}
OUT=${BUILD_DIR:-/tmp/e83-build}/bam_flasher
rm -rf "$OUT"; mkdir -p "$OUT"
ARCH="-mcpu=8548 -msoft-float -msdata=none -ffreestanding -fno-pic -O2 -g0"
DEF="-DE83_XTAL_HZ=${E83_XTAL_HZ}u -DE83_UART_PADS_VERIFIED=${UART_PADS:-0} -DE83_BAM_FLASH_WRITE_VERIFIED=${WRITE_VERIFIED:-0} -DE83_BAM_FLASH_ERASE_VERIFIED=${ERASE_VERIFIED:-0}"

"$CC" $ARCH -Wa,-mregnames -x assembler-with-cpp -I. -DE83_RAM_BOOT -c crt0.S -o "$OUT/crt0.o"
"$CC" $ARCH -std=c99 -Wall -Wextra -Werror -fno-builtin -fno-tree-loop-distribute-patterns -c rt.c -o "$OUT/rt.o"
objs="$OUT/crt0.o $OUT/rt.o"
for n in bam_flasher_main bam_flasher clock flash_biu intc timebase watchdog uart; do
    "$CC" $ARCH -std=c99 -Wall -Wextra -Werror -I. $DEF -c $n.c -o "$OUT/$n.o"
    objs="$objs $OUT/$n.o"
done
"$CC" $ARCH -nostdlib -nostartfiles -static -no-pie -Wl,--build-id=none -Wl,--orphan-handling=error \
    -T mpc5565_e83_ram.ld -Wl,--no-undefined -Wl,-Map,"$OUT/e83_bam_flasher.map" $objs -lgcc -o "$OUT/e83_bam_flasher.elf"
"$OBJCOPY" -O binary "$OUT/e83_bam_flasher.elf" "$OUT/e83_bam_flasher.bin"

echo "imagem: $OUT/e83_bam_flasher.bin"
echo "carga e entrada: 0x40000000, VLE = 0, $(stat -c %s "$OUT/e83_bam_flasher.bin") bytes"
[ "${UART_PADS:-0}" = 1 ] || echo "AVISO: E83_UART_PADS_VERIFIED=0, a imagem NAO recebe comando nenhum: serve so para verificar"
[ "${WRITE_VERIFIED:-0}" = 1 ] || echo "AVISO: E83_BAM_FLASH_WRITE_VERIFIED=0, todo 'P' responde F sem tocar a Flash"
[ "${ERASE_VERIFIED:-0}" = 1 ] || echo "AVISO: E83_BAM_FLASH_ERASE_VERIFIED=0, todo 'E' responde F sem tocar a Flash"
