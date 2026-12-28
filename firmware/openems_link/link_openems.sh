#!/bin/bash
# Link e verificacao do OpenEMS na E83 (MPC5565). Para gerar as imagens de gravar, use firmware/build_e83.sh, que chama
# este script com o cristal medido.
#
# Compila os fontes de engine/drv/app do OpenEMS (os mesmos 40 da passada 1 do tools/mpc5674_check.sh do OpenEMS:
# ENGINE_SRC + DRV_SRC + APP_SRC do Makefile, menos o backend TIM5 ecu_sched.cpp e ckp.cpp) com as flags da E83 e
# linka com o crt0 + HAL da E83 + eTPU + o adaptador eTPU do CKP/agendador (firmware/openems_port/) + a HAL inerte
# do que ainda nao tem driver (openems_port/hal_inert_e83.cpp, que nao toca em pino). Mede
# Flash e RAM contra 2 MB e 80 KB e audita as instrucoes contra o e200z6 (mesma auditoria do check.sh).
#
# O OpenEMS vem de um commit fixo (OPENEMS_COMMIT), extraido com git archive: edicoes nao commitadas no repo do
# OpenEMS nao entram, e o repo dele nao e tocado.
#
# A suite do OpenEMS e os testes de host do port rodam no x86 e de novo em big-endian no qemu-ppc (test_be_e83.sh).
#
# Uso:  OPENEMS_DIR=/caminho/do/OpenEMS firmware/openems_link/link_openems.sh
#       (E83_XTAL_HZ=<Hz> e CAN_PADS=1/UART_PADS=1 valem para o app; sem E83_XTAL_HZ supoe 8 MHz e a imagem sai com
#       nome de verificacao, para nao ser gravada. ADC, bicos e apagamento da NVM ficam desligados: docs/bancada.md)
#       (OPENEMS_COMMIT=<hash> troca o commit fixo; BUILD_DIR troca a pasta de saida, padrao /tmp/e83-build)
# Sem OPENEMS_DIR, FALHA: um verde sem verificar nada nao vale. O check.sh da E83 nao depende deste script.
set -u
cd "$(dirname "$0")"
HERE=$(pwd)
MPC="$HERE/../mpc5565"
COMMIT=${OPENEMS_COMMIT:-$(cat OPENEMS_COMMIT)}
[ -n "${OPENEMS_DIR:-}" ] || { echo "link-openems: OPENEMS_DIR nao definido, NADA foi verificado"; exit 1; }
git -C "$OPENEMS_DIR" cat-file -e "$COMMIT^{commit}" 2>/dev/null \
    || { echo "link-openems: commit $COMMIT nao existe em $OPENEMS_DIR"; exit 1; }
CC=${CC_PPC:-powerpc-linux-gnu-gcc-13}
CXX=${CXX_PPC:-powerpc-linux-gnu-g++-13}
OBJDUMP=${OBJDUMP_PPC:-powerpc-linux-gnu-objdump}
NM=${NM_PPC:-powerpc-linux-gnu-nm}
for t in "$CC" "$CXX"; do command -v "$t" > /dev/null || { echo "link-openems: $t ausente, NADA foi verificado"; exit 1; }; done
OUT=${BUILD_DIR:-/tmp/e83-build}/openems_link
rm -rf "$OUT"; mkdir -p "$OUT/oe" "$OUT/obj"
fail=0
bad() { echo "link-openems: FALHA: $*"; fail=1; }

