#!/bin/bash
# The sky dome's assembly (lib/sky/src/sky_kernels_p4.S) against its C twins, bit for bit, on the
# PC: check.cpp with lib/sky built for the P4 (the ESP toolchain, -O2 -fno-math-errno -DSKY_ASM as
# [env:tab5] has them, the P4 v1.x's PIE as the firmware has it) and run under qemu-riscv32 with
# the PIE in it.
#
#   tools/sky_pie_check/run.sh [WORK_DIR]          the checks (a few minutes)
#   COUNT=1 tools/sky_pie_check/run.sh [WORK_DIR]  instruction counts, C and assembly
#   tools/sky_pie_check/run.sh WORK_DIR render     the host's PNG, WORK_DIR/dome.png
#
# The frames check draws half of the screen's own domes zoomed in and moved (DomeRenderer::setView,
# the sky dome's pinch and drag): the same kernels, fed coordinates relative to the square's centre.
#
# The C is built twice, with -ffp-contract=off and with GCC's default (fast, as the Tab5's build):
# sky_kernels.cpp sets fp-contract off itself, so both must match the assembly. The host's C (g++,
# no assembly) must give the same digest of whole domes as the P4's built with contraction off
# (the default build's sky.cpp - star colours, the look of faint stars - may round differently,
# which is the C's business, not the assembly's).
#
# QEMU: a qemu-riscv32 that runs Xesppie - qemu-pie, built by overhead-cpp's tools/pie_qemu/build.sh
#   (branch pie-qemu) into ~/.cache/qemu-pie/bin/qemu-riscv32-pie. Upstream qemu doesn't know PIE.
# COUNT=1 needs the same qemu built with --enable-plugins (QEMU_COUNT) and its
#   tests/tcg/plugins/libinsn.so (INSN_PLUGIN).
#
# Every check exits non-zero if anything differs; this script stops at the first.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
OUT=${1:-${TMPDIR:-/tmp}/sky_pie_check}
TC=${TC:-$HOME/.platformio/packages/toolchain-riscv32-esp/bin}
QEMU=${QEMU:-$HOME/.cache/qemu-pie/bin/qemu-riscv32-pie}
mkdir -p "$OUT"

INC=(-I"$REPO/lib/sky/src" -I"$REPO/lib/astro/src")
CSRC=("$HERE/check.cpp" "$REPO/lib/sky/src/sky.cpp" "$REPO/lib/sky/src/sky_kernels.cpp" "$REPO/lib/sky/src/dome_view.cpp"
      "$REPO/lib/astro/src/astro.cpp")

if [ "${2:-}" = render ]; then
    g++ -std=gnu++17 -O2 "${INC[@]}" "${CSRC[@]}" -o "$OUT/check-host"
    "$OUT/check-host" render "$OUT/dome.png" "${@:3}"
    exit 0
fi

ARCH=(-march=rv32imafc_zicsr_zifencei_xesppie -mabi=ilp32f)   # as the Tab5's (esp32p4_es) build
"$TC/riscv32-esp-elf-gcc" "${ARCH[@]}" -O2 -c "$REPO/tools/globe_pie_check/linux_shim.c" -o "$OUT/linux_shim.o"
for fpc in off fast; do
    "$TC/riscv32-esp-elf-g++" "${ARCH[@]}" -std=gnu++17 -O2 -fno-math-errno -fno-threadsafe-statics -DSKY_ASM \
        -ffp-contract=$fpc "${INC[@]}" "${CSRC[@]}" "$REPO/lib/sky/src/sky_kernels_p4.S" "$OUT/linux_shim.o" \
        -o "$OUT/check-$fpc.elf" 2> "$OUT/build-$fpc.log" ||
        { grep -v "not implemented and will always fail\|in function" "$OUT/build-$fpc.log"; exit 1; }
done
echo "built $OUT/check-off.elf, $OUT/check-fast.elf"

if [ "${COUNT:-0}" = 1 ]; then
    QC=${QEMU_COUNT:?QEMU_COUNT: qemu-pie built with plugins}
    PL=${INSN_PLUGIN:?INSN_PLUGIN: its tests/tcg/plugins/libinsn.so}
    # inline=on and a log file: the plugin's total (qemu 11's libinsn prints nothing otherwise).
    n() {
        "$QC" -plugin "$PL,inline=on" -d plugin -D "$OUT/insn.log" "$OUT/check-fast.elf" bench "$@" >/dev/null
        awk '/total insns/ {print $3}' "$OUT/insn.log"
    }
    per() {  # instructions per repetition: (2N - N) / N
        local a b
        a=$(n "$1" "$2" "$3"); b=$(n "$1" $((2 * $2)) "$3")
        echo $(((b - a) / $2))
    }
    "$QEMU" "$OUT/check-fast.elf" bench frame 1 1
    "$QEMU" "$OUT/check-fast.elf" bench frame3k 1 1
    for w in project:4 project3k:4 prepare:4 fill:4 draw:4 frame:4 frame3k:4 prepareZ4:4 drawZ4:4 frameZ2:4 frameZ4:4; do
        what=${w%:*} reps=${w#*:}
        printf '%-10s C %9d  asm %9d  instructions\n' "$what" "$(per "$what" "$reps" 0)" "$(per "$what" "$reps" 1)"
    done
    printf '%-10s C %9d  (SkyDomeScreen before the kernels: its sums and plain pixel writes, no M5GFX)\n' old "$(per old 2 0)"
    exit 0
fi

# The assembly really runs: without PIE in the CPU the fill must die of an illegal instruction.
if (ulimit -c 0; "$QEMU" -cpu max,xesppie=off "$OUT/check-fast.elf" fill 1 10; exit $?) >/dev/null 2>&1; then
    echo "FAIL: the check ran with PIE switched off - the assembly isn't being reached"; exit 1
fi
echo "with PIE switched off in qemu the check dies, as it should: the assembly is reached"

g++ -std=gnu++17 -O2 "${INC[@]}" "${CSRC[@]}" -o "$OUT/check-host"
host=$("$OUT/check-host" digest 11 40)
p4=$("$QEMU" "$OUT/check-off.elf" digest 11 40)
[ "$p4" = "$host" ] || { echo "FAIL: the host's C and the P4's differ: $host / $p4"; exit 1; }
echo "digest of 40 domes, C: host $host, P4 the same"

for fpc in off fast; do
    E="$OUT/check-$fpc.elf"
    for readings in "" "sat,add-wrap,usub-wrap,vsrd-logical,st-old"; do
        echo "== RV32 C with -ffp-contract=$fpc against the assembly; PIE readings: ${readings:-the defaults}"
        export QEMU_XESPPIE=$readings
        "$QEMU" "$E" project 1 90
        "$QEMU" "$E" project 0x9e3779b9 90
        "$QEMU" "$E" fill 1 4000
        "$QEMU" "$E" lines 1 3000
        "$QEMU" "$E" lines 0x2545f491 3000
        "$QEMU" "$E" stars 1 3000
        "$QEMU" "$E" frames 1 24
        "$QEMU" "$E" frames 0x51ed270b 24
        "$QEMU" "$E" frames 0x7a3f5c11 32
        "$QEMU" "$E" over 1 12
        "$QEMU" "$E" over 0x33d1c0de 12
    done
done
echo "PASS"
