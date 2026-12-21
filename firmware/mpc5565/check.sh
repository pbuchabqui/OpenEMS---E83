#!/bin/bash
# Verificacao estatica do crt0.S + mpc5565_e83.ld (MPC5565, GM ACDelco E83). NAO prova nada no chip.
# Monta o crt0, linka com um main de teste (laco vazio), e confere:
#   1. RCHW em 0x0 = 0x005A, vetor de reset em 0x4 = _start;
#   2. vetores nos mesmos 64 KB do IVPR, cada um em multiplo de 16; tabela do INTC com 232 entradas, 2 KB;
#   3. nenhum simbolo indefinido; Flash/RAM dentro dos limites (os ASSERT do linker);
#   4. todo mnemonico emitido (objdump -M raw) esta na Tabela 3-9 do e200z6 (e200z6_mnemonics.txt);
#   5. nenhum mtspr/mfspr para SPR fora da lista do e200z6 usada pelo crt0.
# Requer powerpc-linux-gnu-gcc-13 (ou CC_PPC). Sem ele, FALHA (um verde sem verificar nada nao vale).
set -u
cd "$(dirname "$0")"
CC=${CC_PPC:-powerpc-linux-gnu-gcc-13}
OBJDUMP=${OBJDUMP_PPC:-powerpc-linux-gnu-objdump}
NM=${NM_PPC:-powerpc-linux-gnu-nm}
command -v "$CC" >/dev/null || { echo "check: $CC ausente, NADA foi verificado"; exit 1; }
OUT=${BUILD_DIR:-/tmp/e83-build}/mpc5565
rm -rf "$OUT"; mkdir -p "$OUT"
ARCH="-mcpu=8548 -msoft-float -msdata=none -ffreestanding -fno-pic -O2 -g0"
fail=0
bad() { echo "check: FALHA: $*"; fail=1; }

cat > "$OUT/main_test.c" <<'EOF'
int main(void) { for (;;) { } }
EOF
"$CC" $ARCH -Wa,-mregnames -x assembler-with-cpp -I. -c crt0.S -o "$OUT/crt0.o" || exit 1
"$CC" $ARCH -Wall -Wextra -Werror -c "$OUT/main_test.c" -o "$OUT/main_test.o" || exit 1
"$CC" $ARCH -nostdlib -nostartfiles -static -Wl,--build-id=none -T mpc5565_e83.ld -Wl,--no-undefined -Wl,-Map,"$OUT/e83.map" \
    "$OUT/crt0.o" "$OUT/main_test.o" -o "$OUT/e83.elf" || { echo "check: FALHA no link"; exit 1; }

sym() { "$NM" "$OUT/e83.elf" | awk -v s="$1" '$3 == s { print $1 }'; }

# 1. RCHW e vetor de reset
w0=$("$OBJDUMP" -s -j .rchw "$OUT/e83.elf" | awk '/^ 0000/ { print $2; exit }')
w1=$("$OBJDUMP" -s -j .rchw "$OUT/e83.elf" | awk '/^ 0000/ { print $3; exit }')
[ "$w0" = "005a0000" ] || bad "RCHW em 0x0 = $w0, esperado 005a0000"
[ "$w1" = "$(sym _start)" ] || bad "vetor de reset em 0x4 = $w1, _start = $(sym _start)"

# 2. Vetores e tabela do INTC
vbase=$((16#$(sym e83_vectors))); vend=$((16#$(sym e83_vectors_end)))
[ $((vbase >> 16)) -eq $(((vend - 1) >> 16)) ] || bad "vetores atravessam 64 KB"
for v in $("$NM" "$OUT/e83.elf" | awk '$3 ~ /^e83_vec_/ { print $1 }'); do
    a=$((16#$v)); [ $((a & 15)) -eq 0 ] || bad "vetor em 0x$v nao alinhado em 16"
    [ $((a >> 16)) -eq $((vbase >> 16)) ] || bad "vetor em 0x$v fora dos 64 KB do IVPR"
done
nvec=$("$NM" "$OUT/e83.elf" | grep -c ' e83_vec_')
[ "$nvec" -eq 18 ] || bad "esperados 18 vetores (IVOR0-8, 10-15 e 32-34, externa incluida), achei $nvec"
t=$((16#$(sym e83_isr_table)))
[ $((t & 0x7FF)) -eq 0 ] || bad "tabela do INTC nao alinhada em 2 KB"
tsz=$("$OBJDUMP" -h "$OUT/e83.elf" | awk '$2 == ".isr_table" { print $3 }')
[ $((16#$tsz)) -eq $((232 * 4)) ] || bad ".isr_table tem 0x$tsz bytes, esperado 232 x 4"

# 3. Simbolos indefinidos (o --no-undefined ja barra; confere de novo)
u=$("$NM" -u "$OUT/e83.elf"); [ -z "$u" ] || bad "indefinidos: $u"

# 4. Mnemonicos contra o e200z6
grep -v '^#' e200z6_mnemonics.txt | sort -u > "$OUT/z6.txt"
# O objdump chama de "sync" o opcode 0x7C0004AC, que no e200z6 e o msync (Tabela 3-9). So esse encoding vira
# msync; qualquer outro sync (lwsync = 0x7C2004AC, por exemplo) fica com o nome e reprova.
"$OBJDUMP" -d -M raw "$OUT/e83.elf" \
    | awk -F'\t' 'NF >= 3 { split($3, a, " "); m = a[1]; if (m == "" || m == ".long") next;
                            if (m == "sync" && $2 ~ /^7c 00 04 ac/) m = "msync"; print m }' | sort -u > "$OUT/mnem.txt"
fora=$(comm -23 "$OUT/mnem.txt" "$OUT/z6.txt" | tr '\n' ' ')
[ -z "$fora" ] || bad "mnemonicos fora da Tabela 3-9 do e200z6: $fora"

# 5. SPRs: so os da Fig. 3-2 do RM/CORE que o crt0 precisa (1/8/9 = XER/LR/CTR, que o modo cru mostra como mtspr)
ok_spr=" 1 8 9 26 27 63 284 285 400 401 402 403 404 405 406 407 408 410 411 412 413 414 415 528 529 530 572 1008 1013 "
# objdump sem bytes: "<end>:\tmtspr   1013,r3" (mnemonico e operandos no mesmo campo, separados por espacos).
sprs=$("$OBJDUMP" -d -M raw --no-show-raw-insn "$OUT/e83.elf" \
    | awk -F'\t' 'NF >= 2 { split($2, a, " "); if (a[1] != "mtspr" && a[1] != "mfspr") next;
                            split(a[2], o, ","); print (a[1] == "mtspr") ? o[1] : o[2] }' | sort -un)
[ -n "$sprs" ] || bad "nenhum mtspr/mfspr lido (o parser do objdump quebrou?)"
for s in $sprs; do
    case "$ok_spr" in *" $s "*) ;; *) bad "SPR $s nao esta na lista conferida do e200z6" ;; esac
done

flash=0
for h in $("$OBJDUMP" -h "$OUT/e83.elf" | awk '$2 ~ /^\.(rchw|vectors|text|isr_table|rodata|init_array|data)$/ { print $3 }'); do
    flash=$((flash + 16#$h))
done
echo "check: $(wc -l < "$OUT/mnem.txt") mnemonicos distintos, todos no e200z6; Flash usada ${flash} B; ELF em $OUT/e83.elf"
[ "$fail" = 0 ] && echo "check: OK (estatico; nao executado no chip)"
exit $fail