git -C "$OPENEMS_DIR" archive "$COMMIT" | tar -x -C "$OUT/oe" || { echo "link-openems: git archive falhou"; exit 1; }
OE="$OUT/oe"
# Mudancas no motor OpenEMS ficam como patches versionados aqui, aplicados sobre o commit fixo, em ordem de nome. O
# repo original nao e tocado. patch -F0 (sem fuzz) e nao git apply, que dentro de um repo pode ignorar arquivos.
n_patches=0
for p in "$HERE"/patches/*.patch; do
    [ -e "$p" ] || break
    patch -d "$OE" -p1 -F0 -N --batch --no-backup-if-mismatch < "$p" > "$OUT/patch.log" 2>&1 \
        || { cat "$OUT/patch.log"; echo "link-openems: FALHA: patch $(basename "$p") nao aplica em $COMMIT"; exit 1; }
    echo "link-openems: patch aplicado: $(basename "$p")"
    n_patches=$((n_patches + 1))
done
# Com o motor alterado, roda a suite de host do proprio OpenEMS sobre a arvore com os patches.
if [ "$n_patches" -gt 0 ]; then
    if make -C "$OE" --no-print-directory BUILD_DIR="$OUT/oe-host" host-test > "$OUT/oe-host.log" 2>&1; then
        echo "link-openems: suite do OpenEMS com patches: $(grep '^Results:' "$OUT/oe-host.log")"
    else
        grep -m10 -E 'FAIL|error' "$OUT/oe-host.log"; bad "suite de host do OpenEMS falhou (log em $OUT/oe-host.log)"
    fi
    # A mesma suite como PowerPC big-endian (qemu-ppc): a ECU e big-endian. A contagem tem de ser a do x86.
    if make -C "$OE" --no-print-directory BUILD_DIR="$OUT/oe-be" TIMEOUT_BE=400 host-test-be > "$OUT/oe-be.log" 2>&1; then
        be=$(grep -a '^Results:' "$OUT/oe-be/host-be/run.log")
        [ -n "$be" ] && [ "$be" = "$(grep -a '^Results:' "$OUT/oe-host.log")" ] \
            || bad "suite em big-endian com contagem diferente do x86: '$be'"
        echo "link-openems: suite do OpenEMS em big-endian (qemu-ppc): $be"
    else
        grep -a -m10 -E 'FAIL|error|estourou' "$OUT/oe-be.log"; bad "suite em big-endian falhou (log em $OUT/oe-be.log)"
    fi
fi
# Listas de fontes do Makefile do proprio commit (como o mpc5674_check.sh), sem o backend TIM5.
SYNC_SRCS="src/engine/ecu_sched.cpp src/drv/ckp.cpp"
all=$(make -C "$OE" --no-print-directory -s --eval='pp: ; @echo $(ENGINE_SRC) $(DRV_SRC) $(APP_SRC)' pp 2>/dev/null \
      | tail -1 | tr ' ' '\n' | grep .)
for y in $SYNC_SRCS; do echo "$all" | grep -qx "$y" || bad "$y nao esta nas listas do Makefile (lista desatualizada)"; done
srcs=$(echo "$all" | grep -v -x -e src/engine/ecu_sched.cpp -e src/drv/ckp.cpp)

# Flags da E83 (check.sh) + as de C++ do mpc5674_check.sh, sem define de alvo (sem TARGET_STM32H562 nem
# EMS_HOST_TEST): um arquivo que alcance registradores do STM32 nao compila. -msdata=none e -fno-pic: o crt0 deixa
# r2 = r13 = 0, e o linker barra .got2/PLT.
ARCH="-mcpu=8548 -msoft-float -msdata=none -ffreestanding -fno-pic -O2 -g0"
CXXFL="$ARCH -std=c++17 -Wall -Wextra -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit \
-ffunction-sections -fdata-sections -I$OE/src -DNDEBUG -DEMS_BOARD_VGT6 -DEMS_TUNING_CAN=1"
XTAL=${E83_XTAL_HZ:-8000000}
CFL="$ARCH -std=c99 -Wall -Wextra -Werror -I$MPC -DE83_XTAL_HZ=$XTAL"

objs=""
n=0
for s in $srcs; do
    o="$OUT/obj/$(echo "$s" | tr / _).o"
    "$CXX" $CXXFL -c "$OE/$s" -o "$o" 2> "$o.err" || { bad "$s nao compila: $(grep -m1 error "$o.err")"; continue; }
    objs="$objs $o"; n=$((n + 1))
done
echo "link-openems: OpenEMS $COMMIT: $n fontes de engine/drv/app compilados (backend TIM5 fora: $SYNC_SRCS)"
"$CXX" $CXXFL -Werror -c ../openems_port/hal_inert_e83.cpp -o "$OUT/obj/hal_inert.o" || bad "hal_inert_e83.cpp nao compila"
"${HOSTCXX:-g++}" -std=c++17 -Wall -Wextra -Werror -DEMS_HOST_TEST -I"$OE/src" ../openems_port/test_hal_inert_e83.cpp \
    ../openems_port/hal_inert_e83.cpp -o "$OUT/t_hal_inert" && "$OUT/t_hal_inert" || bad "teste de host da HAL inerte"

# E83: crt0, runtime, HAL e eTPU (mesmos fontes do check.sh).
"$CC" $ARCH -Wa,-mregnames -x assembler-with-cpp -I"$MPC" -c "$MPC/crt0.S" -o "$OUT/obj/crt0.o" || bad "crt0.S"
"$CC" $ARCH -std=c99 -Wall -Wextra -Werror -fno-builtin -fno-tree-loop-distribute-patterns -c "$MPC/rt.c" -o "$OUT/obj/rt.o" || bad "rt.c"
for n in clock flash_biu intc timebase watchdog sysinfo flash_nvm; do "$CC" $CFL -c "$MPC/$n.c" -o "$OUT/obj/$n.o" || bad "$n.c"; done
E="$OUT/etpu"; mkdir -p "$E"
cp ../etpu/lib/*.c ../etpu/lib/*.h ../etpu/e83/etpu_init.c ../etpu/e83/*.h "$E/"
for n in etpu_util etpu_crank etpu_cam etpu_fuel etpu_spark etpu_knock etpu_init; do
    "$CC" $CFL -Wno-error=cpp -I"$E" -I../etpu1 -c "$E/$n.c" -o "$E/$n.o" 2> "$E/$n.err" || bad "$n.c: $(grep -m1 error "$E/$n.err")"
done
# Adaptador eTPU do contrato de CKP/agendador (firmware/openems_port/): camada pura testada no host (x86 e, se
# houver, qemu-ppc big-endian), cola testada no host contra falsos e compilada como o resto do OpenEMS, -Werror.
PORT=../openems_port
HOSTCXX=${HOSTCXX:-g++}
PINC="-I$PORT -I$E -I../etpu1 -I$MPC -DE83_XTAL_HZ=$XTAL"
if command -v "$HOSTCXX" > /dev/null; then
    "$HOSTCXX" -std=c++17 -Wall -Wextra -Werror $PINC "$PORT/test_etpu_port_math.cpp" -o "$OUT/t_port_host" \
        && "$OUT/t_port_host" || bad "teste de host da camada pura do adaptador (x86)"
    # Cola contra falsos da API eTPU, do INTC e do TB (hostfake/ vem antes no include e esconde os reais), com o
    # prime ligado (E83_INJ_PADS_VERIFIED=1) e as escritas no SIU/eMIOS desviadas para o teste (E83_HOST_TEST).
    "$HOSTCXX" -std=c++17 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_INJ_PADS_VERIFIED=1 -I$PORT/hostfake $PINC \
        -I$OE/src "$PORT/test_etpu_port_glue.cpp" \
        "$PORT/etpu_port.cpp" -o "$OUT/t_glue_host" && "$OUT/t_glue_host" || bad "teste de host da cola do adaptador"
    # O mesmo, ponta a ponta com o sensors.cpp do OpenEMS: os dentes do tick tem de publicar MAP e TPS.
    "$HOSTCXX" -std=c++17 -Wall -Wextra -Werror -DE83_HOST_TEST -DEMS_HOST_TEST -DE83_SENSOR_INTEGRA \
        -DE83_INJ_PADS_VERIFIED=1 -I$PORT/hostfake $PINC -I$OE/src "$PORT/test_etpu_port_glue.cpp" "$PORT/etpu_port.cpp" \
        "$OE/src/drv/sensors.cpp" "$OE/src/hal/adc.cpp" -o "$OUT/t_glue_sensors" && "$OUT/t_glue_sensors" \
        || bad "teste de ponta a ponta dos sensores por dente"
else
    bad "$HOSTCXX ausente: camada pura do adaptador sem teste"
fi
if command -v qemu-ppc > /dev/null; then
    "$CXX" -static -std=c++17 -Wall -Wextra -Werror $PINC "$PORT/test_etpu_port_math.cpp" -o "$OUT/t_port_ppc" \
        && qemu-ppc "$OUT/t_port_ppc" || bad "teste da camada pura do adaptador no qemu-ppc"
else
    echo "link-openems: qemu-ppc ausente: camada pura testada so no x86"
fi
# Log de registros da NVM (firmware/openems_port/nvm_log.*): teste contra uma Flash falsa com queda de energia
# injetada em cada operacao (x86) e numa amostra de 1 em 17 (qemu-ppc, big-endian); compilado com as flags do alvo e
# linkado com o driver (mpc5565/flash_nvm.c), que o teste de host confere contra um modelo do modulo de Flash.
if command -v "$HOSTCXX" > /dev/null; then
    "$HOSTCXX" -std=c++17 -O2 -Wall -Wextra -Werror -I$PORT -I$OE/src "$PORT/test_nvm_log.cpp" "$PORT/nvm_log.cpp" \
        -o "$OUT/t_nvm_host" && "$OUT/t_nvm_host" | tail -1 && [ "${PIPESTATUS[0]}" = 0 ] \
        || bad "teste de host do log da NVM (x86)"
    # Driver: com o portao do apagamento ligado (sequencias completas) e no padrao do alvo (desligado).
    for v in 1 0; do
        gcc -std=c99 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_NVM_ERASE_VERIFIED=$v -DE83_XTAL_HZ=$XTAL -I$MPC \
            -c "$MPC/flash_nvm.c" -o "$OUT/flash_nvm_host$v.o" \
            && "$HOSTCXX" -std=c++17 -O2 -Wall -Wextra -Werror -DE83_NVM_ERASE_VERIFIED=$v -DE83_XTAL_HZ=$XTAL -I$MPC \
                -I$PORT -I$OE/src "$MPC/test_flash_nvm.cpp" "$PORT/nvm_log.cpp" "$OUT/flash_nvm_host$v.o" \
                -o "$OUT/t_flash_nvm$v" \
            && "$OUT/t_flash_nvm$v" | tail -1 && [ "${PIPESTATUS[0]}" = 0 ] || bad "teste de host do driver da NVM (portao $v)"
    done
    # Contrato de NVM do OpenEMS (nvm_e83.cpp) sobre o log e uma Flash falsa, com o trecho de flush do main.
    "$HOSTCXX" -std=c++17 -O2 -Wall -Wextra -Werror -DE83_HOST_TEST -I$PORT -I$MPC -I$OE/src \
        "$PORT/test_nvm_e83.cpp" "$PORT/nvm_e83.cpp" "$PORT/nvm_log.cpp" -o "$OUT/t_nvm_e83" \
        && "$OUT/t_nvm_e83" | tail -1 && [ "${PIPESTATUS[0]}" = 0 ] || bad "teste de host do contrato de NVM"
else
    bad "$HOSTCXX ausente: log da NVM sem teste"
fi
# Driver do CAN (openems_port/can_e83.cpp) contra um modelo do FlexCAN2, com o portao dos pads ligado e desligado.
if command -v "$HOSTCXX" > /dev/null; then
    for v in 1 0; do
        "$HOSTCXX" -std=c++17 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_CAN_PADS_VERIFIED=$v -DE83_XTAL_HZ=$XTAL \
            -I$PORT -I$MPC -I$OE/src "$PORT/test_can_e83.cpp" "$PORT/can_e83.cpp" -o "$OUT/t_can$v" \
            && "$OUT/t_can$v" | tail -1 && [ "${PIPESTATUS[0]}" = 0 ] || bad "teste de host do CAN (portao $v)"
    done
fi
"$CXX" $CXXFL -Werror -I$PORT -I$MPC -DE83_XTAL_HZ=$XTAL -DE83_CAN_PADS_VERIFIED=${CAN_PADS:-0} -c "$PORT/can_e83.cpp" -o "$OUT/obj/can_e83.o" 2> "$OUT/obj/can_e83.err" \
    || bad "can_e83.cpp nao compila para o alvo: $(grep -m3 error "$OUT/obj/can_e83.err" | tr '\n' ' ')"
# Com o portao desligado o compilador descarta o caminho do hardware: compila e audita tambem com ele ligado.
"$CXX" $CXXFL -Werror -I$PORT -I$MPC -DE83_XTAL_HZ=$XTAL -DE83_CAN_PADS_VERIFIED=1 -c "$PORT/can_e83.cpp" \
    -o "$OUT/obj/can_e83_on.o" 2> "$OUT/obj/can_e83_on.err" \
    || bad "can_e83.cpp (pads ligados) nao compila para o alvo: $(grep -m3 error "$OUT/obj/can_e83_on.err" | tr '\n' ' ')"
fora_can=$("$OBJDUMP" -d -M raw "$OUT/obj/can_e83_on.o" \
    | awk -F'\t' 'NF >= 3 { split($3, a, " "); m = a[1]; if (m == "" || m == ".long") next;
                            if (m == "sync" && $2 ~ /^7c 00 04 ac/) m = "msync"; print m }' | sort -u \
    | comm -23 - <(grep -v '^#' "$MPC/e200z6_mnemonics.txt" | sort -u) | tr '\n' ' ')
[ -z "$fora_can" ] || bad "can_e83.cpp (pads ligados): mnemonicos fora do e200z6: $fora_can"

# ADC (openems_port/adc_e83.cpp) contra um modelo do eQADC, com o portao dos pinos ligado e desligado.
if command -v "$HOSTCXX" > /dev/null; then
    for v in 1 0; do
        "$HOSTCXX" -std=c++17 -Wall -Wextra -Werror -DE83_HOST_TEST -DEMS_HOST_TEST -DE83_ADC_PINS_VERIFIED=$v \
            -DE83_XTAL_HZ=$XTAL -I$PORT -I$MPC -I$OE/src "$PORT/test_adc_e83.cpp" "$PORT/adc_e83.cpp" -o "$OUT/t_adc$v" \
            && "$OUT/t_adc$v" | tail -1 && [ "${PIPESTATUS[0]}" = 0 ] || bad "teste de host do ADC (portao $v)"
    done
fi
"$CXX" $CXXFL -Werror -I$PORT -I$MPC -DE83_XTAL_HZ=$XTAL -c "$PORT/adc_e83.cpp" -o "$OUT/obj/adc_e83.o" \
    || bad "adc_e83.cpp nao compila para o alvo"
# Com o portao desligado o compilador descarta o caminho do hardware: compila e audita tambem com ele ligado.
"$CXX" $CXXFL -Werror -I$PORT -I$MPC -DE83_XTAL_HZ=$XTAL -DE83_ADC_PINS_VERIFIED=1 -c "$PORT/adc_e83.cpp" \
    -o "$OUT/obj/adc_e83_on.o" || bad "adc_e83.cpp (pinos ligados) nao compila para o alvo"
fora_adc=$("$OBJDUMP" -d -M raw "$OUT/obj/adc_e83_on.o" \
    | awk -F'\t' 'NF >= 3 { split($3, a, " "); m = a[1]; if (m == "" || m == ".long") next; print m }' | sort -u \
    | comm -23 - <(grep -v '^#' "$MPC/e200z6_mnemonics.txt" | sort -u) | tr '\n' ' ')
[ -z "$fora_adc" ] || bad "adc_e83.cpp (pinos ligados): mnemonicos fora do e200z6: $fora_adc"

# Janelas de dente do CRANK (razoes de etpu_e83_cfg.h) contra o modelo de partida.
if command -v "$HOSTCXX" > /dev/null; then
    "$HOSTCXX" -std=c++17 -O3 -Wall -Wextra -Werror -DE83_XTAL_HZ=$XTAL -I$MPC -I$MPC/../etpu/e83 \
        "$PORT/test_crank_windows.cpp" -o "$OUT/t_crank_win" \
        && "$OUT/t_crank_win" | tail -3 && [ "${PIPESTATUS[0]}" = 0 ] || bad "janelas do CRANK no modelo de partida"
fi
# Driver UART (eSCI): teste de host nos dois estados do portao, e sempre no link (inerte com o portao em 0).
if command -v "$HOSTCXX" > /dev/null; then
    for v in 1 0; do
        gcc -std=c99 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_UART_PADS_VERIFIED=$v -DE83_XTAL_HZ=$XTAL -I$MPC \
            -c "$MPC/uart.c" -o "$OUT/obj/uart_host$v.o" \
            && "$HOSTCXX" -std=c++17 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_UART_PADS_VERIFIED=$v -I$PORT -I$MPC \
                -I$OE/src "$PORT/test_uart_e83.cpp" "$PORT/uart_e83.cpp" "$OUT/obj/uart_host$v.o" -o "$OUT/t_uart$v" \
            && "$OUT/t_uart$v" | tail -1 && [ "${PIPESTATUS[0]}" = 0 ] || bad "teste de host da UART (portao $v)"
    done
fi
# Os testes de host do port acima, de novo como PowerPC big-endian.
CC_PPC="$CC" CXX_PPC="$CXX" bash "$HERE/test_be_e83.sh" "$OE" "$OUT/be-e83" || bad "testes do port em big-endian"
"$CC" $CFL -DE83_UART_PADS_VERIFIED=${UART_PADS:-0} -c "$MPC/uart.c" -o "$OUT/obj/uart.o" || bad "uart.c nao compila para o alvo"
"$CXX" $CXXFL -Werror -I$PORT -I$MPC -c "$PORT/uart_e83.cpp" -o "$OUT/obj/uart_e83.o" || bad "uart_e83.cpp nao compila"
# Com o portao desligado o compilador descarta o caminho do hardware: compila e audita tambem com ele ligado.
"$CC" $CFL -DE83_UART_PADS_VERIFIED=1 -c "$MPC/uart.c" -o "$OUT/obj/uart_on.o" || bad "uart.c (pads ligados) nao compila"
fora_uart=$("$OBJDUMP" -d -M raw "$OUT/obj/uart_on.o" \
    | awk -F'\t' 'NF >= 3 { split($3, a, " "); m = a[1]; if (m == "" || m == ".long") next; print m }' | sort -u \
    | comm -23 - <(grep -v '^#' "$MPC/e200z6_mnemonics.txt" | sort -u) | tr '\n' ' ')
[ -z "$fora_uart" ] || bad "uart.c (pads ligados): mnemonicos fora do e200z6: $fora_uart"
if command -v qemu-ppc > /dev/null; then
    "$CXX" -static -std=c++17 -O2 -Wall -Wextra -Werror -I$PORT -I$OE/src "$PORT/test_nvm_log.cpp" "$PORT/nvm_log.cpp" \
        -o "$OUT/t_nvm_ppc" && qemu-ppc "$OUT/t_nvm_ppc" 17 | tail -1 && [ "${PIPESTATUS[0]}" = 0 ] \
        || bad "teste do log da NVM no qemu-ppc"
fi
"$CXX" $CXXFL -Werror -I$PORT -c "$PORT/nvm_log.cpp" -o "$OUT/obj/nvm_log.o" 2> "$OUT/obj/nvm_log.err" \
    || bad "nvm_log.cpp nao compila para o alvo: $(grep -m3 error "$OUT/obj/nvm_log.err" | tr '\n' ' ')"
"$CXX" $CXXFL -Werror -I$PORT -I$MPC -c "$PORT/nvm_e83.cpp" -o "$OUT/obj/nvm_e83.o" 2> "$OUT/obj/nvm_e83.err" \
    || bad "nvm_e83.cpp nao compila para o alvo: $(grep -m3 error "$OUT/obj/nvm_e83.err" | tr '\n' ' ')"
"$CXX" $CXXFL -Werror $PINC -c "$PORT/etpu_port.cpp" -o "$OUT/obj/etpu_port.o" 2> "$OUT/obj/etpu_port.err" \
    || bad "etpu_port.cpp nao compila: $(grep -m3 error "$OUT/obj/etpu_port.err" | tr '\n' ' ')"
# main portado do main_stm32.cpp (firmware/openems_main/). Nada do hal/stm32h562 pode entrar: alguns headers de la
# sao so macros de endereco e compilariam sem TARGET_STM32H562, escrevendo no espaco de enderecos do MPC5565.
MAIN=../openems_main/main_e83.cpp
grep -qi 'stm32h562' "$MAIN" && bad "main_e83.cpp menciona stm32h562"
"$CXX" $CXXFL -Werror -I$MPC -I$PORT -DE83_XTAL_HZ=$XTAL -c "$MAIN" -o "$OUT/obj/main.o" 2> "$OUT/obj/main.err" \
    || bad "main_e83.cpp nao compila: $(grep -m3 error "$OUT/obj/main.err" | tr '\n' ' ')"
[ "$fail" = 0 ] || exit 1

# Link SEM --gc-sections: tudo entra (pior caso de tamanho) e todo simbolo tem de resolver.
"$CC" $ARCH -nostdlib -nostartfiles -static -no-pie -Wl,--build-id=none -Wl,--orphan-handling=error \
    -T "$MPC/mpc5565_e83.ld" -Wl,--no-undefined -Wl,-Map,"$OUT/e83_openems.map" \
    "$OUT/obj/crt0.o" "$OUT/obj/rt.o" "$OUT/obj/clock.o" "$OUT/obj/flash_biu.o" "$OUT/obj/intc.o" "$OUT/obj/timebase.o" \
    "$OUT/obj/watchdog.o" "$OUT/obj/sysinfo.o" "$OUT/obj/flash_nvm.o" "$OUT/obj/nvm_log.o" "$OUT/obj/nvm_e83.o" "$OUT/obj/can_e83.o" "$OUT/obj/uart.o" "$OUT/obj/uart_e83.o" "$OUT/obj/adc_e83.o" \
    "$E"/etpu_*.o "$OUT/obj/main.o" "$OUT/obj/etpu_port.o" "$OUT/obj/hal_inert.o" $objs -lgcc -o "$OUT/e83_openems.elf" 2> "$OUT/link.err" \
    || { bad "link: $(grep -m5 -E 'error|undefined|ASSERT|orphan|overflow' "$OUT/link.err" | tr '\n' ' ')"; exit 1; }

u=$("$NM" -u "$OUT/e83_openems.elf"); [ -z "$u" ] || bad "indefinidos: $u"
# Runtime C++ que nao deve aparecer (as flags acima o evitam; codigo de runtime escrito a mao nao entra).
"$NM" "$OUT/e83_openems.elf" | grep -E '__cxa_|__dso_handle|_Unwind' && bad "runtime C++ (__cxa_*/_Unwind) no link"
"$OBJDUMP" -h "$OUT/e83_openems.elf" | grep -E '\.(fini_array|got2?|plt|eh_frame)' && bad "secao .fini_array/.got/.plt/.eh_frame no ELF"

