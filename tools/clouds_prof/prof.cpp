// tools/clouds_prof's harness: lib/clouds' steps on a real frame, built for the P4 and run under
// qemu-riscv32 with globe_prof's plugin, which counts the instructions of one step (between
// prof_on and prof_off) and runs every access to g_psram (all of the step's buffers: they are
// in PSRAM on the Tab5) through its model of the P4's caches.
//
//   prof.elf STEP FRAME.png SOURCE      STEP decode | land | cloud | cube; SOURCE 1 NOAA, 2 EUMETSAT
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "clouds.h"

extern "C" __attribute__((noinline)) void prof_on() { asm volatile("" ::: "memory"); }
extern "C" __attribute__((noinline)) void prof_off() { asm volatile("" ::: "memory"); }

namespace {
constexpr size_t kPsram = 9u << 20;
alignas(64) uint8_t g_psram[kPsram];
size_t g_used = 0;
void *bump(size_t n) {
    n = (n + 63) & ~(size_t)63;
    if (g_used + n > kPsram) return nullptr;
    void *p = g_psram + g_used;
    g_used += n;
    return p;
}
void none(void *) {}
}  // namespace

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    const char *step = argv[1];
    const uint16_t src = (uint16_t)atoi(argv[3]);
    clouds::mem() = {bump, none};
    const int w = clouds::kSrcW, h = clouds::kSrcH;
    uint8_t *png = (uint8_t *)bump(4u << 20);
    FILE *f = fopen(argv[2], "rb");
    if (!f) return 3;
    size_t n = 0, k;
    while ((k = fread(png + n, 1, (4u << 20) - n, f)) > 0) n += k;
    fclose(f);
    uint8_t *img = (uint8_t *)bump((size_t)w * h);
    uint32_t *land = (uint32_t *)bump((size_t)w * h / 8);
    uint8_t *map = (uint8_t *)bump(clouds::kMapBytes);
    const size_t mark = g_used;
    const bool d = !strcmp(step, "decode"), l = !strcmp(step, "land"), c = !strcmp(step, "cloud"), q = !strcmp(step, "cube");
    if (d) prof_on();
    const char *e = clouds::decodePng(png, n, img, w, h);
    if (d) prof_off();
    g_used = mark;
    if (l) prof_on();
    clouds::makeLand(land, w, h);
    if (l) prof_off();
    g_used = mark;
    if (c) prof_on();
    if (!e) e = clouds::cloudiness(img, w, h, land, src);
    if (c) prof_off();
    g_used = mark;
    if (q) prof_on();
    if (!e) e = clouds::buildCube(img, w, h, map, 0, src);
    if (q) prof_off();
    uint32_t sum = 0;
    for (size_t i = 0; i < clouds::kMapBytes; ++i) sum = sum * 31 + map[i];
    printf("%s: %s, map hash %08x\n", step, e ? e : "ok", (unsigned)sum);
    return e ? 1 : 0;
}
