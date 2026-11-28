// tools/dome_prof's harness: the sky layer of the dome's frames as SkyDomeScreen draws them on the
// Tab5 in page mode, for tools/globe_prof's plugin (p4prof.so: the P4's caches, the pages in PSRAM)
// to count. Three 720 x 1280 portrait pages (the Tab5 the usual way up) in turn; each frame the
// view's model made again - setView, prepare - and the 600 x 600 square drawn whole, as every frame
// is while a zoomed view moves (following as the pass plays, a pinch, a drag), and as a 1x frame
// is when the sky has turned a third of a pixel. Glasgow, 28 Nov 2026 18:00 UTC, Bortle 5 (5.6).
//   prof VIEW [N [HOW [STEP]]]   VIEW 1x | 2x | 4x (zoomed: following a satellite 60 degrees up in
//                   the SSE that moves STEP px a frame, 0.5 by default: live; 14 is 60x at 30 fps);
//                   N the frame counted (4: page 1 drawn into the second time); HOW whole (each frame
//                   fills the square, as before 28 Nov 2026) or over (DomeRenderer::drawOver over the
//                   page's last frame, with repairs where the screen's overlays were: a track of 40
//                   boxes across the square, 14 labels, the marker and the zoom's label)
// The renderer's own buffers are in internal RAM on the Tab5 (not modelled); the pages are g_psram.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "astro.h"
#include "dome_view.h"
#include "sky.h"
#include "sky_kernels.h"

using namespace sky;

extern "C" __attribute__((noinline)) void prof_on() { asm volatile("" ::: "memory"); }
extern "C" __attribute__((noinline)) void prof_off() { asm volatile("" ::: "memory"); }

struct Psram {
    uint16_t page[3][720 * 1280];
};
alignas(64) Psram g_psram;
alignas(64) uint8_t g_tex[64];  // the plugin's second range: nothing here

int main(int argc, char** argv) {
    const char* view = argc > 1 ? argv[1] : "1x";
    const int N = argc > 2 ? atoi(argv[2]) : 4;
    const float zoom = (float)atof(view);
    const bool over = argc > 3 && !strcmp(argv[3], "over");
    const float step = argc > 4 ? (float)atof(argv[4]) : 0.5f;
    static DomeRenderer::PageMemory mem[3];
    std::vector<DomeRenderer::Rect> boxes;
    for (int k = 0; k < 40; ++k) boxes.push_back({92 + 14 * k, 120 + 13 * k, 92 + 14 * k + 22, 120 + 13 * k + 22});
    for (int k = 0; k < 14; ++k) boxes.push_back({100 + (k * 151) % 480, 110 + (k * 97) % 540, 100 + (k * 151) % 480 + 84, 110 + (k * 97) % 540 + 16});
    boxes.push_back({366, 378, 394 + 130, 406});
    boxes.push_back({88, 100, 88 + 250, 128});
    const Dome kDome{380.0f, 392.0f, 296.0f, true};
    const astro::Observer glasgow{55.8642, -4.2518, 40};
    const Mat3f m = j2000ToHorizon(2461373.25, glasgow);
    DomeColours col;
    col.outside = 0x18e3, col.sky = 0x0843, col.border = 0x4208, col.rings = 0x2965, col.lines = 0x2a4e, col.fineRings = 0x18e4;
    static DomeRenderer r(kDome, 80, 92, 600, 600);
    DomeView v;
    v.zoom = zoom > 1 ? zoom : 1;
    float su, sv;
    dirToUnit(kDome, fromAltAz(60.0f, 160.0f), su, sv);
    uint32_t h = 0;
    for (int fr = 0; fr <= N; ++fr) {
        const int p = fr % 3;
        kernels::Target t;
        t.base = g_psram.page[p] + 1279 * 720, t.xStride = -720, t.yStride = 1;
        t.x0 = 80, t.y0 = 92, t.x1 = 680, t.y1 = 692;
        if (fr == N) prof_on();
        if (v.zoom > 1) {
            su += step / (kDome.radius * v.zoom);  // the satellite on
            followStep(v, kDome, su, sv, 0.033f);
        }
        const Dome vd = viewDome(kDome, v);
        r.setView(vd, v.zoom > 1);
        r.prepare(m, 5.6f + zoomStarBoost(v.zoom), col, false, zoomStarLook(v.zoom));
        if (over) r.drawOver(t, mem[p], boxes.data(), (int)boxes.size());
        else r.draw(t);
        if (fr == N) prof_off();
        h = 2166136261u;
        for (uint16_t px : g_psram.page[p]) h = (h ^ px) * 16777619u;
    }
    printf("%s %s frame %d: %d stars up, %d line pieces, the renderer %u bytes; hash %08x\n", view, over ? "over" : "whole", N, r.starsShown(),
           r.segmentsShown(), (unsigned)r.bytes(), h);
    return 0;
}