# Auditoria de instrucoes e SPRs: a mesma do check.sh (lista de mnemonicos do e200z6 e SPRs conferidos).
grep -v '^#' "$MPC/e200z6_mnemonics.txt" | sort -u > "$OUT/z6.txt"
"$OBJDUMP" -d -M raw "$OUT/e83_openems.elf" \
    | awk -F'\t' 'NF >= 3 { split($3, a, " "); m = a[1]; if (m == "" || m == ".long") next;
                            if (m == "sync" && $2 ~ /^7c 00 04 ac/) m = "msync"; print m }' | sort -u > "$OUT/mnem.txt"
fora=$(comm -23 "$OUT/mnem.txt" "$OUT/z6.txt" | tr '\n' ' ')
[ -z "$fora" ] || bad "mnemonicos fora da Tabela 3-9 do e200z6: $fora"
ok_spr=$(awk -F'"' '/^ok_spr=/ { print $2 }' "$MPC/check.sh")
[ -n "$ok_spr" ] || bad "lista ok_spr nao lida do check.sh"
for s in $("$OBJDUMP" -d -M raw --no-show-raw-insn "$OUT/e83_openems.elf" \
           | awk -F'\t' 'NF >= 2 { split($2, a, " "); if (a[1] != "mtspr" && a[1] != "mfspr") next;
                                   split(a[2], o, ","); print (a[1] == "mtspr") ? o[1] : o[2] }' | sort -un); do
    case " $ok_spr " in *" $s "*) ;; *) bad "SPR $s nao esta na lista conferida do e200z6" ;; esac
