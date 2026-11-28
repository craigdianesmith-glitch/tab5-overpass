#!/bin/bash
# Where the sky dome's frame time goes on the Tab5, on the PC: prof.cpp (the sky layer of a frame
# drawn whole, in page mode, at 1x or zoomed in and following) and lib/sky built for the P4 as
# [env:tab5] builds it (-DSKY_ASM), run under qemu-riscv32 with the PIE and tools/globe_prof's
# plugin (p4prof.c: every block's instructions, and every access to the pages through a model of
# the P4's caches), reported by tools/globe_prof/report.py (each function's instructions, in-order
# cycles and PSRAM lines; its memory costs are the ones the dome's 11.5 ms full draw measured).
#
#   tools/dome_prof/run.sh WORK_DIR VIEW [N]     VIEW 1x | 2x | 4x; N the frame counted (4)
#
# QEMU_COUNT: qemu-pie configured with --enable-plugins (as tools/globe_prof's); QEMU_SRC its source
# tree (for qemu-plugin.h). glib's headers and pkg-config for the plugin. The M5GFX overlays (track,
# labels, Moon, marker) and the panel are not in it: they are measured on the Tab5 ([dome] log).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
OUT=${1:?WORK_DIR}; shift
TC=${TC:-$HOME/.platformio/packages/toolchain-riscv32-esp/bin}
QC=${QEMU_COUNT:?QEMU_COUNT: qemu-pie built with plugins}
QSRC=${QEMU_SRC:-$HOME/.cache/qemu-pie/qemu-11.1.2-pie}
mkdir -p "$OUT"

gcc -O2 -shared -fPIC $(pkg-config --cflags glib-2.0) -I"$QSRC/include/plugins" "$REPO/tools/globe_prof/p4prof.c" \
    -o "$OUT/p4prof.so" $(pkg-config --libs glib-2.0)
ARCH=(-march=rv32imafc_zicsr_zifencei_xesppie -mabi=ilp32f)
"$TC/riscv32-esp-elf-gcc" "${ARCH[@]}" -O2 -c "$REPO/tools/globe_pie_check/linux_shim.c" -o "$OUT/linux_shim.o"
"$TC/riscv32-esp-elf-g++" "${ARCH[@]}" -std=gnu++17 -O2 -fno-math-errno -fno-threadsafe-statics -DSKY_ASM \
    -I"$REPO/lib/sky/src" -I"$REPO/lib/astro/src" "$HERE/prof.cpp" "$REPO"/lib/sky/src/*.cpp "$REPO/lib/sky/src/sky_kernels_p4.S" \
    "$REPO/lib/astro/src/astro.cpp" "$OUT/linux_shim.o" -o "$OUT/prof.elf" \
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
python3 "$REPO/tools/globe_prof/report.py" "$OUT/prof.elf" "$OUT/prof.out"
