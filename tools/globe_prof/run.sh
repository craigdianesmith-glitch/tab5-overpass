#!/bin/bash
# Where a globe frame's time goes, on the PC: prof.cpp (GlobeScreen's page-mode frames) and
# lib/globe built for the P4 as [env:tab5] builds them, run under qemu-riscv32 with the PIE and a
# plugin (p4prof.c, built here) that counts every block's instructions and runs each access to
# what lives in PSRAM on the Tab5 - the pages, the overlay's list, the page memories - through a
# model of the P4's caches; report.py turns that into each function's or step's instructions,
# in-order cycles and PSRAM lines.
#
#   tools/globe_prof/run.sh WORK_DIR VIEW [N [PIE [FLOW [ZOOM [EARTH_BIN [SWITCHES [MINUTES [CLOUDS_BIN [BAR]]]]]]]]]
#   STEPS=1 tools/globe_prof/run.sh ...           by step instead of by function
#   GLOBE_SRC=DIR tools/globe_prof/run.sh ...     another lib/globe/src (with this one's API)
#
# VIEW sat | chase, N the frame counted (4: page 1's second use), PIE 1 | 0, FLOW paged (as
# GlobeScreen draws now) | classic (the flow before 28 Nov 2026 - no page memory, the overlay
# after all the bands - with today's kernels), ZOOM the view's (1), EARTH_BIN the Earth texture
# (- none), SWITCHES its relief, lights and glint (rlg: all; x: no per-pixel detail; s: the clouds'
# shadows), MINUTES the frame's time past 16:04:30 UTC (80: the Gulf of Mexico at noon), CLOUDS_BIN a
# cloud map over the texture (- none: its lines are counted with the texture's), BAR (paged) GlobeScreen's
# Back and bottom bar painted into the page: cover (as GlobeScreen draws them now, the page's covers) or
# repaint (as until 28 Nov 2026: their boxes marked and painted whole every frame). The texture's lines are counted
# apart and costed both ways (report.py): a copy in the PSRAM, and read in place from the mapped
# flash (FLASHX times a PSRAM line, 2.8 by default: unmeasured).
#
# QEMU_COUNT: qemu-pie (overhead-cpp's tools/pie_qemu/build.sh, branch pie-qemu) configured with
# --enable-plugins, as tools/globe_pie_check/run.sh's COUNT=1 takes it; QEMU_SRC its source tree
# (for qemu-plugin.h). glib's headers and pkg-config for the plugin.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
OUT=${1:?WORK_DIR}; shift
SRC=${GLOBE_SRC:-$REPO/lib/globe/src}
TC=${TC:-$HOME/.platformio/packages/toolchain-riscv32-esp/bin}
QC=${QEMU_COUNT:?QEMU_COUNT: qemu-pie built with plugins}
QSRC=${QEMU_SRC:-$HOME/.cache/qemu-pie/qemu-11.1.2-pie}
mkdir -p "$OUT"

gcc -O2 -shared -fPIC $(pkg-config --cflags glib-2.0) -I"$QSRC/include/plugins" "$HERE/p4prof.c" -o "$OUT/p4prof.so" \
    $(pkg-config --libs glib-2.0)
ARCH=(-march=rv32imafc_zicsr_zifencei_xesppie -mabi=ilp32f)
"$TC/riscv32-esp-elf-gcc" "${ARCH[@]}" -O2 -c "$REPO/tools/globe_pie_check/linux_shim.c" -o "$OUT/linux_shim.o"
"$TC/riscv32-esp-elf-g++" "${ARCH[@]}" -std=gnu++17 -O2 -fno-math-errno -fno-threadsafe-statics -DGLOBE_PIE \
    -I"$SRC" -I"$REPO/lib/astro/src" -I"$REPO/lib/sgp4/src" "$HERE/prof.cpp" "$SRC"/*.cpp "$SRC"/*.S \
    "$REPO"/lib/astro/src/*.cpp "$REPO"/lib/sgp4/src/*.cpp "$OUT/linux_shim.o" -o "$OUT/prof.elf" \
    2> "$OUT/build.log" || { grep -v "not implemented and will always fail\|in function" "$OUT/build.log"; exit 1; }

NM=$TC/riscv32-esp-elf-nm
sym() { "$NM" -S "$OUT/prof.elf" | awk -v n="$1" -v f="$2" '$NF == n {print $f}'; }
on=0x$("$NM" "$OUT/prof.elf" | awk '$3 == "prof_on" {print $1}')
off=0x$("$NM" "$OUT/prof.elf" | awk '$3 == "prof_off" {print $1}')
lo=0x$(sym g_psram 1)
size=0x$(sym g_psram 2)
hi=$(printf '0x%x' $((lo + size)))
tlo=0x$(sym g_tex 1)
thi=$(printf '0x%x' $((tlo + 0x$(sym g_tex 2))))
"$QC" -plugin "$OUT/p4prof.so,on=$on,off=$off,lo=$lo,hi=$hi,tlo=$tlo,thi=$thi,out=$OUT/prof.out" "$OUT/prof.elf" "$@"
python3 "$HERE/report.py" "$OUT/prof.elf" "$OUT/prof.out"