done

if [ -n "${E83_XTAL_HZ:-}" ]; then APP="$OUT/e83_openems_app.bin"; else APP="$OUT/app_verificacao_8mhz.bin"; fi
# Imagem do estagio 2 para o bootloader: de M0 em diante (sem o RCHW, que e do estagio 1), com length e crc no cabecalho.
if "${OBJCOPY_PPC:-powerpc-linux-gnu-objcopy}" -O binary --remove-section .rchw --gap-fill 0xFF "$OUT/e83_openems.elf" "$OUT/app.raw" \
    && python3 "$MPC/tools/carimba_app.py" "$OUT/app.raw" "$APP"; then
    "$HOSTCXX" -std=c++17 -O2 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_XTAL_HZ=$XTAL -I$PORT -I$MPC -I$OE/src \
        "$MPC/test_bootloader.cpp" "$MPC/bootloader.cpp" -o "$OUT/t_bootloader" \
        && "$OUT/t_bootloader" "$APP" || bad "teste de host do bootloader"
else
    bad "imagem do estagio 2 nao gerada"
fi
"$HOSTCXX" -std=c++17 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_XTAL_HZ=$XTAL -I$PORT -I$MPC -I$OE/src \
    "$MPC/test_boot_can_stream.cpp" "$MPC/boot_can_stream.cpp" -o "$OUT/t_boot_can" && "$OUT/t_boot_can" || bad "teste de host do boot_can_stream"
