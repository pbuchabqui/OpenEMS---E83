#!/usr/bin/env bash
# Uma vez: popular firmware/etpu/lib e e83 a partir do legado aistudio e commitar.
# Depois deste commit, o check.sh usa so os caminhos canonicos (sem fallback).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
AS=public/assets/aistudio
mkdir -p firmware/etpu/lib firmware/etpu/e83

cp -f "$AS/etpu_cam_ae66eeaa.c"      firmware/etpu/lib/etpu_cam.c
cp -f "$AS/etpu_cam_bd06609a.h"      firmware/etpu/lib/etpu_cam.h
cp -f "$AS/etpu_crank_3be1b3b2.c"    firmware/etpu/lib/etpu_crank.c
cp -f "$AS/etpu_crank_ea0662ff.h"    firmware/etpu/lib/etpu_crank.h
cp -f "$AS/etpu_fuel_9a90a097.c"     firmware/etpu/lib/etpu_fuel.c
cp -f "$AS/etpu_fuel_d14783f2.h"     firmware/etpu/lib/etpu_fuel.h
cp -f "$AS/etpu_spark_1b855a36.c"    firmware/etpu/lib/etpu_spark.c
cp -f "$AS/etpu_spark_dc24c195.h"    firmware/etpu/lib/etpu_spark.h
cp -f "$AS/etpu_knock_f3414658.c"    firmware/etpu/lib/etpu_knock.c
cp -f "$AS/etpu_knock_a4af9313.h"    firmware/etpu/lib/etpu_knock.h
cp -f "$AS/etpu_tg_5dde0fc1.c"       firmware/etpu/lib/etpu_tg.c
cp -f "$AS/etpu_tg_75d1b93b.h"       firmware/etpu/lib/etpu_tg.h
cp -f "$AS/etpu_util_4719d7c7.c"     firmware/etpu/lib/etpu_util.c
cp -f "$AS/etpu_util_ced1a3bc.h"     firmware/etpu/lib/etpu_util.h
cp -f "$AS/etpu_struct_bb264258.h"   firmware/etpu/lib/etpu_struct.h
cp -f "$AS/etpu_init_60383a30.c"     firmware/etpu/e83/etpu_init.c
test -f firmware/etpu/lib/knock_filter.c || cp -f "$AS/knock_filter_7aecd327.c" firmware/etpu/lib/knock_filter.c

git add firmware/etpu/lib firmware/etpu/e83
git status --short firmware/etpu/
git commit -m "firmware(etpu): add canonical NXP lib + e83 sources (finish migration)"
echo "OK. Rode: cd firmware/mpc5565 && ./check.sh"
