#!/bin/bash
# Verificacao estatica do crt0.S + mpc5565_e83.ld (MPC5565, GM ACDelco E83). NAO prova nada no chip.
# Monta o crt0 (e a variante -DE83_TRAP_HANG), linka com um main de teste que tem .data, .bss, .rodata e um
# construtor, com --orphan-handling=error, e confere:
#   1. RCHW em 0x0 = 0x005A, vetor de reset em 0x4 = _start;
#   2. vetores nos mesmos 64 KB do IVPR, cada um em multiplo de 16; tabela do INTC com 232 entradas, 2 KB;
#   3. nenhum simbolo indefinido; Flash/RAM dentro dos limites (os ASSERT do linker); .data/.bss/.rodata/
#      .init_array no lugar, _sidata = LMA da .data, imagem dentro da Flash;
#   4. todo mnemonico emitido (objdump -M raw) esta na Tabela 3-9 do e200z6 (e200z6_mnemonics.txt);
#   5. nenhum mtspr/mfspr para SPR fora da lista do e200z6 usada pelo crt0;
#   6. crt0 + rt.c + biblioteca eTPU (AN4907) + etpu_init.c, com os headers eTPU1 de firmware/etpu1/: compila sem
#      avisos (fora o #warning de pinagem provisoria), linka sem indefinidos, etpu_code = 9172 B (imagem eTPU1;
#      a do eTPU2 reprova) e passa pelas mesmas auditorias 4 e 5;
#   7. HAL clock.c/flash_biu.c: o clock.h aceita os cristais validos e barra os invalidos; a escrita do
#      FLASH_BIUCR fica na SRAM, e chamada por bctrl e nao le memoria; etpu_init.c reprova clock diferente
#      de 80 MHz; os headers compilam em C++17 com extern "C";
#   8. INTC e base de tempo: tabela de ISRs no inicio da SRAM com a imagem em e83_trap; IVOR10 no e83_dec_isr,
#      que limpa TSR[DIS] antes do C e nao toca no INTC; e83_tick_isr forte no link completo;
#   9. imagem de bancada (build_bancada.sh, com a serial ligada e desligada): _start no endereco de carga, nada
#      fora da SRAM, tamanho multiplo de 128, ECC so do fim da imagem ao fim da SRAM, sem driver de Flash nem eTPU;
#      teste de host do relatorio e da serial por espera.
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

# main de teste com .data, .bss, .rodata e um construtor, para que o linker posicione as quatro secoes que o
# crt0 copia, zera ou percorre (com tudo vazio, um erro nelas passaria despercebido).
cat > "$OUT/main_test.c" <<'EOF'
volatile unsigned int t_data[4] = { 1u, 2u, 3u, 4u };
volatile unsigned int t_bss[16];
const unsigned int t_rodata[8] = { 9u, 8u, 7u, 6u, 5u, 4u, 3u, 2u };
static void __attribute__((constructor)) t_ctor(void) { t_bss[0] = t_rodata[0]; }
int main(void) { for (;;) { t_bss[1] = t_data[0] + t_rodata[1]; } }
EOF
"$CC" $ARCH -Wa,-mregnames -x assembler-with-cpp -I. -c crt0.S -o "$OUT/crt0.o" || exit 1
"$CC" $ARCH -Wa,-mregnames -x assembler-with-cpp -I. -DE83_TRAP_HANG -c crt0.S -o "$OUT/crt0_hang.o" \
    || { echo "check: FALHA ao montar com -DE83_TRAP_HANG"; exit 1; }
"$CC" $ARCH -Wall -Wextra -Werror -c "$OUT/main_test.c" -o "$OUT/main_test.o" || exit 1
# --orphan-handling=error: qualquer secao que o script nao posicione (.got, .got2, .dynamic de um GCC com PIE
# por padrao, por exemplo) reprova o link.
"$CC" $ARCH -nostdlib -nostartfiles -static -no-pie -Wl,--build-id=none -Wl,--orphan-handling=error \
    -T mpc5565_e83.ld -Wl,--no-undefined -Wl,-Map,"$OUT/e83.map" \
    "$OUT/crt0.o" "$OUT/main_test.o" -o "$OUT/e83.elf" || { echo "check: FALHA no link"; exit 1; }

sym() { "$NM" "$OUT/e83.elf" | awk -v s="$1" '$3 == s { print $1 }'; }

# 1. RCHW e vetor de reset
w0=$("$OBJDUMP" -s -j .rchw "$OUT/e83.elf" | awk '/^ 0000/ { print $2; exit }')
w1=$("$OBJDUMP" -s -j .rchw "$OUT/e83.elf" | awk '/^ 0000/ { print $3; exit }')
[ "$w0" = "005a0000" ] || bad "RCHW em 0x0 = $w0, esperado 005a0000"
[ "$w1" = "$(sym _start)" ] || bad "vetor de reset em 0x4 = $w1, _start = $(sym _start)"