# Programa do PC contra o codigo do bootloader (sim_bootloader.cpp), com a imagem de verdade e com falhas no fio.
for v in 1 0; do
    f="-O2 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_XTAL_HZ=$XTAL -DE83_BAM_FLASH_WRITE_VERIFIED=$v -DE83_BAM_FLASH_ERASE_VERIFIED=$v -I$MPC"
    "${HOSTCC:-gcc}" -std=c99 $f -c "$MPC/bam_flasher.c" -o "$OUT/sim_bf$v.o" \
        && "$HOSTCXX" -std=c++17 $f -I$PORT -I$OE/src "$MPC/sim_bootloader.cpp" "$MPC/bootloader.cpp" "$MPC/boot_can_stream.cpp" \
            "$OUT/sim_bf$v.o" -o "$OUT/sim_boot$v" || bad "sim_bootloader (portoes $v) nao compila"
done
timeout 180 python3 "$MPC/tools/test_boot_can_update.py" "$OUT/sim_boot1" "$OUT/sim_boot0" "$APP" \
    || bad "programa do PC (boot_can_update.py) contra o bootloader"
audit_boot() {   # $1 = nome, $2 = ELF
    local elf=$2 fora s
    fora=$("$OBJDUMP" -d -M raw "$elf" \
        | awk -F'\t' 'NF >= 3 { split($3, a, " "); m = a[1]; if (m == "" || m == ".long") next;
                                if (m == "sync" && $2 ~ /^7c 00 04 ac/) m = "msync"; print m }' | sort -u \
        | comm -23 - "$OUT/z6.txt" | tr '\n' ' ')
    [ -z "$fora" ] || bad "$1: mnemonicos fora do e200z6: $fora"
    for s in $("$OBJDUMP" -d -M raw --no-show-raw-insn "$elf" \
               | awk -F'\t' 'NF >= 2 { split($2, a, " "); if (a[1] != "mtspr" && a[1] != "mfspr") next;
                                       split(a[2], o, ","); print (a[1] == "mtspr") ? o[1] : o[2] }' | sort -un); do
        case " $ok_spr " in *" $s "*) ;; *) bad "$1: SPR $s fora da lista" ;; esac
    done
}
# Estagio 1, com os pads do CAN ligados e desligados: com 0 o compilador descarta o driver.
for v in 1 0; do
    b="$OUT/boot$v"
    OPENEMS_COMMIT="$COMMIT" E83_XTAL_HZ=$XTAL CAN_PADS=$v WRITE_VERIFIED=$v ERASE_VERIFIED=$v BUILD_DIR="$b" \
        "$MPC/build_bootloader.sh" > "$b.log" 2>&1 || { bad "build_bootloader.sh (pads $v): $(grep -m3 -E 'error|ASSERT|overflow' "$b.log" | tr '\n' ' ')"; continue; }
    elf="$b/bootloader/e83_bootloader.elf"
    audit_boot "bootloader (pads $v)" "$elf"
    echo "link-openems: bootloader (pads $v): $(stat -c %s "$b/bootloader/e83_bootloader.bin") B de 16384 (L0)"
