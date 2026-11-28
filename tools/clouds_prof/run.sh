#!/bin/bash
# Live clouds' build on the P4, estimated on the PC (docs/CLOUDS.md 4): each of lib/clouds' steps
# (the PNG's decode, the land bits made once, the cloudiness, the cube) built for the P4 as
# [env:tab5] builds them and run under qemu-riscv32 with tools/globe_prof's plugin and report:
# the instructions, the in-order cycles of its model of the P4 and the PSRAM lines (every buffer
# is in PSRAM on the Tab5). An estimate: the Tab5 measures it ([clouds] lines in the log).
#
#   tools/clouds_prof/run.sh WORK_DIR FRAME.png [SOURCE]      SOURCE 1 NOAA (default), 2 EUMETSAT
#
# QEMU_COUNT: qemu-pie built with plugins (as globe_prof's run.sh); QEMU_SRC its source tree.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
OUT=${1:?WORK_DIR}
FRAME=${2:?FRAME.png}
SRC=${3:-1}
TC=${TC:-$HOME/.platformio/packages/toolchain-riscv32-esp/bin}
QC=${QEMU_COUNT:?QEMU_COUNT: qemu-pie built with plugins}
QSRC=${QEMU_SRC:-$HOME/.cache/qemu-pie/qemu-11.1.2-pie}
mkdir -p "$OUT"

gcc -O2 -shared -fPIC $(pkg-config --cflags glib-2.0) -I"$QSRC/include/plugins" "$REPO/tools/globe_prof/p4prof.c" \
    -o "$OUT/p4prof.so" $(pkg-config --libs glib-2.0)
ARCH=(-march=rv32imafc_zicsr_zifencei_xesppie -mabi=ilp32f)
"$TC/riscv32-esp-elf-gcc" "${ARCH[@]}" -O2 -c "$REPO/tools/globe_pie_check/linux_shim.c" -o "$OUT/linux_shim.o"
"$TC/riscv32-esp-elf-g++" "${ARCH[@]}" -std=gnu++17 -O2 -fno-math-errno -fno-threadsafe-statics \
    -I"$REPO/lib/clouds/src" -I"$REPO/lib/globe/src" "$HERE/prof.cpp" "$REPO"/lib/clouds/src/*.cpp \
    "$OUT/linux_shim.o" -o "$OUT/prof.elf" 2> "$OUT/build.log" \
    || { grep -v "not implemented and will always fail\|in function" "$OUT/build.log"; exit 1; }

NM=$TC/riscv32-esp-elf-nm
on=0x$("$NM" "$OUT/prof.elf" | awk '$3 == "prof_on" {print $1}')
off=0x$("$NM" "$OUT/prof.elf" | awk '$3 == "prof_off" {print $1}')
lo=0x$("$NM" -S "$OUT/prof.elf" | awk '$NF ~ /g_psram/ {print $1}')
size=0x$("$NM" -S "$OUT/prof.elf" | awk '$NF ~ /g_psram/ {print $2}')
hi=$(printf '0x%x' $((lo + size)))
for step in decode land cloud cube; do
    echo "== $step"
    "$QC" -plugin "$OUT/p4prof.so,on=$on,off=$off,lo=$lo,hi=$hi,out=$OUT/$step.out" "$OUT/prof.elf" "$step" "$FRAME" "$SRC"
    python3 "$HERE/../globe_prof/report.py" "$OUT/prof.elf" "$OUT/$step.out" | tail -n 12
done
