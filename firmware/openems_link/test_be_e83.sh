#!/bin/bash
# Testes de host do port da E83 como PowerPC big-endian no qemu-ppc (ordem de bytes e semantica). Os mesmos fontes
# e defines dos testes x86 do link_openems.sh, com os portoes ligados. Nao prova o e200z6, registradores reais nem
# temporizacao (modo usuario, -O1, ponto flutuante da libc do PowerPC generico).
# Uso: test_be_e83.sh <arvore do OpenEMS com patches> <pasta de saida>   (chamado pelo link_openems.sh)
set -u
[ $# = 2 ] || { echo "uso: $0 <oe> <saida>"; exit 1; }
OE=$(cd "$1" && pwd) || exit 1
mkdir -p "$2" && OUT=$(cd "$2" && pwd) || exit 1
cd "$(dirname "$0")"
MPC=../mpc5565
PORT=../openems_port
CC=${CC_PPC:-powerpc-linux-gnu-gcc-13}
CXX=${CXX_PPC:-powerpc-linux-gnu-g++-13}
for t in "$CC" "$CXX" qemu-ppc; do command -v "$t" > /dev/null || { echo "test-be: $t ausente, NADA foi verificado"; exit 1; }; done
E="$OUT/etpu"; mkdir -p "$E"
cp ../etpu/lib/*.h ../etpu/e83/*.h "$E/"
XTAL=8000000
FL="-O1 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_XTAL_HZ=$XTAL"
CXXFL="-std=c++17 $FL -I$PORT -I$MPC -I$OE/src"
n=0; fail=0
run() {  # nome, argumentos do g++
    local name=$1; shift
    if ! "$CXX" -static "$@" -o "$OUT/$name" 2> "$OUT/$name.err"; then
        echo "test-be: FALHA: $name nao compila: $(grep -m3 error "$OUT/$name.err" | tr '\n' ' ')"; fail=1; return
    fi
    timeout 120 qemu-ppc "$OUT/$name" > "$OUT/$name.log" 2>&1
    local rc=$?
    if [ $rc != 0 ]; then
        echo "test-be: FALHA: $name (rc=$rc)"; grep -a -m10 -E 'FAIL|qemu' "$OUT/$name.log"; fail=1; return
    fi
    n=$((n + 1))
}
cobj() {  # saida, fonte .c, defines
    local o=$1 src=$2; shift 2
    "$CC" -std=c99 $FL -I$MPC "$@" -c "$src" -o "$o" || { echo "test-be: FALHA: $src nao compila"; fail=1; }
}
GI="-I$PORT/hostfake -I$PORT -I$E -I../etpu1 -I$MPC -I$OE/src"
run glue -std=c++17 $FL -DE83_INJ_PADS_VERIFIED=1 $GI $PORT/test_etpu_port_glue.cpp $PORT/etpu_port.cpp
run glue_sensors -std=c++17 $FL -DEMS_HOST_TEST -DE83_SENSOR_INTEGRA -DE83_INJ_PADS_VERIFIED=1 $GI \
    $PORT/test_etpu_port_glue.cpp $PORT/etpu_port.cpp "$OE/src/drv/sensors.cpp" "$OE/src/hal/adc.cpp"
run hal_inert -std=c++17 $FL -DEMS_HOST_TEST -I"$OE/src" $PORT/test_hal_inert_e83.cpp $PORT/hal_inert_e83.cpp
cobj "$OUT/flash_nvm.o" $MPC/flash_nvm.c -DE83_NVM_ERASE_VERIFIED=1
run flash_nvm $CXXFL -DE83_NVM_ERASE_VERIFIED=1 $MPC/test_flash_nvm.cpp $PORT/nvm_log.cpp "$OUT/flash_nvm.o"
run nvm_e83 $CXXFL $PORT/test_nvm_e83.cpp $PORT/nvm_e83.cpp $PORT/nvm_log.cpp
run can $CXXFL -DE83_CAN_PADS_VERIFIED=1 $PORT/test_can_e83.cpp $PORT/can_e83.cpp
run adc $CXXFL -DEMS_HOST_TEST -DE83_ADC_PINS_VERIFIED=1 $PORT/test_adc_e83.cpp $PORT/adc_e83.cpp
cobj "$OUT/uart.o" $MPC/uart.c -DE83_UART_PADS_VERIFIED=1
run uart $CXXFL -DE83_UART_PADS_VERIFIED=1 $PORT/test_uart_e83.cpp $PORT/uart_e83.cpp "$OUT/uart.o"
run boot_can_stream $CXXFL $MPC/test_boot_can_stream.cpp $MPC/boot_can_stream.cpp
run bootloader $CXXFL $MPC/test_bootloader.cpp $MPC/bootloader.cpp
echo "test-be: $n testes do port da E83 em big-endian (qemu-ppc) sem falha"
[ "$n" = 10 ] || fail=1
exit $fail