done

# Imagem de backup (leitor.h) com o CAN ligado. A variante da serial e os testes comuns ficam no check.sh.
f="-O2 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_XTAL_HZ=${XTAL}u -I$PORT -I$MPC -I$OE/src"
"${HOSTCC:-gcc}" -std=c99 $f -c "$MPC/leitor.c" -o "$OUT/sim_lt.o" && "${HOSTCC:-gcc}" -std=c99 $f -c "$MPC/byte_link_can.c" -o "$OUT/sim_ltc.o" \
    && "${HOSTCC:-gcc}" -std=c99 $f -c "$MPC/byte_link.c" -o "$OUT/sim_bl.o" \
    && "$HOSTCXX" -std=c++17 $f -DSIM_CAN "$MPC/sim_leitor.cpp" "$MPC/boot_can_stream.cpp" "$OUT/sim_lt.o" "$OUT/sim_ltc.o" "$OUT/sim_bl.o" -o "$OUT/sim_leitor" \
    && timeout 180 python3 "$MPC/tools/test_le_flash.py" can "$OUT/sim_leitor" || bad "programa de backup (le_flash.py) pelo CAN"
"$HOSTCXX" -std=c++17 -O2 -Wall -Wextra -Werror "$MPC/../adaptador_can_cyd/sim_cyd.cpp" -o "$OUT/sim_cyd" \
    && timeout 120 python3 "$MPC/tools/test_can_port.py" "$OUT/sim_cyd" "$OUT/sim_leitor" || bad "backup pelo adaptador CYD"
