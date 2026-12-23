#!/usr/bin/env bash
# Simulacao da saida do corte de desaceleracao com a embreagem acionada (patch 0010). Uso: ./run.sh
#   --compila   so compila (usado pelo link_openems.sh para o simulador nao apodrecer)
# Usa a arvore do OpenEMS ja com os patches, deixada pelo link_openems.sh (BUILD_DIR, padrao /tmp/e83-build).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
oe=${BUILD_DIR:-/tmp/e83-build}/openems_link/oe
[ -f "$oe/src/engine/fuel_calc.cpp" ] || { echo "sim_corte: falta $oe; rode antes firmware/openems_link/link_openems.sh" >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Os mesmos fontes do motor que o precision-test do OpenEMS liga no host.
srcs=$(make -C "$oe" --no-print-directory -s --eval='pp: ; @echo SRC=$(ENGINE_SRC) $(DRV_SRC) $(APP_SRC) $(HAL_COMMON_SRC)' pp 2>/dev/null \
       | sed -n 's/^SRC=//p')
[ -n "$srcs" ] || { echo "sim_corte: nao li as listas de fontes do Makefile" >&2; exit 1; }
list="$here/sim_corte.cpp $oe/src/hal/stm32h562/timer.cpp $oe/src/hal/stm32h562/system.cpp"
for s in $srcs; do list="$list $oe/$s"; done
n=0
for s in $list; do
    n=$((n + 1))
    echo "${HOSTCXX:-g++} -std=c++17 -O2 -DEMS_HOST_TEST -DEMS_BOARD_RGT6 -DEMS_TUNING_CAN=1 -I$oe -I$oe/src -c $s -o $tmp/$n.o"
done | xargs -d '\n' -P"$(nproc)" -I{} sh -c '{}'
${HOSTCXX:-g++} "$tmp"/*.o -o "$tmp/sim" -lm
[ "${1:-}" = --compila ] || "$tmp/sim"
