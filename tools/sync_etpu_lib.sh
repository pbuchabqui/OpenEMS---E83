#!/usr/bin/env bash
# Copia os fontes eTPU de public/assets/aistudio/ (nomes com hash do AI Studio)
# para firmware/etpu/lib/ e firmware/etpu/e83/ com nomes limpos.
# Uso (na raiz do repo):
#   ./tools/sync_etpu_lib.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
AS="$ROOT/public/assets/aistudio"
LIB="$ROOT/firmware/etpu/lib"
E83="$ROOT/firmware/etpu/e83"
mkdir -p "$LIB" "$E83"

map_copy() {
  local src="$1" dest="$2"
  if [[ ! -f "$AS/$src" ]]; then
    echo "aviso: origem ausente: $AS/$src" >&2
    return 1
  fi
  cp -f "$AS/$src" "$dest"
  echo "OK  $src -> ${dest#$ROOT/}"
}

map_copy etpu_cam_ae66eeaa.c      "$LIB/etpu_cam.c"
map_copy etpu_cam_bd06609a.h      "$LIB/etpu_cam.h"
map_copy etpu_crank_3be1b3b2.c    "$LIB/etpu_crank.c"
map_copy etpu_crank_ea0662ff.h    "$LIB/etpu_crank.h"
map_copy etpu_fuel_9a90a097.c     "$LIB/etpu_fuel.c"
map_copy etpu_fuel_d14783f2.h     "$LIB/etpu_fuel.h"
map_copy etpu_spark_1b855a36.c    "$LIB/etpu_spark.c"
map_copy etpu_spark_dc24c195.h    "$LIB/etpu_spark.h"
map_copy etpu_knock_f3414658.c    "$LIB/etpu_knock.c"
map_copy etpu_knock_a4af9313.h    "$LIB/etpu_knock.h"
map_copy etpu_tg_5dde0fc1.c       "$LIB/etpu_tg.c"
map_copy etpu_tg_75d1b93b.h       "$LIB/etpu_tg.h"
map_copy etpu_util_4719d7c7.c     "$LIB/etpu_util.c"
map_copy etpu_util_ced1a3bc.h     "$LIB/etpu_util.h"
map_copy etpu_struct_bb264258.h   "$LIB/etpu_struct.h"
map_copy etpu_init_60383a30.c     "$E83/etpu_init.c"

# knock_filter e codigo proprio; se ja estiver em lib/, nao sobrescrever
if [[ -f "$AS/knock_filter_7aecd327.c" && ! -f "$LIB/knock_filter.c" ]]; then
  map_copy knock_filter_7aecd327.c "$LIB/knock_filter.c"
fi

echo
echo "Pronto. Headers gerados (*_auto.h) continuam em firmware/etpu1/."
echo "Rode: cd firmware/mpc5565 && ./check.sh"