if OPENEMS_COMMIT="$COMMIT" E83_XTAL_HZ=$XTAL CAN_PADS=1 UART_PADS=1 BUILD_DIR="$OUT/leitor" "$MPC/build_leitor.sh" > "$OUT/leitor.log" 2>&1; then
    elf="$OUT/leitor/leitor/e83_leitor.elf"
    audit_boot "leitor (CAN e serial)" "$elf"
    grava=$("${NM:-powerpc-linux-gnu-nm}" "$elf" | awk '$3 ~ /flasher|nvm_port|flash_biu|flash_blocks/ { print $3 }')
    [ -z "$grava" ] || bad "leitor: codigo que grava na imagem de leitura: $grava"
    echo "link-openems: leitor (CAN e serial): $(stat -c %s "${elf%.elf}.bin") B de 16384 (SRAM)"
else
    bad "build_leitor.sh (CAN): $(grep -m3 -E 'error|ASSERT|overflow' "$OUT/leitor.log" | tr '\n' ' ')"
fi

# Mesmo leitor, religado para o caminho OBD (subido pelo carregador de fabrica, nao pelo BAM). Endereco de carga
# so um placeholder aqui: na E83 vem do carregador (docs/bancada.md). So confere que compila, cabe e nao grava.
if OPENEMS_COMMIT="$COMMIT" E83_XTAL_HZ=$XTAL E83_LOAD_ADDR=0x40008000 CAN_PADS=1 BUILD_DIR="$OUT/leitor_obd" \
        "$MPC/build_leitor_obd.sh" > "$OUT/leitor_obd.log" 2>&1; then
    elf="$OUT/leitor_obd/leitor_obd/e83_leitor_obd.elf"
    audit_boot "leitor OBD (CAN)" "$elf"
    grava=$("${NM:-powerpc-linux-gnu-nm}" "$elf" | awk '$3 ~ /flasher|nvm_port|flash_biu|flash_blocks/ { print $3 }')
    [ -z "$grava" ] || bad "leitor OBD: codigo que grava na imagem de leitura: $grava"
    echo "link-openems: leitor OBD (CAN, carga 0x40008000 placeholder): $(stat -c %s "${elf%.elf}.bin") B"
else
    bad "build_leitor_obd.sh (CAN): $(grep -m3 -E 'error|ASSERT|overflow' "$OUT/leitor_obd.log" | tr '\n' ' ')"
fi

# Imagem de gravacao com o CAN e a serial, a maior das que o BAM carrega.
if OPENEMS_COMMIT="$COMMIT" E83_XTAL_HZ=$XTAL CAN_PADS=1 UART_PADS=1 WRITE_VERIFIED=1 ERASE_VERIFIED=1 BUILD_DIR="$OUT/gravador" \
        "$MPC/build_bam_flasher.sh" > "$OUT/gravador.log" 2>&1; then
    elf="$OUT/gravador/bam_flasher/e83_bam_flasher.elf"
    audit_boot "bam_flasher (CAN e serial)" "$elf"
    echo "link-openems: bam_flasher (CAN e serial): $(stat -c %s "${elf%.elf}.bin") B de 16384 (SRAM)"
else
    bad "build_bam_flasher.sh (CAN): $(grep -m3 -E 'error|ASSERT|overflow' "$OUT/gravador.log" | tr '\n' ' ')"
fi

