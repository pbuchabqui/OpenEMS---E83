#!/usr/bin/env bash
# Simulacao da falha de ignicao. Uso: ./run.sh [limiar em por mil]   (sem argumento: o do patch 0009)
#   --compila   so compila (usado pelo link_openems.sh para o simulador nao apodrecer)
# Usa a arvore do OpenEMS ja com os patches, deixada pelo link_openems.sh (BUILD_DIR, padrao /tmp/e83-build).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
oe=${BUILD_DIR:-/tmp/e83-build}/openems_link/oe/src
[ -f "$oe/engine/misfire_detect.cpp" ] || { echo "sim_misfire: falta $oe; rode antes firmware/openems_link/link_openems.sh" >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp -r "$oe" "$tmp/src"
only_build=0
if [ "${1:-}" = --compila ]; then
    only_build=1
elif [ $# -gt 0 ]; then
    [[ $1 =~ ^[0-9]+$ ]] || { echo "sim_misfire: limiar invalido: $1" >&2; exit 1; }
    h="$tmp/src/engine/misfire_detect.h"
    sed -i -E "s/(kMisfireDropPermille *= *)[0-9]+;/\1$1;/" "$h"
    grep -qE "kMisfireDropPermille *= *$1;" "$h" || { echo "sim_misfire: nao achei kMisfireDropPermille" >&2; exit 1; }
fi
${HOSTCXX:-g++} -std=c++17 -O2 -Wall -Wextra -DEMS_HOST_TEST -I"$tmp/src" "$here/sim_misfire.cpp" \
    "$tmp/src/engine/misfire_detect.cpp" "$tmp/src/engine/engine_config.cpp" -o "$tmp/sim"
[ $only_build = 1 ] || "$tmp/sim"