# 1b. NVM em L4/L5 (nvm_layout.h): simbolos do linker iguais ao header, e nada carregado da Flash entre o fim do
# RCHW e o M0 (particoes 1-2 sem codigo: gravar a NVM com a busca na mesma particao travaria a CPU).
hdr() { awk -v k="$1" '$1 == "#define" && $2 == k { sub(/u$/, "", $3); print $3 }' nvm_layout.h; }
[ "$((16#$(sym e83_nvm_block_a)))" -eq "$(($(hdr E83_NVM_BLOCK_A)))" ] || bad "e83_nvm_block_a do linker difere do nvm_layout.h"
[ "$((16#$(sym e83_nvm_block_b)))" -eq "$(($(hdr E83_NVM_BLOCK_B)))" ] || bad "e83_nvm_block_b do linker difere do nvm_layout.h"
low=""
while read -r nm sz lma; do
    [ "$nm" = ".rchw" ] && continue
    [ $((16#$sz)) -gt 0 ] && [ $((16#$lma)) -lt $((16#40000)) ] && low="$low $nm"
done < <("$OBJDUMP" -h "$OUT/e83.elf" | awk '$2 ~ /^\./ { print $2, $3, $5 }')
[ -n "$("$OBJDUMP" -h "$OUT/e83.elf" | awk '$2 == ".text"')" ] || bad "objdump -h sem .text (parser quebrou?)"
[ -z "$low" ] || bad "secoes carregadas abaixo do M0:$low"

# 2. Vetores e tabela do INTC
vbase=$((16#$(sym e83_vectors))); vend=$((16#$(sym e83_vectors_end)))
[ $((vbase >> 16)) -eq $(((vend - 1) >> 16)) ] || bad "vetores atravessam 64 KB"
for v in $("$NM" "$OUT/e83.elf" | awk '$3 ~ /^e83_vec_/ { print $1 }'); do
    a=$((16#$v)); [ $((a & 15)) -eq 0 ] || bad "vetor em 0x$v nao alinhado em 16"
    [ $((a >> 16)) -eq $((vbase >> 16)) ] || bad "vetor em 0x$v fora dos 64 KB do IVPR"
done
nvec=$("$NM" "$OUT/e83.elf" | grep -c ' e83_vec_')
[ "$nvec" -eq 18 ] || bad "esperados 18 vetores (IVOR0-8, 10-15 e 32-34, externa incluida), achei $nvec"
t=$((16#$(sym e83_isr_table))); te=$((16#$(sym e83_isr_table_end)))
[ $((t & 0x7FF)) -eq 0 ] || bad "tabela do INTC nao alinhada em 2 KB"
[ $((te - t)) -eq $((232 * 4)) ] || bad "tabela do INTC tem $((te - t)) bytes, esperado 232 x 4"
# Na SRAM (o intc.c escreve nela) e no inicio da .data (o crt0 copia a imagem da Flash).
[ "$t" -eq $((16#40000000)) ] || bad "tabela do INTC em 0x$(printf %x $t), esperado o inicio da .data em 0x4000_0000"
# Imagem inicial: as 232 entradas apontam para e83_trap (fonte sem handler reinicia o chip).
ntrap=$("$OBJDUMP" -s -j .data --start-address=$t --stop-address=$te "$OUT/e83.elf" \
    | awk -v w="$(sym e83_trap)" '/^ 4/ { for (i = 2; i <= 5; i++) if ($i == w) n++ } END { print n + 0 }')
[ "$ntrap" -eq 232 ] || bad "imagem da tabela do INTC: $ntrap de 232 entradas em e83_trap"
# IVOR10 vai para o handler do decrementer, que limpa o TSR (SPR 336) antes de chamar o C e nao toca no INTC.
"$OBJDUMP" -d "$OUT/e83.elf" | awk '/<e83_vec_decrementer>:/ { getline; print; exit }' | grep -q '<e83_dec_isr>' \
    || bad "e83_vec_decrementer nao desvia para e83_dec_isr"
dec=$("$OBJDUMP" -d -M raw --no-show-raw-insn "$OUT/e83.elf" | awk '/<e83_dec_isr>:/ { p = 1; next } p && /^$/ { exit } p')
echo "$dec" | awk '/mtspr[ \t]+336,/ { m = NR } /bl[ \t].*<e83_tick_isr>/ { b = NR } END { exit !(m && b && m < b) }' \
    || bad "e83_dec_isr nao limpa o TSR (mtspr 336) antes de chamar e83_tick_isr"
echo "$dec" | grep -q 'addis[[:space:]]\+r3,0,2048$' || bad "e83_dec_isr nao grava TSR[DIS] = 0x0800_0000"
# INTC = 0xFFF4_8000: em modo cru o lis sai como "addis rN,0,-12".
echo "$dec" | grep -q 'addis[[:space:]]\+r[0-9]\+,0,-12$' && bad "e83_dec_isr acessa o INTC (o DEC nao e fonte do INTC)"
echo "$("$OBJDUMP" -d -M raw --no-show-raw-insn "$OUT/e83.elf" | awk '/<e83_external_isr>:/ { p = 1; next } p && /^$/ { exit } p')" \
    | grep -q 'addis[[:space:]]\+r[0-9]\+,0,-12$' || bad "o padrao do INTC (addis rN,0,-12) nao casa nem no e83_external_isr"

# 3. Simbolos indefinidos (o --no-undefined ja barra; confere de novo)
u=$("$NM" -u "$OUT/e83.elf"); [ -z "$u" ] || bad "indefinidos: $u"

# 3b. Secoes que o crt0 copia/zera/percorre: presentes, no lugar certo, e a imagem da .data dentro da Flash.
sec() { "$OBJDUMP" -h "$OUT/e83.elf" | awk -v s="$1" -v f="$2" '$2 == s { print $f }'; }
for s in .data .bss .rodata .init_array; do
    [ -n "$(sec $s 3)" ] && [ $((16#$(sec $s 3))) -gt 0 ] || bad "secao $s vazia ou ausente no ELF de teste"
done
[ $((16#$(sec .data 4))) -eq $((16#40000000)) ] || bad ".data nao comeca em 0x4000_0000"
dlma=$((16#$(sec .data 5))); dsz=$((16#$(sec .data 3)))
[ "$dlma" -eq $((16#$(sym _sidata))) ] || bad "_sidata difere da LMA da .data"
[ "$dlma" -ge $((16#$(sec .init_array 4) + 16#$(sec .init_array 3))) ] || bad "LMA da .data sobrepoe a .init_array"
[ $((dlma + dsz)) -le $((2 * 1024 * 1024 - 64)) ] || bad "imagem da .data passa do fim da Flash"
# IVOR2: so a leitura protegida da NVM retoma; o resto vai para o e83_trap. O endereco comparado e o lwz da copia.
"$OBJDUMP" -d "$OUT/e83.elf" | awk '/<e83_vec_dsi>:/ { getline; print; exit }' | grep -q '<e83_dsi_isr>' \
    || bad "e83_vec_dsi nao desvia para e83_dsi_isr"
dsi=$("$OBJDUMP" -d -M raw --no-show-raw-insn "$OUT/e83.elf" | awk '/<e83_dsi_isr>:/ { p = 1; next } p && /^$/ { exit } p')
echo "$dsi" | grep -q '<e83_trap>' || bad "e83_dsi_isr nao cai no e83_trap fora da leitura protegida"
ld=$((16#$(sym e83_nvm_safe_ld)))
echo "$dsi" | grep -q "addis[[:space:]]\+r4,0,$(( (ld + 0x8000) >> 16 ))\$" || bad "e83_dsi_isr nao compara com e83_nvm_safe_ld (parte alta)"
echo "$dsi" | grep -q "addi[[:space:]]\+r4,r4,$(( ((ld & 0xFFFF) ^ 0x8000) - 0x8000 ))\$" || bad "e83_dsi_isr nao compara com e83_nvm_safe_ld (parte baixa)"
"$OBJDUMP" -d -M raw --no-show-raw-insn --start-address=$ld --stop-address=$((ld + 4)) "$OUT/e83.elf" \
    | grep -q 'lwz[[:space:]]\+r7,0(r3)' || bad "e83_nvm_safe_ld nao e o lwz da copia"
[ $((16#$(sec .bss 4))) -eq $((16#$(sym _sbss))) ] || bad "_sbss difere do inicio da .bss"
[ $((16#$(sym __init_array_end) - 16#$(sym __init_array_start))) -eq 4 ] || bad "esperado 1 construtor na .init_array"

# 4 e 5. Auditoria de um ELF: mnemonicos contra a Tabela 3-9 do e200z6 e SPRs contra a lista conferida.
grep -v '^#' e200z6_mnemonics.txt | sort -u > "$OUT/z6.txt"
# SPRs da Fig. 3-2 do RM/CORE que o codigo usa (1/8/9 = XER/LR/CTR, que o modo cru mostra como mtspr/mfspr;
# 22/54 = DEC/DECAR, 268/269 = leitura de TBL/TBU, 336/340 = TSR/TCR, 272-274 = SPRG0-2 do e83_dsi_isr, CORE 2.8).
ok_spr=" 1 8 9 22 26 27 54 63 268 269 272 273 274 284 285 336 340 400 401 402 403 404 405 406 407 408 410 411 412 413 414 415 528 529 530 572 1008 1013 "
audit() {   # $1 = ELF, $2 = arquivo de saida com os mnemonicos
    # O objdump chama de "sync" o opcode 0x7C0004AC, que no e200z6 e o msync (Tabela 3-9). So esse encoding vira
    # msync; qualquer outro sync (lwsync = 0x7C2004AC, por exemplo) fica com o nome e reprova.
    "$OBJDUMP" -d -M raw "$1" \
        | awk -F'\t' 'NF >= 3 { split($3, a, " "); m = a[1]; if (m == "" || m == ".long") next;
                                if (m == "sync" && $2 ~ /^7c 00 04 ac/) m = "msync"; print m }' | sort -u > "$2"
    local fora; fora=$(comm -23 "$2" "$OUT/z6.txt" | tr '\n' ' ')
    [ -z "$fora" ] || bad "$(basename "$1"): mnemonicos fora da Tabela 3-9 do e200z6: $fora"
    # objdump sem bytes: "<end>:\tmtspr   1013,r3" (mnemonico e operandos no mesmo campo, separados por espacos).
    local sprs s; sprs=$("$OBJDUMP" -d -M raw --no-show-raw-insn "$1" \
        | awk -F'\t' 'NF >= 2 { split($2, a, " "); if (a[1] != "mtspr" && a[1] != "mfspr") next;
                                split(a[2], o, ","); print (a[1] == "mtspr") ? o[1] : o[2] }' | sort -un)
    [ -n "$sprs" ] || bad "$(basename "$1"): nenhum mtspr/mfspr lido (o parser do objdump quebrou?)"
    for s in $sprs; do
        case "$ok_spr" in *" $s "*) ;; *) bad "$(basename "$1"): SPR $s nao esta na lista conferida do e200z6" ;; esac
    done
}
flash_of() {
    local f=0 h
    for h in $("$OBJDUMP" -h "$1" | awk '$2 ~ /^\.(rchw|vectors|text|rodata|init_array|data)$/ { print $3 }'); do
        f=$((f + 16#$h))
    done
    echo $f
}
ram_of() {
    local r=0 h
    for h in $("$OBJDUMP" -h "$1" | awk '$2 ~ /^\.(data|bss)$/ { print $3 }'); do r=$((r + 16#$h)); done
    echo $r
}
audit "$OUT/e83.elf" "$OUT/mnem.txt"
echo "check: crt0: $(wc -l < "$OUT/mnem.txt") mnemonicos distintos; Flash $(flash_of "$OUT/e83.elf") B; $OUT/e83.elf"

# 6. crt0 + rt.c + biblioteca eTPU (AN4907, eTPU1) + etpu_init.c, com um main que chama e83_etpu_init/start.
#    Fontes canonicos: firmware/etpu/lib/ (API NXP) e firmware/etpu/e83/ (init da placa).
#    Headers gerados (*_auto.h, etpu_set.h) em firmware/etpu1/.
REPO=$(cd ../.. && pwd)
LIB="$REPO/firmware/etpu/lib"
E83DIR="$REPO/firmware/etpu/e83"
E="$OUT/etpu"; mkdir -p "$E"
for n in etpu_util etpu_crank etpu_cam etpu_fuel etpu_spark etpu_knock; do
    [ -f "$LIB/$n.c" ] || bad "fonte $n.c nao achado em firmware/etpu/lib/"
    cp "$LIB/$n.c" "$E/$n.c"
    [ -f "$LIB/$n.h" ] && cp "$LIB/$n.h" "$E/$n.h"
done
[ -f "$LIB/etpu_struct.h" ] && cp "$LIB/etpu_struct.h" "$E/etpu_struct.h"
[ -f "$E83DIR/etpu_init.c" ] || bad "fonte etpu_init.c nao achado em firmware/etpu/e83/"
cp "$E83DIR/etpu_init.c" "$E83DIR"/*.h "$E/"
for n in etpu_util.c etpu_crank.c etpu_cam.c etpu_fuel.c etpu_spark.c etpu_knock.c etpu_init.c; do
    [ -f "$E/$n" ] || bad "fonte $n ausente apos copia de firmware/etpu/"
done
cat > "$E/main_etpu.c" <<'EOF2'
#include <stdint.h>
#include "clock.h"
#include "flash_biu.h"
#include "intc.h"
#include "timebase.h"
#include "watchdog.h"
#include "sysinfo.h"
#include "nvm_layout.h"
#include "flash_nvm.h"
int32_t e83_etpu_init(void);
void e83_etpu_start(void);
void e83_trap(void) __attribute__((noreturn));
volatile int32_t e83_clock_err;
volatile int32_t e83_etpu_err;
volatile uint32_t e83_sw0_count;
volatile uintptr_t e83_nvm_refs[3];
static void sw0_isr(void) { e83_intc_sw_clear(0u); e83_sw0_count = e83_sw0_count + 1u; }
int main(void)
{
    /* Sequencia de referencia: sem clock certo nao ha eTPU (tempos errados); o trap reinicia o chip. */
    e83_clock_err = e83_clock_init();
    if (e83_clock_err != E83_CLOCK_OK) {
        e83_trap();
    }
    e83_flash_biu_init();
    e83_nvm_flash_init(1);   /* PLL travado e BIU ajustada: libera gravar/apagar a NVM (errata e605) */
    /* Com o clock final: base de tempo, handlers do INTC e so entao MSR[EE] (o crt0 sai com EE = 0). */
    e83_reset_cause_capture();
    e83_timebase_init();
    e83_wdt_start(E83_WDT_N_BOOT);
    if (e83_intc_install(0u, sw0_isr, 1u) != E83_INTC_OK) {
        e83_trap();
    }
    e83_etpu_err = e83_etpu_init();
    if (e83_etpu_err == 0) {
        e83_etpu_start();
    }
    e83_irq_enable();
    e83_intc_sw_raise(0u);
    e83_wdt_set_period(E83_WDT_N_RUN);
    /* NVM: so referencias para o link e a auditoria. Esta imagem e a de bring-up: nada de gravar nem apagar a
       Flash nela (a 1a gravacao na bancada e manual, ver flash_nvm.h). */
    e83_nvm_refs[0] = (uintptr_t)e83_nvm_port_read;
    e83_nvm_refs[1] = (uintptr_t)e83_nvm_port_program;
    e83_nvm_refs[2] = (uintptr_t)e83_nvm_port_erase_start + (uintptr_t)e83_nvm_port_erase_poll +
                      (uintptr_t)e83_nvm_port_erase_enabled;
    for (;;) {
        e83_wdt_kick();
        uint32_t t0 = micros();
        e83_delay_us(100u);
        (void)(micros() - t0 + millis() + e83_ticks() + chip_idcode() + e83_last_reset.rsr);
    }
}
EOF2
# E83_XTAL_HZ: o cristal da E83 ainda nao foi medido. 8 MHz aqui so para compilar a verificacao; o firmware real
# tem de passar o valor medido (clock.h falha sem ele).
XTAL_CHECK=8000000
CFL="$ARCH -std=c99 -Wall -Wextra -Werror -Wno-error=cpp -I$E -I../etpu1 -I. -DE83_XTAL_HZ=$XTAL_CHECK"
objs="$OUT/crt0.o"
"$CC" $ARCH -std=c99 -Wall -Wextra -Werror -fno-builtin -fno-tree-loop-distribute-patterns -c rt.c -o "$E/rt.o" \
    || bad "rt.c nao compila"
objs="$objs $E/rt.o"
for n in clock flash_biu intc timebase watchdog sysinfo flash_nvm uart; do
    "$CC" $ARCH -std=c99 -Wall -Wextra -Werror -I. -DE83_XTAL_HZ=$XTAL_CHECK -c $n.c -o "$E/$n.o" || bad "$n.c nao compila"
    objs="$objs $E/$n.o"
done
# clock.h: os _Static_assert aceitam os cristais com MFD inteiro para 80 MHz e barram os invalidos.
for x in 8000000 10000000 16000000 20000000; do
    "$CC" $ARCH -std=c99 -Werror -I. -DE83_XTAL_HZ=$x -c clock.c -o "$E/clock_$x.o" 2>/dev/null || bad "clock.c reprovou cristal valido $x Hz"
done
for x in 12000000 25000000 4000000; do
    "$CC" $ARCH -std=c99 -I. -DE83_XTAL_HZ=$x -c clock.c -o "$E/clock_$x.o" 2>/dev/null && bad "clock.c aceitou cristal invalido $x Hz"
done
"$CC" $ARCH -std=c99 -I. -c clock.c -o "$E/clock_none.o" 2>/dev/null && bad "clock.c compilou sem E83_XTAL_HZ"
# etpu_init.c (SYS_FREQ_HZ = 80 MHz) tem de reprovar se o FMPLL for configurado para outro clock.
"$CC" $CFL -DE83_FSYS_HZ=96000000u -DE83_FMAX_HZ=114000000u -c "$E/etpu_init.c" -o "$E/etpu_init_96.o" 2> "$E/etpu_96.err" \
    && bad "etpu_init.c aceitou E83_FSYS_HZ diferente de SYS_FREQ_HZ"
grep -q 'SYS_FREQ_HZ do eTPU difere' "$E/etpu_96.err" || bad "etpu_init.c: o assert de SYS_FREQ_HZ nao disparou"
# Os headers servem ao codigo C++17 do OpenEMS (extern "C", static_assert).
CXX="${CXX_PPC:-powerpc-linux-gnu-g++-13}"
if command -v "$CXX" > /dev/null; then
    printf '#include "clock.h"\n#include "flash_biu.h"\n#include "intc.h"\n#include "timebase.h"\nextern \"C\" uint32_t millis(void) noexcept;\nextern \"C\" uint32_t micros(void) noexcept;\nint f() { e83_flash_biu_init(); e83_irq_enable(); return e83_clock_init() + (int)millis(); }\n' > "$E/hdr.cpp"
    "$CXX" $ARCH -std=c++17 -Wall -Wextra -Werror -I. -DE83_XTAL_HZ=$XTAL_CHECK -c "$E/hdr.cpp" -o "$E/hdr.o" \
        || bad "clock.h/flash_biu.h nao compilam em C++17"
    "$NM" "$E/hdr.o" | grep -q ' U e83_clock_init$' || bad "clock.h sem extern \"C\" (nome C++ mutilado)"
    "$NM" "$E/hdr.o" | grep -q ' U millis$' || bad "timebase.h sem extern \"C\" (millis mutilado)"
else
    bad "$CXX nao encontrado: headers nao testados em C++"
fi
for n in etpu_util etpu_crank etpu_cam etpu_fuel etpu_spark etpu_knock etpu_init main_etpu; do
    # -Wno-error=cpp: o #warning de pinagem provisoria do etpu_init.c (E83_PINOUT_CONFIRMADO) avisa, nao reprova.
    "$CC" $CFL -c "$E/$n.c" -o "$E/$n.o" 2> "$E/$n.err" || { bad "$n.c nao compila: $(grep -m1 error "$E/$n.err")"; continue; }
    # Conta os avisos do compilador; so o #warning (-Wcpp) do etpu_init.c e tolerado, e so nele.
    if [ "$n" = etpu_init ]; then
        w=$(grep 'warning:' "$E/$n.err" | grep -vc '\[-Wcpp\]')
        grep -q 'E83_PINOUT_CONFIRMADO' "$E/$n.err" || bad "etpu_init.c: o #warning de pinagem provisoria sumiu"
    else
        w=$(grep -c 'warning:' "$E/$n.err")
    fi
    [ "$w" -eq 0 ] || bad "$n.c: $w avisos do compilador: $(grep 'warning:' "$E/$n.err" | grep -v '\[-Wcpp\]' | head -1)"
    objs="$objs $E/$n.o"
done
if "$CC" $ARCH -nostdlib -nostartfiles -static -no-pie -Wl,--build-id=none -Wl,--orphan-handling=error \
        -T mpc5565_e83.ld -Wl,--no-undefined -Wl,-Map,"$OUT/e83_etpu.map" $objs -lgcc -o "$OUT/e83_etpu.elf" 2> "$E/link.err"; then
    u=$("$NM" -u "$OUT/e83_etpu.elf"); [ -z "$u" ] || bad "e83_etpu.elf: indefinidos: $u"
    sym2() { "$NM" "$OUT/e83_etpu.elf" | awk -v s="$1" '$3 == s { print $1 }'; }
    # A imagem eTPU1 da AN4907 tem 9172 B (etpu_report.html da NXP) e cabe nos 12288 B da SCM do MPC5565.
    csz=$("$NM" -S "$OUT/e83_etpu.elf" | awk '$4 == "etpu_code" { print $2 }')
    [ -n "$csz" ] && [ $((16#$csz)) -eq 9172 ] || bad "etpu_code com 0x${csz:-?} bytes, esperado 9172"
    [ -n "$csz" ] && [ $((16#$csz)) -le 12288 ] || bad "etpu_code nao cabe nos 12 KB da SCM"
    # FLASH_BIUCR: a funcao que escreve o registrador esta na SRAM (.ramfunc dentro da .data), a chamada e
    # indireta (bctrl) e o corpo dela nao desvia nem le memoria (so stw no registrador e blr).
    rw=$((16#$(sym2 e83_flash_biucr_write_ram))); rs=$((16#$(sym2 _sramfunc))); re=$((16#$(sym2 _eramfunc)))
    [ "$rw" -ge "$rs" ] && [ "$rw" -lt "$re" ] && [ "$rs" -ge $((16#40000000)) ] || bad "e83_flash_biucr_write_ram fora da .ramfunc na SRAM"
    body=$("$OBJDUMP" -d -M raw --no-show-raw-insn "$OUT/e83_etpu.elf" | awk '/<e83_flash_biucr_write_ram>:/ { p = 1; next } p && /^$/ { exit } p')
    echo "$body" | awk -F'\t' '{ split($2, a, " "); print a[1] }' | grep -qvE '^(sync|isync|stw|bclr)$' \
        && bad "e83_flash_biucr_write_ram tem instrucao alem de sync/isync/stw/blr: $(echo "$body" | tr '\n' ' ')"
    "$OBJDUMP" -d --no-show-raw-insn "$OUT/e83_etpu.elf" | awk '/<e83_flash_biu_init>:/ { p = 1; next } p && /^$/ { exit } p' \
        | grep -q bctrl || bad "e83_flash_biu_init nao chama a funcao da SRAM por bctrl"
    # Tick: o e83_tick_isr forte do timebase.c vence o fraco do crt0 (so blr, 4 B), e o handler do DEC chama ele.
    tsz=$("$NM" -S "$OUT/e83_etpu.elf" | awk '$4 == "e83_tick_isr" { print $3 }')
    [ -n "$tsz" ] && [ "$tsz" = T ] && [ $((16#$("$NM" -S "$OUT/e83_etpu.elf" | awk '$4 == "e83_tick_isr" { print $2 }'))) -gt 4 ] \
        || bad "e83_tick_isr do timebase.c nao entrou no link (ficou o fraco do crt0)"
    [ "$(sym2 e83_isr_table)" = 40000000 ] || bad "e83_etpu.elf: tabela do INTC fora do inicio da SRAM"
    audit "$OUT/e83_etpu.elf" "$OUT/mnem_etpu.txt"
    echo "check: crt0+eTPU: $(wc -l < "$OUT/mnem_etpu.txt") mnemonicos distintos; Flash $(flash_of "$OUT/e83_etpu.elf") B; RAM .data+.bss $(ram_of "$OUT/e83_etpu.elf") B; etpu_code $((16#${csz:-0})) B; $OUT/e83_etpu.elf"
else
    bad "link do crt0 + eTPU: $(grep -m3 -E 'error|undefined' "$E/link.err" | tr '\n' ' ')"
fi

# 9. Imagem de bancada (SRAM). 8 MHz so para compilar.
for p in 0 1; do
    cc -std=c99 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_UART_PADS_VERIFIED=$p -I. bancada.c test_bancada.c \
        -o "$OUT/test_bancada_$p" && "$OUT/test_bancada_$p" || bad "test_bancada com pads=$p"
    B="$OUT/bancada_$p/bancada"
    if ! E83_XTAL_HZ=$XTAL_CHECK UART_PADS=$p BUILD_DIR="$OUT/bancada_$p" ./build_bancada.sh > "$OUT/bancada_$p.log" 2>&1; then
        bad "build_bancada.sh (pads=$p): $(grep -m3 -E 'error|assert' "$OUT/bancada_$p.log" | tr '\n' ' ')"
        continue
    fi
    elf="$B/e83_bancada.elf"
    symb() { "$NM" "$elf" | awk -v s="$1" '$3 == s { print $1 }'; }
    [ "$(symb _start)" = 40000000 ] || bad "bancada: _start = $(symb _start), o BAM salta para 0x40000000"
    out_ram=$("$OBJDUMP" -h "$elf" | awk '$2 ~ /^\./ { n = $2; a = $4; getline; if (/ALLOC/ && a !~ /^400[01]/) print n }')
    [ -z "$out_ram" ] || bad "bancada: secoes fora da SRAM: $out_ram"
    n=$(stat -c %s "$B/e83_bancada.bin")
    [ $((n % 128)) -eq 0 ] && [ "$n" -le 16384 ] || bad "bancada: .bin com $n bytes (multiplo de 128, ate 16384)"
    [ $((16#$(symb __ecc_start))) -eq $((0x40000000 + n)) ] || bad "bancada: __ecc_start nao e o fim do .bin"
    [ $((16#$(symb __ecc_end))) -eq $((0x40000000 + 80 * 1024)) ] || bad "bancada: __ecc_end nao e o fim da SRAM"
    # Os limites que o laco de ECC carrega de fato (primeiros lis/addi de r11 e r12 em _start).
    bounds=$("$OBJDUMP" -d -M raw --no-show-raw-insn "$elf" | awk -F'\t' '
        /<_start>:/ { p = 1; next }
        p && NF >= 2 { split($2, a, " "); split(a[2], o, ",")
            if (a[1] == "addis" && (o[1] == "r11" || o[1] == "r12") && !(o[1] in hi)) hi[o[1]] = o[3]
            if (a[1] == "addi" && o[1] == o[2] && (o[1] in hi) && !(o[1] in v)) v[o[1]] = hi[o[1]] * 65536 + o[3]
            if (a[1] == "stmw") { printf "%.0f %.0f", v["r11"], v["r12"]; exit } }')
    [ "$bounds" = "$((0x40000000 + n)) $((0x40000000 + 80 * 1024))" ] \
        || bad "bancada: laco de ECC com limites '$bounds' (inicio dentro da imagem apagaria o programa)"
    bad_syms=$("$NM" "$elf" | awk '$3 ~ /^(e83_nvm_port|e83_flash|fs_etpu|e83_etpu|e83_rchw)/ { print $3 }')
    [ -z "$bad_syms" ] || bad "bancada: codigo que nao devia estar na imagem: $bad_syms"
    [ -z "$("$NM" -u "$elf")" ] || bad "bancada: simbolos indefinidos"
    audit "$elf" "$OUT/mnem_bancada_$p.txt"
    echo "check: bancada (pads=$p): $n B na SRAM; $B/e83_bancada.bin"
done

# 10. Imagem de gravacao via BAM (bam_flasher.h/.c/_main.c). Teste de host nos tres portoes (0/0 e os dois
#     combinados com 1) e a imagem em si (0/0, para confirmar que cabe e nao mexe em registrador, e 1/1, para
#     confirmar que o caminho que de fato grava/apaga tambem cabe nos 16 KB do BAM).
for combo in "0 0" "1 0" "1 1" "0 1"; do
    set -- $combo; w=$1; e=$2
    cc -std=c99 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_XTAL_HZ=$XTAL_CHECK \
        -DE83_BAM_FLASH_WRITE_VERIFIED=$w -DE83_BAM_FLASH_ERASE_VERIFIED=$e -I. bam_flasher.c test_bam_flasher.c \
        -o "$OUT/test_bam_flasher_${w}_${e}" && "$OUT/test_bam_flasher_${w}_${e}" \
        || bad "test_bam_flasher com write=$w erase=$e"
done
for combo in "0 0" "1 1"; do
    set -- $combo; w=$1; e=$2
    B="$OUT/bam_flasher_${w}_${e}/bam_flasher"
    if ! E83_XTAL_HZ=$XTAL_CHECK UART_PADS=1 WRITE_VERIFIED=$w ERASE_VERIFIED=$e BUILD_DIR="$OUT/bam_flasher_${w}_${e}" \
            ./build_bam_flasher.sh > "$OUT/bam_flasher_${w}_${e}.log" 2>&1; then
        bad "build_bam_flasher.sh (write=$w erase=$e): $(grep -m3 -E 'error|assert' "$OUT/bam_flasher_${w}_${e}.log" | tr '\n' ' ')"
        continue
    fi
    elf="$B/e83_bam_flasher.elf"
    symb() { "$NM" "$elf" | awk -v s="$1" '$3 == s { print $1 }'; }
    [ "$(symb _start)" = 40000000 ] || bad "bam_flasher (write=$w erase=$e): _start = $(symb _start), esperado 0x40000000"
    out_ram=$("$OBJDUMP" -h "$elf" | awk '$2 ~ /^\./ { n = $2; a = $4; getline; if (/ALLOC/ && a !~ /^400[01]/) print n }')
    [ -z "$out_ram" ] || bad "bam_flasher (write=$w erase=$e): secoes fora da SRAM: $out_ram"
    n=$(stat -c %s "$B/e83_bam_flasher.bin")
    [ $((n % 128)) -eq 0 ] && [ "$n" -le 16384 ] || bad "bam_flasher (write=$w erase=$e): .bin com $n bytes (multiplo de 128, ate 16384)"
    bad_syms=$("$NM" "$elf" | awk '$3 ~ /^(fs_etpu|e83_etpu)/ { print $3 }')
    [ -z "$bad_syms" ] || bad "bam_flasher (write=$w erase=$e): codigo que nao devia estar na imagem: $bad_syms"
    [ -z "$("$NM" -u "$elf")" ] || bad "bam_flasher (write=$w erase=$e): simbolos indefinidos"
    # O e83_uart_init tem de tocar o eSCI A (0xFFFB0000); sem isso a imagem nao recebe comando.
    esci=$("$OBJDUMP" -d -M raw --no-show-raw-insn "$elf" | awk '/<e83_uart_init>:/ { p = 1; next } p && /^$/ { exit } p' \
        | grep -cE 'addis +r[0-9]+,0,-5$')
    [ "$esci" -gt 0 ] || bad "bam_flasher (write=$w erase=$e): e83_uart_init nao toca o eSCI A"
    audit "$elf" "$OUT/mnem_bam_flasher_${w}_${e}.txt"
    echo "check: bam_flasher (write=$w erase=$e): $n B na SRAM; $B/e83_bam_flasher.bin"
done

E83_XTAL_HZ=$XTAL_CHECK BUILD_DIR="$OUT/bam_flasher_mudo" ./build_bam_flasher.sh > /dev/null 2>&1 \
    && bad "build_bam_flasher.sh aceitou os dois portoes em 0"
for v in 1 0; do
    hf="-O2 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_XTAL_HZ=${XTAL_CHECK}u -DE83_BAM_FLASH_WRITE_VERIFIED=$v -DE83_BAM_FLASH_ERASE_VERIFIED=$v -I."
    for n in bam_flasher bam_flasher_cmd byte_link; do
        cc -std=c99 $hf -c $n.c -o "$OUT/simf${v}_$n.o" || bad "$n.c (portoes $v) nao compila no PC"
    done
    c++ -std=c++17 $hf sim_bam_flasher.cpp "$OUT"/simf${v}_*.o -o "$OUT/sim_bam_flasher$v" || bad "sim_bam_flasher (portoes $v)"
done
timeout 90 python3 tools/test_bam_flash_sender.py "$OUT/sim_bam_flasher1" "$OUT/sim_bam_flasher0" || bad "test_bam_flash_sender"

# 11. Carregador do BAM no PC (tools/bam_load.py), contra o simulador, com as imagens reais.
python3 tools/test_bam_load.py "$OUT/bancada_1/bancada/e83_bancada.bin" "$OUT/bam_flasher_1_1/bam_flasher/e83_bam_flasher.bin" \
    || bad "test_bam_load"

# 12. Imagem de leitura para backup (leitor.h), pela serial; a do CAN precisa do OpenEMS e fica no link_openems.sh.
hf="-O2 -Wall -Wextra -Werror -DE83_HOST_TEST -DE83_XTAL_HZ=${XTAL_CHECK}u -I."
cc -std=c99 $hf -c leitor.c -o "$OUT/sim_leitor.o" && cc -std=c99 $hf -c byte_link.c -o "$OUT/sim_byte_link.o" \
    && c++ -std=c++17 $hf sim_leitor.cpp "$OUT/sim_leitor.o" "$OUT/sim_byte_link.o" -o "$OUT/sim_leitor" \
    && timeout 120 python3 tools/test_le_flash.py serial "$OUT/sim_leitor" || bad "test_le_flash (serial)"
E83_XTAL_HZ=$XTAL_CHECK BUILD_DIR="$OUT/leitor_mudo" ./build_leitor.sh > /dev/null 2>&1 && bad "build_leitor.sh aceitou os dois portoes em 0"
if E83_XTAL_HZ=$XTAL_CHECK UART_PADS=1 BUILD_DIR="$OUT/leitor_uart" ./build_leitor.sh > "$OUT/leitor.log" 2>&1; then
    elf="$OUT/leitor_uart/leitor/e83_leitor.elf"
    # So leitura: nada dos drivers que gravam ou apagam pode estar no ELF.
    bad_syms=$("$NM" "$elf" | awk '$3 ~ /flasher|nvm_port|flash_biu|flash_blocks|etpu/ { print $3 }')
    [ -z "$bad_syms" ] || bad "leitor: codigo que nao devia estar na imagem: $bad_syms"
    [ -z "$("$NM" -u "$elf")" ] || bad "leitor: simbolos indefinidos"
    audit "$elf" "$OUT/mnem_leitor.txt"
    echo "check: leitor (serial): $(stat -c %s "${elf%.elf}.bin") B na SRAM; ${elf%.elf}.bin"
else
    bad "build_leitor.sh (serial): $(grep -m3 -E 'error|ASSERT' "$OUT/leitor.log" | tr '\n' ' ')"
fi

# 13. Adaptador CAN no CYD: a porta do PC (tools/can_port.py) contra o protocolo do firmware. O firmware em si compila com
#     `pio run` em ../adaptador_can_cyd e nao e exigido aqui.
c++ -std=c++17 -O2 -Wall -Wextra -Werror ../adaptador_can_cyd/sim_cyd.cpp -o "$OUT/sim_cyd" \
    && timeout 60 python3 tools/test_can_port.py "$OUT/sim_cyd" || bad "test_can_port (adaptador CYD)"

# 13a. Camada de diagnostico do PC (ISO-TP, UDS, programacao GMLAN) contra o simulador de ECU. So Python,
#      sem binario e sem hardware; seed/key de teste (nao o da GM, que fica fora do repo).
timeout 60 python3 tools/test_isotp.py || bad "test_isotp"
timeout 60 python3 tools/test_uds.py || bad "test_uds"
timeout 60 python3 tools/test_gm_prog.py || bad "test_gm_prog"
timeout 60 python3 tools/test_obd_backup.py || bad "test_obd_backup"
timeout 60 python3 tools/test_obd_probe.py || bad "test_obd_probe"

# Guarda do endereco de carga do caminho OBD (mpc5565_e83_obd.ld.in): so o preprocessamento, rapido. Um endereco
# valido passa; o padrao da E78 (0x40014000 = fim da SRAM da E83) e um desalinhado param no #error antes do .ld.
ld_ok() { "$CC" -E -P -undef -x c -DE83_LOAD_ADDR="$1" mpc5565_e83_obd.ld.in -o /dev/null 2>/dev/null; }
ld_ok 0x40008000 || bad "obd.ld: endereco de carga valido (0x40008000) foi recusado"
! ld_ok 0x40014000 || bad "obd.ld: 0x40014000 (fim da SRAM da E83) foi aceito como endereco de carga"
! ld_ok 0x40008004 || bad "obd.ld: endereco desalinhado (0x40008004) foi aceito"
! ld_ok 0x3FFFFFF8 || bad "obd.ld: endereco abaixo da SRAM (0x3FFFFFF8) foi aceito"

# Recusas do ../build_e83.sh (imagens de gravar), cada uma pelo motivo certo e antes de compilar. O ultimo campo e o
# trecho esperado da mensagem; os cristais validos param so na falta do OPENEMS_DIR.
recusa() {
    local want=$1 msg; shift
    msg=$(env -u OPENEMS_DIR -u E83_XTAL_HZ -u CAN_PADS -u UART_PADS -u WRITE_VERIFIED -u ERASE_VERIFIED "$@" ../build_e83.sh 2>&1) \
        && bad "build_e83.sh aceitou: $*"
    case "$msg" in *"$want"*) ;; *) bad "build_e83.sh ($*): esperava '$want', veio: $msg" ;; esac
}
P="CAN_PADS=1 WRITE_VERIFIED=1 ERASE_VERIFIED=1"
recusa "defina E83_XTAL_HZ" $P
for x in 8MHz 8.0 0 -8000000 "8000000 "; do recusa "so digitos" $P E83_XTAL_HZ="$x"; done
for x in 7999850 4000000 12000000 40000000; do recusa "recusado pelo clock.h" $P E83_XTAL_HZ=$x; done
recusa "use 0 ou 1" $P E83_XTAL_HZ=16000000 UART_PADS=sim
for g in CAN_PADS WRITE_VERIFIED ERASE_VERIFIED; do recusa "passar =1: $g." $P E83_XTAL_HZ=16000000 $g=0; done
for x in 8000000 10000000 16000000 20000000; do recusa "defina OPENEMS_DIR" $P E83_XTAL_HZ=$x; done

[ "$fail" = 0 ] && echo "check: OK (estatico; nao executado no chip)"
exit $fail