# O simulador da falha de ignicao nao roda aqui (lento); so se confere que ainda compila.
BUILD_DIR="$(dirname "$OUT")" bash "$HERE/sim_misfire/run.sh" --compila || bad "sim_misfire nao compila"
BUILD_DIR="$(dirname "$OUT")" bash "$HERE/sim_corte/run.sh" --compila || bad "sim_corte nao compila"
# Nada alem do crt0 (vetores de excecao e retorno do main) pode chegar ao e83_trap: ja houve HAL que reiniciava o chip.
trappers=$("$OBJDUMP" -dC "$OUT/e83_openems.elf" \
    | awk '/^[0-9a-f]+ <.*>:$/{fn=$2} /[[:space:]]b[a-z+-]*[[:space:]].*<e83_trap(\+0x[0-9a-f]+)?>/{print fn}' | sort -u)
echo "$trappers" | grep -q '^<_start>:$' || bad "auditoria do e83_trap: nao achou nem o _start"
extra=$(echo "$trappers" | grep -vE '^<(e83_trap|e83_dsi_isr|e83_vec_[a-z_]+|_start)>:$')
[ -z "$extra" ] || bad "funcao que reinicia o chip (e83_trap): $(echo $extra)"
# MAP e TPS so sao publicados pelo sensors_on_tooth: tem de haver quem o chame (ja faltou, e tudo passava).
"$OBJDUMP" -d "$OUT/e83_openems.elf" | grep -qE '[[:space:]](b|bl)[[:space:]]+[0-9a-f]+ <_ZN3ems3drv16sensors_on_tooth[^+]*>$' \
    || bad "sensors_on_tooth sem chamador no ELF: MAP e TPS nao seriam atualizados"
"$OBJDUMP" -d "$OUT/e83_openems.elf" | grep -qE '[[:space:]](b|bl)[[:space:]]+[0-9a-f]+ <_ZN3ems3drv16misfire_on_tooth[^+]*>$' \
    || bad "misfire_on_tooth sem chamador no ELF: falha de ignicao sem entrada"
for f in e83_sensor_teeth_tick e83_sensor_teeth_enable; do
    "$OBJDUMP" -d "$OUT/e83_openems.elf" | grep -qE "[[:space:]](b|bl)[[:space:]]+[0-9a-f]+ <$f>\$" \
        || bad "$f sem chamador no ELF (main_e83.cpp)"
done
# Watchdog: o tick (e83_tick_isr/e83_tick_hook) roda com o laco travado; se ele alcancar o kick, o watchdog nao
# pega o travamento (mpc5565/watchdog.h). Confere as chamadas diretas dos dois e do ecu_sched_watchdog_poll.
for f in e83_tick_isr e83_tick_hook ecu_sched_watchdog_poll; do
    body=$("$OBJDUMP" -d --no-show-raw-insn "$OUT/e83_openems.elf" | awk -v f="<$f>:" '$2 == f { p = 1; next } p && /^$/ { exit } p')
    [ -n "$body" ] || bad "funcao $f nao achada no ELF"
    echo "$body" | grep -Eq '<(e83_wdt_kick|iwdg_kick|_Z9iwdg_kickv)>' && bad "$f chama o kick do watchdog (o tick nao pode alimentar)"
done
# Portao do apagamento da NVM (mpc5565/flash_nvm.c): no build padrao, apagar e impossivel (a funcao so devolve 0).
# Liga-se de proposito, depois da bancada, com -DE83_NVM_ERASE_VERIFIED=1 (e esta conferencia muda junto).
body=$("$OBJDUMP" -d -M raw --no-show-raw-insn "$OUT/e83_openems.elf" \
       | awk '/<e83_nvm_port_erase_start>:/ { p = 1; next } p && /^$/ { exit } p { print $2 }' | tr '\n' ' ')
[ "$body" = "addi bclr " ] || bad "e83_nvm_port_erase_start nao e 'return false' (portao do apagamento ligado?): $body"
# Nenhum construtor estatico: os globais (o log da NVM inclusive) sao inicializados como constantes.
ia=$("$OBJDUMP" -h "$OUT/e83_openems.elf" | awk '$2 == ".init_array" { print $3 }')
[ $((16#${ia:-0})) -eq 0 ] || bad ".init_array com $((16#${ia:-0} / 4)) construtor(es): global sem inicializacao constante"
c=$("$NM" "$OUT/e83_openems.elf" | awk '$3 == "chip_idcode" { print $2 }'); [ "$c" = T ] || bad "chip_idcode nao e o do sysinfo.c (tipo $c)"

# Tamanhos: Flash = secoes carregadas da Flash (imagem da .data inclusa); RAM = .data + .bss contra 80 KB - pilha.
sz() { "$OBJDUMP" -h "$OUT/e83_openems.elf" | awk -v s="$1" '$2 == s { print $3 }'; }
flash=0; for s in .rchw .vectors .text .rodata .init_array .data; do h=$(sz $s); flash=$((flash + 16#${h:-0})); done
ram=$((16#$(sz .data) + 16#$(sz .bss)))
echo "link-openems: $(wc -l < "$OUT/mnem.txt") mnemonicos distintos, todos do e200z6: $([ -z "$fora" ] && echo sim || echo NAO)"
echo "link-openems: Flash $flash B de $((2 * 1024 * 1024 - 64)) B ($((flash * 100 / (2 * 1024 * 1024)))%); RAM .data+.bss $ram B de $((80 * 1024 - 8 * 1024)) B fora a pilha de 8 KB ($((ram * 100 / (72 * 1024)))%)"
echo "link-openems: $OUT/e83_openems.elf (mapa em $OUT/e83_openems.map)"
[ "$fail" = 0 ] && echo "link-openems: OK (link e auditoria; adaptador eTPU no lugar do agendador/CKP, HAL inerte onde falta driver; nunca rodou no chip)"
exit $fail
