#!/bin/bash
# The pass search's assembly (lib/astro/src/fast_orbit_p4.S: the float SGP4 step, the
# elevation, the visibility sample, the path's interpolation) against its C twins, bit for bit,
# on the PC: check.cpp and lib/astro built for the P4 (the ESP toolchain, -DASTRO_ASM, the
# Tab5's -march) and run under qemu-riscv32.
#
#   tools/astro_asm_check/run.sh [WORK_DIR] [OMM.csv]   the checks (a few minutes)
#   COUNT=1 tools/astro_asm_check/run.sh [WORK_DIR] [OMM.csv]
#                                                       instruction counts, C and assembly
#                                                       (with OMM.csv, the device's whole prediction too)
#
# The C is built twice, with -ffp-contract=off and with GCC's default (fast, as the Tab5's
# build): fast_orbit.cpp is written so that contraction can't change it, and both must match
# the assembly. The host's C (g++, no assembly) must give the P4's C's results bit for bit,
# given the same constants (which come from double SGP4 through each side's libm).
# OMM.csv, if given (CelesTrak's CSV, e.g. the visual group; not committed), is checked too,
# beside the invented elements.
#
# QEMU: any qemu-riscv32 runs it (the assembly is plain RV32IMAFC, no PIE); by default
#   ~/.cache/qemu-pie/bin/qemu-riscv32-pie (see tools/globe_pie_check/run.sh), else QEMU=...
# COUNT=1 needs a qemu-riscv32 built with --enable-plugins (QEMU_COUNT) and its
#   tests/tcg/plugins/libinsn.so (INSN_PLUGIN).
#
# Every check exits non-zero if anything differs; this script stops at the first.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
OUT=${1:-${TMPDIR:-/tmp}/astro_asm_check}
OMM=${2:-}
TC=${TC:-$HOME/.platformio/packages/toolchain-riscv32-esp/bin}
QEMU=${QEMU:-$HOME/.cache/qemu-pie/bin/qemu-riscv32-pie}
mkdir -p "$OUT"

ARCH=(-march=rv32imafc_zicsr_zifencei_xesppie -mabi=ilp32f)   # as the Tab5's (esp32p4) build
INC=(-I"$REPO/lib/astro/src" -I"$REPO/lib/sgp4/src")
SRC=("$HERE/check.cpp" "$REPO"/lib/astro/src/*.cpp "$REPO/lib/astro/src/fast_orbit_p4.S" "$REPO"/lib/sgp4/src/*.cpp)
"$TC/riscv32-esp-elf-gcc" "${ARCH[@]}" -O2 -c "$REPO/tools/globe_pie_check/linux_shim.c" -o "$OUT/linux_shim.o"
for fpc in off fast; do
    "$TC/riscv32-esp-elf-g++" "${ARCH[@]}" -std=gnu++17 -O2 -fno-math-errno -fno-threadsafe-statics -DASTRO_ASM \
        -ffp-contract=$fpc "${INC[@]}" "${SRC[@]}" "$OUT/linux_shim.o" -o "$OUT/check-$fpc.elf" \
        2> "$OUT/build-$fpc.log" || { grep -v "not implemented and will always fail\|in function" "$OUT/build-$fpc.log"; exit 1; }
done
echo "built $OUT/check-off.elf, $OUT/check-fast.elf"

if [ "${COUNT:-0}" = 1 ]; then
    QC=${QEMU_COUNT:?QEMU_COUNT: qemu-riscv32 built with plugins}
    PL=${INSN_PLUGIN:?INSN_PLUGIN: its tests/tcg/plugins/libinsn.so}
    n() { "$QC" -plugin "$PL" -d plugin "$OUT/check-fast.elf" bench "$@" 2>&1 | awk '/total insns/ {print $3}'; }
    for asm in 0 1; do
        a=$(n pos 2000 $asm); b=$(n pos 4000 $asm); pos=$(((b - a) / 2000))
        a=$(n el 2000 $asm); b=$(n el 4000 $asm); el=$(((b - a) / 2000))
        a=$(n search 0 $asm); b=$(n search 1 $asm); search=$((b - a))
        printf '%-4s positionFrom %5d  elevation %4d  instructions per call; 48 h of findPasses (ISS-like) %9d\n' \
            "$([ $asm = 1 ] && echo asm || echo C)" "$pos" "$el" "$search"
        if [ -n "$OMM" ]; then
            # Predictor.cpp's run for every satellite in the file, less reading it (the device
            # times that apart).
            a=$(n parse 0 $asm < "$OMM"); b=$(n predict 0 $asm < "$OMM")
            printf '     the whole prediction (48 h, brightness, naked eye, 50 tracks) %d instructions\n' $((b - a))
        fi
    done
    exit 0
fi

g++ -std=gnu++17 -O2 "${INC[@]}" "$HERE/check.cpp" "$REPO"/lib/astro/src/*.cpp "$REPO"/lib/sgp4/src/*.cpp -o "$OUT/check-host"
# The assembly really runs: the dispatch reaches every function.
"$QEMU" -d in_asm -D "$OUT/reached.log" "$OUT/check-fast.elf" bench search 1 1
for f in astro_propagate_f astro_elevation_f astro_seen_f astro_path_f; do
    grep -q "^IN: $f" "$OUT/reached.log" || { echo "FAIL: $f isn't reached"; exit 1; }
done
echo "the dispatch reaches astro_propagate_f, astro_elevation_f, astro_seen_f and astro_path_f"
for fpc in off fast; do
    E="$OUT/check-$fpc.elf"
    echo "== RV32 C with -ffp-contract=$fpc against the assembly"
    # The host's C against the P4's, from the same constants (the P4's: made in double
    # through two libms, they'd differ in a last bit now and then).
    "$QEMU" "$E" digest 7 1000 > "$OUT/digest-p4.txt"
    "$OUT/check-host" redigest < "$OUT/digest-p4.txt" > "$OUT/redigest-host.txt"
    awk '{print $NF}' "$OUT/digest-p4.txt" | cmp -s - "$OUT/redigest-host.txt" ||
        { echo "FAIL: the host's C and the P4's differ"; exit 1; }
    echo "the host's C against the P4's: $(wc -l < "$OUT/redigest-host.txt") satellites' positions and elevations, the same bits"
    "$QEMU" "$E" orbits 1 2000 3 200
    "$QEMU" "$E" orbits 0x9e3779b9 2000 3 200
    "$QEMU" "$E" paths 1 3000
    "$QEMU" "$E" passes 5 150
    if [ -n "$OMM" ]; then
        "$QEMU" "$E" csv 20 500 < "$OMM"
        "$QEMU" "$E" passescsv 3 < "$OMM"
    fi
done
echo "PASS"
