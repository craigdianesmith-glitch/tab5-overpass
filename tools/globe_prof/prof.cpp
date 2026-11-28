// tools/globe_prof's harness: frames drawn as GlobeScreen draws them on the Tab5 in page mode, for
// p4prof.so to count. Three 720 x 1280 portrait pages (the screen turned, native byte order) in
// turn, each frame 4 s of simulated time after the last (60x at about 67 ms a frame), the ISS over
// Glasgow; the count is of frame N (4 by default: page 1 drawn into the second time).
//   prof VIEW [N [PIE [FLOW]]]   VIEW sat | chase; PIE 1 | 0; FLOW
//     paged    (default) as GlobeScreen draws now: each page's memory, the overlay's list made
//              once and drawn into each 48-row band right after that band's Earth
//     classic  as it drew before 28 Nov 2026: every band's Earth, then renderOverlay() whole
// The pages, the list and the memories are one object, g_psram, the range the plugin models.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "globe.h"
#include "globe_kernels.h"
#include "globe_scene.h"
#include "satellite.h"

using namespace globe;

extern "C" __attribute__((noinline)) void prof_on() { asm volatile("" ::: "memory"); }
extern "C" __attribute__((noinline)) void prof_off() { asm volatile("" ::: "memory"); }

struct Psram {
    uint16_t page[3][720 * 1280];
    OverlayList list;
    PageMemory mem[3];
};
alignas(64) Psram g_psram;
static EarthScratch g_s0, g_s1;  // internal RAM on the device: not modelled

int main(int argc, char** argv) {
    const bool chase = argc > 1 && !strcmp(argv[1], "chase");
    const int N = argc > 2 ? atoi(argv[2]) : 4;
    kernels::usePie = argc > 3 ? atoi(argv[3]) != 0 : true;
    const bool paged = !(argc > 4 && !strcmp(argv[4], "classic"));
    constexpr int kBand = 48;
    const char* kIss =
        "ISS (ZARYA),1998-067A,2026-11-27T03:17:57.838272,15.49629659,.00073816,51.6313,213.6849,69.8495,290.3287,0,U,"
        "25544,999,59701,.1195567E-3,.6288E-4,0";
    auto sat = astro::Satellite::fromCsv(kIss);
    const double jd0 = astro::jdFromUnix(1795795470.0);
    static Scene sc;
    View v;
    v.mode = chase ? ViewMode::Chase : ViewMode::Satellite;
    Style st;
    uint32_t h = 0;
    for (int fr = 0; fr <= N; ++fr) {
        buildScene(*sat, astro::Observer{55.8642, -4.2518, 40}, jd0 + fr * 4.0 / 86400.0, sc);
        const int p = fr % 3;
        Frame f{g_psram.page[p], 720, 1280, 720, false, 1};
        if (fr == N) prof_on();
        if (paged) {
            PageMemory& m = g_psram.mem[p];
            f.memory = &m;
            prepareMemory(m, f, &st);
            const bool ok = buildOverlay(sc, v, f, g_psram.list, nullptr, &st, kBand);
            for (int y = 0, b = 0; y < f.height; y += kBand, ++b) {
                const int y1 = y + kBand < f.height ? y + kBand : f.height;
                renderEarth(sc, v, f, y, y1, &st, b & 1 ? &g_s1 : &g_s0);
                if (ok) drawOverlay(g_psram.list, f, y, y1);
            }
            if (!ok) renderOverlay(sc, v, f, nullptr, &st);
            // The words and buttons as GlobeScreen marks them (screen boxes, turned), generously:
            // the top left's three lines and the bar along the bottom.
            markDrawn(m, f, 0, 1280 - 700, 100, 700);
            markDrawn(m, f, 640, 0, 80, 1280);
        } else {
            for (int y = 0, b = 0; y < f.height; y += kBand, ++b)
                renderEarth(sc, v, f, y, y + kBand < f.height ? y + kBand : f.height, &st, b & 1 ? &g_s1 : &g_s0);
            renderOverlay(sc, v, f, nullptr, &st);
        }
        if (fr == N) prof_off();
        h = 2166136261u;
        for (uint16_t px : g_psram.page[p]) h = (h ^ px) * 16777619u;
    }
    printf("%s frame %d pie %d %s: hash %08x\n", chase ? "chase" : "sat", N, (int)kernels::usePie,
           paged ? "paged" : "classic", h);
    return 0;
}
