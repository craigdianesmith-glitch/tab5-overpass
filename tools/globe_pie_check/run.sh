#!/bin/bash
# The globe's assembly (lib/globe/src/globe_kernels_pie.S, _fpu.S and _detail.S) against its C
# twins, bit for bit, on the PC: check.cpp and lib/globe built for the P4 (the ESP toolchain,
# -O2 -fno-math-errno -DGLOBE_PIE as [env:tab5] has them, the P4 v1.x's PIE as the firmware has
# it) and run under qemu-riscv32 with the PIE in it. The shading's floating point needs no
# flag of its own: globe_kernels.cpp sets fp-contract off itself.
#
#   tools/globe_pie_check/run.sh [WORK_DIR]          the checks (a few minutes)
#   COUNT=1 tools/globe_pie_check/run.sh [WORK_DIR]  instruction counts, C and PIE
#   EARTH=OUT/earth.bin tools/globe_pie_check/run.sh  the checks with the real Earth texture too
#                                                     (tools/gen_earth.py's; never committed)
#   EARTH=... CLOUDS=OUT/clouds.bin tools/globe_pie_check/run.sh   and a real cloud map over it
#                                                     (tools/clouds_fetch.py's, 512 a face)
#
# QEMU: a qemu-riscv32 that runs Xesppie - qemu-pie, built by overhead-cpp's
#   tools/pie_qemu/build.sh (branch pie-qemu) into ~/.cache/qemu-pie/bin/qemu-riscv32-pie.
#   Upstream qemu doesn't know PIE: there the assembly dies of SIGILL.
# COUNT=1 needs the same qemu built with --enable-plugins (QEMU_COUNT) and its libinsn.so
#   (INSN_PLUGIN): qemu-pie's build.sh with --disable-plugins turned round, into another
#   directory, then `ninja qemu-riscv32 tests/tcg/plugins/libinsn.so`.
#
# Every check exits non-zero if anything differs; this script stops at the first.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
OUT=${1:-${TMPDIR:-/tmp}/globe_pie_check}
TC=${TC:-$HOME/.platformio/packages/toolchain-riscv32-esp/bin}
QEMU=${QEMU:-$HOME/.cache/qemu-pie/bin/qemu-riscv32-pie}
mkdir -p "$OUT"

ARCH=(-march=rv32imafc_zicsr_zifencei_xesppie -mabi=ilp32f)   # as the Tab5's (esp32p4_es) build
INC=(-I"$REPO/lib/globe/src" -I"$REPO/lib/astro/src" -I"$REPO/lib/sgp4/src")
"$TC/riscv32-esp-elf-gcc" "${ARCH[@]}" -O2 -c "$HERE/linux_shim.c" -o "$OUT/linux_shim.o"
"$TC/riscv32-esp-elf-g++" "${ARCH[@]}" -std=gnu++17 -O2 -fno-math-errno -fno-threadsafe-statics -DGLOBE_PIE \
    "${INC[@]}" "$HERE/check.cpp" "$REPO"/lib/globe/src/*.cpp "$REPO"/lib/globe/src/*.S \
    "$REPO"/lib/astro/src/*.cpp "$REPO"/lib/sgp4/src/*.cpp "$OUT/linux_shim.o" -o "$OUT/check.elf" \
    2> "$OUT/build.log" || { grep -v "not implemented and will always fail\|in function" "$OUT/build.log"; exit 1; }
echo "built $OUT/check.elf"

if [ "${COUNT:-0}" = 1 ]; then
    QC=${QEMU_COUNT:?QEMU_COUNT: qemu-pie built with plugins}
    PL=${INSN_PLUGIN:?INSN_PLUGIN: its tests/tcg/plugins/libinsn.so}
    n() { "$QC" -plugin "$PL" -d plugin "$OUT/check.elf" bench "$@" 2>&1 | awk '/total insns/ {print $3}'; }
    per() {  # instructions per repetition: (2N - N) / N
        local what=$1 reps=$2 pie=$3 a b
        a=$(n "$what" "$reps" "$pie"); b=$(n "$what" $((2 * reps)) "$pie")
        echo $(((b - a) / reps))
    }
    for w in expand4:200 expand2:200 lerp:200 sat:1 chase:1 sat2:1 sat+:1 chase+:1 page-sat:3 page-chase:3; do
        what=${w%:*} reps=${w#*:}
        c=$(per "$what" "$reps" 0); p=$(per "$what" "$reps" 1)
        printf '%-8s C %10d  PIE %10d  instructions per %s\n' "$what" "$c" "$p" \
            "$(case $what in expand*) echo '1280-pixel row';; lerp) echo 'row (3 x 322 columns)';; *+) echo 'whole frame';; page-*) echo 'whole page frame, pages in use';; *) echo "frame's Earth";; esac)"
    done
    exit 0
fi

# The assembly really runs: without PIE in the CPU it must die of an illegal instruction.
if (ulimit -c 0; "$QEMU" -cpu max,xesppie=off "$OUT/check.elf" rows 1 4; exit $?) >/dev/null 2>&1; then
    echo "FAIL: the check ran with PIE switched off - the assembly isn't being reached"; exit 1
fi
echo "with PIE switched off in qemu the check dies, as it should: the assembly is reached"

for readings in "" "sat,add-wrap,usub-wrap,vsrd-logical,st-old"; do
    echo "== qemu-pie, readings of the PIE manual's open questions: ${readings:-the defaults}"
    export QEMU_XESPPIE=$readings
    "$QEMU" "$OUT/check.elf" rows 1 96
    "$QEMU" "$OUT/check.elf" rows 0x9e3779b9 96
    "$QEMU" "$OUT/check.elf" lerp 7
    "$QEMU" "$OUT/check.elf" rows4 1 20000
    "$QEMU" "$OUT/check.elf" rows4 0x51ed27 20000
    "$QEMU" "$OUT/check.elf" fill 3
    "$QEMU" "$OUT/check.elf" line 5 50000
    "$QEMU" "$OUT/check.elf" shade 1 20000
    "$QEMU" "$OUT/check.elf" shade 0x2545f491 20000
    "$QEMU" "$OUT/check.elf" shadetex 1 20000
    "$QEMU" "$OUT/check.elf" shadetex 0x2545f491 20000 ${EARTH:+"$EARTH"} ${CLOUDS:+"$CLOUDS"}
    "$QEMU" "$OUT/check.elf" shadetex 0x6c0d5 20000 ${EARTH:+"$EARTH"} ${CLOUDS:+"$CLOUDS"}
    "$QEMU" "$OUT/check.elf" detail 1 20000
    "$QEMU" "$OUT/check.elf" detail 0x2545f491 20000 ${EARTH:+"$EARTH"}
    "$QEMU" "$OUT/check.elf" kat
    "$QEMU" "$OUT/check.elf" frames ${EARTH:+"$EARTH"} ${CLOUDS:+"$CLOUDS"}
done
echo "PASS"
