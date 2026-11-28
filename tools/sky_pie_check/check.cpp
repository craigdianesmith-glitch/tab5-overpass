// The sky dome's assembly (lib/sky/src/sky_kernels_p4.S) against its C twins, bit for bit, under
// qemu with the P4's PIE (see run.sh). Built for RV32 with -DSKY_ASM, the assembly is called
// directly (sky_*_p4) beside the C (the *C functions), and whole domes through DomeRenderer with
// sky::useAsm on and off. Built for the host (no assembly), only digest and render.
//
//   check project [seed [frames]]  the stars and the lines' points of random frames (times,
//                         places, domes), and random int16 vectors with their edge cases:
//                         every projected coordinate and count compared
//   check fill [seed [cases]]      fillColumns in pages of every shape, both ways up, any
//                         alignment, spans from empty to past the clip, guards compared
//   check lines [seed [cases]]     drawSegments: segments of every length and slope, partly or
//                         wholly outside clips, in both page layouts and a row-major canvas
//   check stars [seed [cases]]     plotStars: every stamp at and over the clip's edges, both byte
//                         orders, random looks and colours
//   check frames [seed [count]]    whole domes into the panel's page (both ways up): assembly
//                         against C, and drawn whole against drawn in odd slices; half of the
//                         screen's own domes zoomed in (1-4x) and moved anywhere the dome lets
//                         them (DomeRenderer::setView, with the fine rings), their projection's
//                         coordinates far past the int16s' reach
//   check over [seed [count]]      DomeRenderer::drawOver: sequences of frames (views creeping,
//                         jumping, zooming, back to 1x; junk over each page passed back as its
//                         repairs), assembly against C and both against the frame drawn whole
//   check digest [seed [count]]    a hash of whole C domes: the host's must equal the P4's
//   check bench WHAT REPS ASM      for instruction counts (run.sh COUNT=1): WHAT is project
//                         (1,800 stars), project3k, prepare, draw, fill, frame (prepare + draw),
//                         frame3k, old (SkyDomeScreen's own C sums and plain pixel writes); and
//                         zoomed, following the ISS's 28 Nov pass at its highest: frameZ2 and
//                         frameZ4 (setView + prepare + draw, the 1x limit 5.6 deepened as the
//                         screen does), prepareZ4, drawZ4
//   check render OUT.png [unix [lat lon [limit]]]  (host) the dome square as before (left:
//                         SkyDomeScreen's C drawing, M5GFX's shapes imitated) and with the
//                         kernels (right), through the panel's page, as a PNG
//
// Exits 0 only if nothing differs.
#include <algorithm>
#include <cmath>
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
using namespace sky::kernels;

#if defined(__riscv) && defined(SKY_ASM)
#define HAVE_ASM 1
extern "C" {
int sky_project_stars_p4(const ProjParams* p, const StarRecord* s, int n, StarHit* out);
void sky_project_points_p4(const ProjParams* p, const StarRecord* v, int n, uint32_t* xy);
void sky_fill_columns_p4(const Target* t, const Span* spans, uint32_t outside, uint32_t inside);
void sky_draw_segments_p4(const Target* t, const Segment* s, int n, uint32_t colour);
void sky_plot_stars_p4(const Target* t, const StarHit* s, int n, const StarPaint* p);
}
#else
#define HAVE_ASM 0
#endif

namespace {

uint32_t g_seed = 1;
uint32_t rnd() {  // xorshift32
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}
int range(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }  // [lo, hi]
float frand() { return (rnd() >> 8) * (1.0f / 16777216.0f); }                      // [0, 1)

// The Tab5's screen and the dome on it (SkyDomeScreen).
constexpr int kW = 1280, kH = 720;
const Dome kDome{380.0f, 392.0f, 296.0f, true};
constexpr int SQ_X = 80, SQ_Y = 92, SQ_W = 600, SQ_H = 600;

uint16_t rgb(int r, int g, int b) { return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)); }

// --- The panel's portrait page: 720 pixels a row, 1280 rows, with guards ---------------------------
struct Page {
    static constexpr int kGuard = 256;
    std::vector<uint16_t> mem;
    uint16_t* page;
    Page() : mem(720 * 1280 + 2 * kGuard), page(mem.data() + kGuard) {}
    void fill(uint32_t seed) {
        uint32_t s = seed | 1;
        for (auto& v : mem) {
            s ^= s << 13, s ^= s >> 17, s ^= s << 5;
            v = (uint16_t)s;
        }
    }
    // rot 3: the Tab5 the usual way up (PPA angle 90); rot 1: turned end for end.
    Target target(int rot, int x0 = 0, int y0 = 0, int x1 = kW, int y1 = kH) {
        Target t;
        if (rot == 3) t.base = page + 1279 * 720, t.xStride = -720, t.yStride = 1;
        else t.base = page + 719, t.xStride = 720, t.yStride = -1;
        t.x0 = x0, t.y0 = y0, t.x1 = x1, t.y1 = y1;
        return t;
    }
    uint16_t at(int rot, int x, int y) const {
        return rot == 3 ? page[(1279 - x) * 720 + y] : page[x * 720 + (719 - y)];
    }
};

long g_bad = 0;
long differ(const uint16_t* a, const uint16_t* b, size_t n, const char* what) {
    long d = 0;
    for (size_t i = 0; i < n; ++i)
        if (a[i] != b[i]) {
            if (d == 0) printf("  %s: first difference at %zu: C %04x asm %04x\n", what, i, a[i], b[i]);
            ++d;
        }
    return d;
}

// A random moment 1950-2050, anywhere, and a dome: the screen's own, or one anywhere on it.
struct Scene {
    Mat3f m;
    Dome d;
    int sx, sy, sw, sh;   // its square
    float limit;
    DomeColours col;
    bool swap;
    bool zoomed = false;  // drawn with view (setView) in place of d
    Dome view;
    bool fine = false;
    StarLook look;
};
// A rotation from a random quaternion in plain float sums (fp-contract off: the same bits on the
// host and the P4, with no library sine in it), for the digest.
#pragma GCC push_options
#pragma GCC optimize("fp-contract=off")
Mat3f randomRotation() {
    float q[4], n = 0;
    for (float& v : q) v = frand() * 2 - 1, n += v * v;
    n = 1.0f / std::sqrt(n);
    const float w = q[0] * n, x = q[1] * n, y = q[2] * n, z = q[3] * n;
    Mat3f m;
    m.m[0] = 1 - 2 * (y * y + z * z), m.m[1] = 2 * (x * y - w * z), m.m[2] = 2 * (x * z + w * y);
    m.m[3] = 2 * (x * y + w * z), m.m[4] = 1 - 2 * (x * x + z * z), m.m[5] = 2 * (y * z - w * x);
    m.m[6] = 2 * (x * z - w * y), m.m[7] = 2 * (y * z + w * x), m.m[8] = 1 - 2 * (x * x + y * y);
    return m;
}
#pragma GCC pop_options

Scene randomScene(bool screensOwn, bool portable = false) {
    Scene s;
    const double jd = 2433282.5 + rnd() % 36525 + frand();
    const astro::Observer o{-90.0 + 180.0 * frand(), -180.0 + 360.0 * frand(), 0};
    s.m = portable ? randomRotation() : j2000ToHorizon(jd, o);
    if (screensOwn) {
        s.d = kDome;
        s.sx = SQ_X, s.sy = SQ_Y, s.sw = SQ_W, s.sh = SQ_H;
    } else {
        const float r = 20.0f + frand() * 330.0f;
        s.d = {r + 2 + frand() * (kW - 2 * r - 4), r + 2 + frand() * (kH - 2 * r - 4), r, (rnd() & 1) != 0};
        s.sx = std::max(0, (int)(s.d.cx - r) - range(0, 20));
        s.sy = std::max(0, (int)(s.d.cy - r) - range(0, 20));
        s.sw = std::min(kW, (int)(s.d.cx + r) + range(0, 20)) - s.sx;
        s.sh = std::min(kH, (int)(s.d.cy + r) + range(0, 20)) - s.sy;
    }
    s.limit = -1.0f + frand() * 8.0f;
    s.col = {(uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd()};
    s.swap = (rnd() & 7) == 0;
    s.view = s.d;
    if (screensOwn && (rnd() & 1)) {
        // Zoomed in, and moved anywhere the dome lets it go (often to the very edge).
        DomeView v;
        v.zoom = 1.0f + 3.0f * frand();
        const float a = frand() * 6.2831853f, r = (rnd() & 3) ? frand() : 1.0f;
        v.cu = std::cos(a) * r * maxPan(v.zoom), v.cv = std::sin(a) * r * maxPan(v.zoom);
        clampView(v);
        s.zoomed = true;
        s.view = viewDome(s.d, v);
        s.fine = (rnd() & 3) != 0;
        s.limit += zoomStarBoost(v.zoom);
        s.look = zoomStarLook(v.zoom);
    }
    return s;
}

#if HAVE_ASM
// --- project ---------------------------------------------------------------------------------------
int checkProject(int frames) {
    std::vector<StarRecord> v(8192);
    std::vector<StarHit> hc(8193), ha(8193);
    std::vector<uint32_t> xc(8193), xa(8193);
    long points = 0, kept = 0;
    for (int f = 0; f < frames; ++f) {
        const Scene s = randomScene((f & 3) == 0 || (f & 7) == 5);
        Dome pd = s.view;
        if (s.zoomed) pd.cx -= s.sx + s.sw / 2 - 1024, pd.cy -= s.sy + s.sh / 2 - 1024;  // as setView's
        if (f % 7 == 6) {
            // Further still: a dome up to 6x the screen's, its zenith anywhere 3,000 px about.
            pd.radius = 20.0f + frand() * 1800.0f;
            pd.cx = (frand() - 0.5f) * 6000.0f, pd.cy = (frand() - 0.5f) * 6000.0f;
        }
        const ProjParams p = projParams(s.m, pd);
        int n;
        const StarRecord* in;
        if (f % 3 != 2) {
            // The catalogue (all of it, or a prefix of any length: the odd tails) or the line points.
            n = (f & 1) ? starCount() : range(0, starCount());
            in = starTable();
        } else {
            // Random int16 vectors: unit ones, and edge cases (on the horizon exactly, zeros, extremes).
            n = range(0, 8192);
            for (int i = 0; i < n; ++i) {
                StarRecord& r = v[i];
                const int kind = range(0, 9);
                if (kind < 6) {
                    const float z = frand() * 2 - 1, a = frand() * 6.2831853f, h = std::sqrt(1 - z * z);
                    r.x = (int16_t)std::lround(h * std::cos(a) * 32767), r.y = (int16_t)std::lround(h * std::sin(a) * 32767);
                    r.z = (int16_t)std::lround(z * 32767);
                } else if (kind < 8) {
                    static const int16_t e[] = {0, 1, -1, 2, -2, 32767, -32767, -32768, 16384, -16384, 23170, -23170};
                    r.x = e[rnd() % 12], r.y = e[rnd() % 12], r.z = e[rnd() % 12];
                } else {
                    r.x = (int16_t)rnd(), r.y = (int16_t)rnd(), r.z = (int16_t)rnd();
                }
                r.mag20 = (int8_t)rnd(), r.bv50 = (int8_t)rnd();
            }
            in = v.data();
        }
        for (auto& h : ha) h = {0x5a5a, 0x5a5a, 0x5a, 0x5a, 0};
        const int kc = projectStarsC(p, in, n, hc.data());
        const int ka = sky_project_stars_p4(&p, in, n, ha.data());
        if (kc != ka) {
            printf("project: frame %d: C keeps %d stars of %d, asm %d\n", f, kc, n, ka);
            return 1;
        }
        for (int i = 0; i < kc; ++i)
            if (hc[i].x16 != ha[i].x16 || hc[i].y16 != ha[i].y16 || hc[i].mag20 != ha[i].mag20 || hc[i].bv50 != ha[i].bv50) {
                printf("project: frame %d star %d: C (%d, %d, %d, %d) asm (%d, %d, %d, %d)\n", f, i, hc[i].x16, hc[i].y16,
                       hc[i].mag20, hc[i].bv50, ha[i].x16, ha[i].y16, ha[i].mag20, ha[i].bv50);
                return 1;
            }
        projectPointsC(p, in, n, xc.data());
        for (auto& x : xa) x = 0x5a5a5a5a;
        sky_project_points_p4(&p, in, n, xa.data());
        for (int i = 0; i < n; ++i)
            if (xc[i] != xa[i]) {
                printf("project: frame %d point %d: C %08x asm %08x\n", f, i, xc[i], xa[i]);
                return 1;
            }
        if (xa[n] != 0x5a5a5a5a) {
            printf("project: frame %d: the points ran past n\n", f);
            return 1;
        }
        points += n;
        kept += kc;
    }
    printf("project: %d frames, %ld points and stars (%ld above the horizon): every coordinate the same\n", frames,
           points, kept);
    return 0;
}

// --- fill ------------------------------------------------------------------------------------------
int checkFill(int cases) {
    // A small page of P pixels a row and Q rows, both ways up, anywhere in a guarded buffer.
    std::vector<uint16_t> bc(64 * 1024), ba(64 * 1024);
    std::vector<Span> spans(400);
    long pixels = 0;
    for (int k = 0; k < cases; ++k) {
        const int P = range(1, 160), Q = range(1, 300);
        const int off = 64 + range(0, 15);
        for (size_t i = 0; i < bc.size(); ++i) bc[i] = ba[i] = (uint16_t)rnd();
        uint16_t* pc = bc.data() + off;
        uint16_t* pa = ba.data() + off;
        const bool up = rnd() & 1;  // rot 3 like: x along -rows, y along the row
        Target tc, ta;
        if (up) tc.base = pc + (Q - 1) * P, tc.xStride = -P, tc.yStride = 1;
        else tc.base = pc + (P - 1), tc.xStride = P, tc.yStride = -1;
        // The clip inside the page (x < Q columns of the screen, y < P), sometimes empty.
        tc.x0 = range(0, Q), tc.x1 = range(tc.x0, Q), tc.y0 = range(0, P), tc.y1 = range(tc.y0, P);
        if ((rnd() & 15) == 0) tc.x1 = tc.x0 - range(0, 3), tc.y1 = tc.y0 - range(0, 3);  // empty or inverted
        ta = tc;
        ta.base = pa + (tc.base - pc);
        for (int i = 0; i < std::max(0, tc.x1 - tc.x0); ++i) {
            const int a = range(-40, P + 40), b = range(-40, P + 40);
            spans[i] = {(int16_t)std::min(a, b), (int16_t)((rnd() & 7) ? std::max(a, b) : std::min(a, b) - 1)};
        }
        const uint16_t o = (uint16_t)rnd(), in = (uint16_t)rnd();
        fillColumnsC(tc, spans.data(), o, in);
        sky_fill_columns_p4(&ta, spans.data(), o, in);
        if (long d = differ(bc.data(), ba.data(), bc.size(), "fill")) {
            printf("fill: case %d (page %d x %d, %s, clip %d..%d x %d..%d, offset %d): %ld pixels differ\n", k, P, Q,
                   up ? "rot 3" : "rot 1", tc.x0, tc.x1, tc.y0, tc.y1, off, d);
            return 1;
        }
        pixels += (long)std::max(0, tc.x1 - tc.x0) * std::max(0, tc.y1 - tc.y0);
    }
    printf("fill: %d cases, %ld pixels: the same, guards untouched\n", cases, pixels);
    return 0;
}

// --- lines -----------------------------------------------------------------------------------------
// A frame of the given layout inside a guarded buffer: 0 rot 3 page, 1 rot 1 page, 2 row-major.
struct Small {
    std::vector<uint16_t> c, a;
    Target tc, ta;
};
void smallFrame(Small& f, int W, int H, int layout) {
    const int guard = 300, off = range(0, 7);
    f.c.assign((size_t)W * H + 2 * guard + 8, 0);
    for (auto& v : f.c) v = (uint16_t)rnd();
    f.a = f.c;
    uint16_t* pc = f.c.data() + guard + off;
    Target t;
    if (layout == 0) t.base = pc + (size_t)(W - 1) * H, t.xStride = -H, t.yStride = 1;
    else if (layout == 1) t.base = pc + (H - 1), t.xStride = H, t.yStride = -1;
    else t.base = pc, t.xStride = 1, t.yStride = W;
    t.x0 = range(0, W), t.x1 = range(t.x0, W), t.y0 = range(0, H), t.y1 = range(t.y0, H);
    if ((rnd() & 31) == 0) t.x1 = t.x0;
    f.tc = t;
    f.ta = t;
    f.ta.base = f.a.data() + (t.base - f.c.data());
}

int checkLines(int cases) {
    std::vector<Segment> segs(512);
    long drawn = 0;
    for (int k = 0; k < cases; ++k) {
        const int W = range(1, 220), H = range(1, 160), layout = range(0, 2);
        Small f;
        smallFrame(f, W, H, layout);
        const int n = range(0, 400);
        for (int i = 0; i < n; ++i) {
            // Mostly short pieces in and around the clip; some long, some degenerate.
            const int kind = range(0, 9);
            int x0 = range(-10, W + 10) * 16 + range(0, 15), y0 = range(-10, H + 10) * 16 + range(0, 15);
            int len = kind < 6 ? range(0, 40 * 16) : (kind < 8 ? range(0, 400 * 16) : range(0, 20));
            const float a = frand() * 6.2831853f;
            int x1 = x0 + (int)(len * std::cos(a)), y1 = y0 + (int)(len * std::sin(a));
            if (kind == 9 && (rnd() & 1)) x1 = x0, y1 = y0;
            if ((rnd() & 15) == 0) y1 = y0 + (x1 - x0) * (rnd() & 1 ? 1 : -1);  // exactly 45 degrees
            auto c16 = [](int v) { return (int16_t)std::max(0, std::min(32767, v)); };
            segs[i] = {c16(x0), c16(y0), c16(x1), c16(y1)};
        }
        const uint16_t col = (uint16_t)rnd();
        drawSegmentsC(f.tc, segs.data(), n, col);
        sky_draw_segments_p4(&f.ta, segs.data(), n, col);
        if (long d = differ(f.c.data(), f.a.data(), f.c.size(), "lines")) {
            printf("lines: case %d (frame %d x %d, layout %d, clip %d..%d x %d..%d, %d segments): %ld pixels differ\n", k, W,
                   H, layout, f.tc.x0, f.tc.x1, f.tc.y0, f.tc.y1, n, d);
            return 1;
        }
        drawn += n;
    }
    printf("lines: %d cases, %ld segments: the same pixels, guards untouched\n", cases, drawn);
    return 0;
}

// --- stars -----------------------------------------------------------------------------------------
int checkStars(int cases) {
    std::vector<StarHit> hits(600);
    uint16_t look[256], colour[256];
    long stamped = 0;
    for (int k = 0; k < cases; ++k) {
        const int W = range(1, 200), H = range(1, 150), layout = range(0, 2);
        Small f;
        smallFrame(f, W, H, layout);
        for (int i = 0; i < 256; ++i) {
            look[i] = (uint16_t)(range(0, 6) | (range(0, 32) << 8));
            colour[i] = (uint16_t)rnd();
        }
        StarPaint p;
        p.look = look, p.colour = colour, p.bg = (uint16_t)rnd(), p.swap = rnd() & 1;
        const int n = range(0, 600);
        for (int i = 0; i < n; ++i)
            hits[i] = {(int16_t)(range(-8, W + 8) * 16 + range(0, 15)), (int16_t)(range(-8, H + 8) * 16 + range(0, 15)),
                       (int8_t)rnd(), (int8_t)rnd(), 0};
        plotStarsC(f.tc, hits.data(), n, p);
        sky_plot_stars_p4(&f.ta, hits.data(), n, &p);
        if (long d = differ(f.c.data(), f.a.data(), f.c.size(), "stars")) {
            printf("stars: case %d (frame %d x %d, layout %d, clip %d..%d x %d..%d, %d stars): %ld pixels differ\n", k, W, H,
                   layout, f.tc.x0, f.tc.x1, f.tc.y0, f.tc.y1, n, d);
            return 1;
        }
        stamped += n;
    }
    printf("stars: %d cases, %ld stars: the same pixels, guards untouched\n", cases, stamped);
    return 0;
}

// --- frames ----------------------------------------------------------------------------------------
int checkFrames(int count) {
    static Page a, b, c;
    long pixels = 0, stars = 0, segs = 0;
    int zoomed = 0;
    for (int f = 0; f < count; ++f) {
        const Scene s = randomScene(f % 4 != 3);
        const int rot = (f & 1) ? 1 : 3;
        DomeRenderer r(s.d, s.sx, s.sy, s.sw, s.sh, (f % 5) != 4);
        if (s.zoomed) r.setView(s.view, s.fine);
        const uint32_t seed = rnd();
        a.fill(seed), b.fill(seed), c.fill(seed);
        useAsm = false;
        r.prepare(s.m, s.limit, s.col, s.swap, s.look);
        const int sc = r.starsShown(), gc = r.segmentsShown();
        r.draw(a.target(rot));
        useAsm = true;
        r.prepare(s.m, s.limit, s.col, s.swap, s.look);
        if (r.starsShown() != sc || r.segmentsShown() != gc) {
            printf("frames: frame %d: C shows %d stars and %d pieces, asm %d and %d\n", f, sc, gc, r.starsShown(),
                   r.segmentsShown());
            return 1;
        }
        r.draw(b.target(rot));
        // The same, drawn in slices of odd widths and heights (as two cores, or bands, would).
        for (int x = 0; x < kW;) {
            const int w = range(1, 300);
            for (int y = 0; y < kH;) {
                const int h = range(1, 400);
                r.draw(c.target(rot, x, y, x + w, y + h));
                y += h;
            }
            x += w;
        }
        if (long d = differ(a.mem.data(), b.mem.data(), a.mem.size(), "frame")) {
            printf("frames: frame %d (rot %d, dome %.1f %.1f r %.1f, limit %.2f): %ld pixels differ, C against asm\n", f, rot,
                   s.view.cx, s.view.cy, s.view.radius, s.limit, d);
            return 1;
        }
        if (long d = differ(b.mem.data(), c.mem.data(), b.mem.size(), "slices")) {
            printf("frames: frame %d: %ld pixels differ between the whole and the slices\n", f, d);
            return 1;
        }
        pixels += (long)s.sw * s.sh;
        stars += sc;
        segs += gc;
        zoomed += s.zoomed;
    }
    printf("frames: %d domes, %d of them zoomed (%ld pixels, %ld stars, %ld line pieces): 0 pixels differ, C against asm, whole "
           "against slices\n",
           count, zoomed, pixels, stars, segs);
    return 0;
}
// --- over ------------------------------------------------------------------------------------------
// drawOver (the sky dome's frames drawn over each page's last one): sequences of frames whose view
// creeps, jumps, zooms and comes back to 1x, with junk painted over the page after each frame and
// passed back as its repairs - drawn with the assembly and with the C (each its own page and memory),
// compared with each other and with the frame drawn whole.
int checkOver(int count) {
    static Page a, b, w;
    long frames = 0, over = 0;
    for (int sq = 0; sq < count; ++sq) {
        const int rot = (sq & 1) ? 1 : 3;
        DomeRenderer r(kDome, SQ_X, SQ_Y, SQ_W, SQ_H);
        DomeRenderer::PageMemory ma, mb;
        const uint32_t pageSeed = rnd();
        a.fill(pageSeed), b.fill(pageSeed);
        const double jd0 = 2433282.5 + rnd() % 36525 + frand();
        const astro::Observer o{-90.0 + 180.0 * frand(), -180.0 + 360.0 * frand(), 0};
        DomeColours col{(uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd()};
        const bool swap = (rnd() & 3) == 0;
        DomeView v;
        double jd = jd0;
        std::vector<DomeRenderer::Rect> junk;
        for (int f = 0; f < 12; ++f) {
            const uint32_t k = rnd() % 10;
            if (k < 5) v.cu += (frand() - 0.5f) * 0.03f / v.zoom, v.cv += (frand() - 0.5f) * 0.03f / v.zoom;
            else if (k < 7) v.zoom *= 0.7f + 0.6f * frand();
            else if (k < 8) {
                v.zoom = 1.0f + 3.0f * frand();
                const float an = frand() * 6.2831853f, rr = (rnd() & 1) ? 1.0f : frand();
                v.cu = std::cos(an) * rr, v.cv = std::sin(an) * rr;
            } else if (k < 9) v = DomeView();
            clampView(v);
            jd += (rnd() & 3) == 0 ? 0.002 : 0.00001;
            if (rnd() % 17 == 0) col.lines = (uint16_t)rnd();
            const Mat3f m = j2000ToHorizon(jd, o);
            const float limit = -1.0f + frand() * 8.0f;
            r.setView(viewDome(kDome, v), v.zoom > 1 && (rnd() & 3));
            useAsm = false;
            r.prepare(m, limit, col, swap, zoomStarLook(v.zoom));
            const bool whole = r.drawOver(a.target(rot), ma, junk.data(), (int)junk.size());
            useAsm = true;
            r.prepare(m, limit, col, swap, zoomStarLook(v.zoom));
            if (r.drawOver(b.target(rot), mb, junk.data(), (int)junk.size()) != whole) {
                printf("over: sequence %d frame %d: C and asm disagree on drawing whole\n", sq, f);
                return 1;
            }
            if (long d = differ(a.mem.data(), b.mem.data(), a.mem.size(), "over")) {
                printf("over: sequence %d frame %d (%.2fx at %.3f %.3f): %ld pixels differ, C against asm\n", sq, f, v.zoom,
                       v.cu, v.cv, d);
                return 1;
            }
            w.fill(9);
            r.draw(w.target(rot));
            long d = 0;
            for (int y = SQ_Y; y < SQ_Y + SQ_H; ++y)
                for (int x = SQ_X; x < SQ_X + SQ_W; ++x) d += a.at(rot, x, y) != w.at(rot, x, y);
            if (d) {
                printf("over: sequence %d frame %d (%.2fx at %.3f %.3f): %ld pixels differ from the frame drawn whole\n", sq, f,
                       v.zoom, v.cu, v.cv, d);
                return 1;
            }
            ++frames;
            over += !whole;
            // The screen's overlays: junk over the sky, the same in both pages.
            junk.clear();
            for (int j = range(0, 10); j > 0; --j) {
                const int x0 = range(SQ_X - 10, SQ_X + SQ_W), y0 = range(SQ_Y - 10, SQ_Y + SQ_H);
                const DomeRenderer::Rect rc{x0, y0, x0 + range(1, 90), y0 + range(1, 40)};
                junk.push_back(rc);
                const uint16_t c = (uint16_t)rnd();
                for (int y = std::max(SQ_Y, rc.y0); y < std::min(SQ_Y + SQ_H, rc.y1); ++y)
                    for (int x = std::max(SQ_X, rc.x0); x < std::min(SQ_X + SQ_W, rc.x1); ++x) {
                        const size_t at = rot == 3 ? (size_t)(1279 - x) * 720 + y : (size_t)x * 720 + (719 - y);
                        a.page[at] = b.page[at] = c;
                    }
            }
        }
    }
    printf("over: %d sequences, %ld frames (%ld drawn over the last): 0 pixels differ, C against asm and against drawn whole\n",
           count, frames, over);
    return 0;
}
#endif  // HAVE_ASM

// --- digest (host and P4) --------------------------------------------------------------------------
int digest(int count) {
    static Page a;
    uint64_t h = 1469598103934665603ull;
    for (int f = 0; f < count; ++f) {
        const Scene s = randomScene(f % 4 != 3, true);
        DomeRenderer r(s.d, s.sx, s.sy, s.sw, s.sh);
        if (s.zoomed) r.setView(s.view, s.fine);
        useAsm = false;
        r.prepare(s.m, s.limit, s.col, s.swap, s.look);
        a.fill(7);
        r.draw(a.target(3));
        for (int y = s.sy; y < s.sy + s.sh; ++y)
            for (int x = s.sx; x < s.sx + s.sw; ++x) h = (h ^ a.at(3, x, y)) * 1099511628211ull;
    }
    printf("%016llx\n", (unsigned long long)h);
    return 0;
}

// --- The old way: SkyDomeScreen's own C (before these kernels), M5GFX's shapes imitated ------------
struct Canvas {
    std::vector<uint16_t> px = std::vector<uint16_t>((size_t)kW * kH, 0);
    void pixel(int x, int y, uint16_t c) {
        if (x >= 0 && y >= 0 && x < kW && y < kH) px[(size_t)y * kW + x] = c;
    }
    void hline(int x0, int x1, int y, uint16_t c) {
        for (int x = x0; x <= x1; ++x) pixel(x, y, c);
    }
    void fillRect(int x, int y, int w, int h, uint16_t c) {
        for (int j = y; j < y + h; ++j) hline(x, x + w - 1, j, c);
    }
    void fillCircle(int cx, int cy, int r, uint16_t c) {
        for (int dy = -r; dy <= r; ++dy) {
            const int hw = (int)std::sqrt((double)(r * r + r - dy * dy));
            hline(cx - hw, cx + hw, cy + dy, c);
        }
    }
    void drawCircle(int cx, int cy, int r, uint16_t c) {  // midpoint
        int x = r, y = 0, e = 1 - r;
        while (x >= y) {
            const int pts[8][2] = {{x, y}, {y, x}, {-y, x}, {-x, y}, {-x, -y}, {-y, -x}, {y, -x}, {x, -y}};
            for (auto& p : pts) pixel(cx + p[0], cy + p[1], c);
            ++y;
            if (e < 0) e += 2 * y + 1;
            else --x, e += 2 * (y - x) + 1;
        }
    }
    void line(int x0, int y0, int x1, int y1, uint16_t c) {  // Bresenham
        const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
        int e = dx + dy;
        for (;;) {
            pixel(x0, y0, c);
            if (x0 == x1 && y0 == y1) break;
            const int e2 = 2 * e;
            if (e2 >= dy) e += dy, x0 += sx;
            if (e2 <= dx) e += dx, y0 += sy;
        }
    }
};

uint16_t mixF(uint16_t a, uint16_t b, float t) {  // SkyDomeScreen's mix()
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    const int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
    return (uint16_t)(((int)(ar + (br - ar) * t) << 11) | ((int)(ag + (bg - ag) * t) << 5) | (int)(ab + (bb - ab) * t));
}

void oldDome(Canvas& c, const Mat3f& m, float limit, const DomeColours& col) {
    c.fillRect(SQ_X, SQ_Y, SQ_W, SQ_H, col.outside);
    const int cx = (int)kDome.cx, cy = (int)kDome.cy, R = (int)kDome.radius;
    c.fillCircle(cx, cy, R, col.sky);
    c.drawCircle(cx, cy, R, col.border);
    c.drawCircle(cx, cy, R * 2 / 3, col.rings);
    c.drawCircle(cx, cy, R / 3, col.rings);
    const int nv = lineVertexCount();
    static std::vector<Vec3f> v;
    v.resize(nv);
    lineVerticesToFrame(m, v.data());
    for (int s = 0; s < lineSegmentCount(); ++s) {
        int a, b;
        lineSegment(s, a, b);
        const Vec3f p = v[a], q = v[b];
        if (p.z < 0 && q.z < 0) continue;
        const float ang = std::acos(std::max(-1.0f, std::min(1.0f, dot(p, q))));
        const int k = 1 + (int)(ang / (4.0f * (float)astro::kDeg));
        float px = 0, py = 0;
        bool prevOk = false;
        for (int i = 0; i <= k; ++i) {
            const float t = (float)i / k;
            Vec3f r{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, p.z + (q.z - p.z) * t};
            const float n = 1.0f / std::sqrt(dot(r, r));
            r = {r.x * n, r.y * n, r.z * n};
            float x, y;
            const bool ok = domeProject(kDome, r, x, y);
            if (ok && prevOk) c.line((int)px, (int)py, (int)x, (int)y, col.lines);
            px = x, py = y, prevOk = ok;
        }
    }
    const int ns = starsBrighterThan(limit);
    static std::vector<Vec3f> sv;
    sv.resize(ns);
    starsToFrame(m, ns, sv.data());
    for (int i = 0; i < ns; ++i) {
        float x, y;
        if (!domeProject(kDome, sv[i], x, y)) continue;
        const float mag = starMag(i);
        const uint16_t sc = starColor565(i);
        const int px = (int)x, py = (int)y;
        if (mag < 2.5f) {
            c.fillCircle(px, py, mag < 0.5f ? 4 : (mag < 1.5f ? 3 : 2), sc);
        } else if (mag < limit - 1.2f) {
            const uint16_t edge = mixF(col.sky, sc, 0.5f);
            c.pixel(px, py, sc);
            c.pixel(px - 1, py, edge), c.pixel(px + 1, py, edge), c.pixel(px, py - 1, edge), c.pixel(px, py + 1, edge);
        } else {
            c.pixel(px, py, mixF(col.sky, sc, 0.7f + 0.3f * starLevel(mag, limit)));
        }
    }
}

// The screen's colours at night (SkyDomeScreen: theme::BG, skyColour(-20), theme::BORDER,
// mix(bg, RING_COL, 0.7), mix(bg, LINE_COL, 1)).
DomeColours nightColours() {
    DomeColours c;
    c.outside = rgb(0x10, 0x14, 0x18);
    c.sky = rgb(6, 10, 24);
    c.border = rgb(0x44, 0x44, 0x44);
    c.rings = mixF(c.sky, rgb(0x2a, 0x34, 0x44), 0.7f);
    c.lines = rgb(0x2c, 0x4a, 0x70);
    return c;
}

// The limit giving about n stars (the brightest first).
float limitFor(int n) {
    float m = -2;
    while (m < 6.4f && starsBrighterThan(m) < n) m += 0.05f;
    return m;
}

// --- bench -----------------------------------------------------------------------------------------
int bench(const char* what, int reps, bool viaAsm) {
    useAsm = viaAsm;
    const astro::Observer glasgow{55.8642, -4.2518, 40};
    const Mat3f m = j2000ToHorizon(2461373.25, glasgow);  // 2026-11-28 18:00 UTC
    const bool dark = strstr(what, "3k") != nullptr;
    const float limit = limitFor(dark ? 3000 : 1800);
    const DomeColours col = nightColours();
    static Page page;
    static DomeRenderer r(kDome, SQ_X, SQ_Y, SQ_W, SQ_H);
    const Target t = page.target(3, SQ_X, SQ_Y, SQ_X + SQ_W, SQ_Y + SQ_H);
    volatile int sink = 0;
    if (!strncmp(what, "project", 7)) {
        static std::vector<StarHit> out(starCount());
        const ProjParams p = projParams(m, kDome);
        const int n = starsBrighterThan(limit);
        for (int i = 0; i < reps; ++i) sink = sink + projectStars(p, starTable(), n, out.data());
    } else if (!strcmp(what, "prepare")) {
        for (int i = 0; i < reps; ++i) r.prepare(m, limit, col);
    } else if (!strcmp(what, "draw")) {
        r.prepare(m, limit, col);
        for (int i = 0; i < reps; ++i) r.draw(t);
    } else if (!strcmp(what, "fill")) {
        static std::vector<Span> spans(SQ_W);
        for (int i = 0; i < SQ_W; ++i) {
            const double dx = SQ_X + i + 0.5 - kDome.cx, R = kDome.radius;
            const double s = dx * dx < R * R ? std::sqrt(R * R - dx * dx) : -1;
            spans[i] = s < 0 ? Span{0, 0} : Span{(int16_t)std::ceil(kDome.cy - s - 0.5), (int16_t)(std::floor(kDome.cy + s - 0.5) + 1)};
        }
        for (int i = 0; i < reps; ++i) fillColumns(t, spans.data(), col.outside, col.sky);
    } else if (!strncmp(what, "frame", 5) && !strchr(what, 'Z')) {
        for (int i = 0; i < reps; ++i) {
            r.prepare(m, limit, col);
            r.draw(t);
        }
    } else if (!strncmp(what, "frameZ", 6) || !strcmp(what, "prepareZ4") || !strcmp(what, "drawZ4")) {
        // Following the ISS at the top of its pass from Glasgow, 28 Nov 2026 18:00 UTC (as near as
        // matters: 60 degrees up in the south-south-east), the screen's way.
        const float zoom = strstr(what, "Z2") ? 2.0f : 4.0f;
        DomeView v;
        v.zoom = zoom;
        float su, sv;
        dirToUnit(kDome, fromAltAz(60.0f, 160.0f), su, sv);
        followStep(v, kDome, su, sv, 0.033f);
        const float lim = 5.6f + zoomStarBoost(zoom);
        const StarLook look = zoomStarLook(zoom);
        DomeColours zc = col;
        zc.fineRings = zc.rings;
        if (!strcmp(what, "drawZ4")) {
            r.setView(viewDome(kDome, v), true);
            r.prepare(m, lim, zc, false, look);
            for (int i = 0; i < reps; ++i) r.draw(t);
        } else {
            for (int i = 0; i < reps; ++i) {
                v.cu += 1e-4f;  // a view that moves: everything set up again each frame
                r.setView(viewDome(kDome, v), true);
                r.prepare(m, lim, zc, false, look);
                if (strcmp(what, "prepareZ4")) r.draw(t);
            }
        }
    } else if (!strcmp(what, "old")) {
        static Canvas c;
        for (int i = 0; i < reps; ++i) oldDome(c, m, limit, col);
    } else {
        printf("bench: what?\n");
        return 2;
    }
    printf("%s: %d stars brighter than %.2f, %d above the horizon, %d line pieces, %d points; the renderer holds %u bytes\n",
           what, starsBrighterThan(limit), limit, r.starsShown(), r.segmentsShown(), r.pointCount(), (unsigned)r.bytes());
    return 0;
}

// --- render (host) ---------------------------------------------------------------------------------
#if !defined(__riscv)
uint32_t crc32(const uint8_t* p, size_t n, uint32_t c = 0) {
    c = ~c;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}
bool writePng(const char* path, int w, int h, const std::vector<uint8_t>& rgb) {
    std::vector<uint8_t> raw;
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgb.begin() + (size_t)y * w * 3, rgb.begin() + (size_t)(y + 1) * w * 3);
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) a = (a + v) % 65521, b = (b + a) % 65521;
    for (size_t i = 0; i < raw.size(); i += 65535) {
        const size_t n = std::min<size_t>(65535, raw.size() - i);
        z.push_back(i + n == raw.size());
        z.push_back(n & 255), z.push_back(n >> 8), z.push_back(~n & 255), z.push_back((~n >> 8) & 255);
        z.insert(z.end(), raw.begin() + i, raw.begin() + i + n);
    }
    const uint32_t ad = (b << 16) | a;
    for (int k = 3; k >= 0; --k) z.push_back((ad >> (8 * k)) & 255);
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    auto chunk = [&](const char* type, const std::vector<uint8_t>& d) {
        uint8_t len[4] = {(uint8_t)(d.size() >> 24), (uint8_t)(d.size() >> 16), (uint8_t)(d.size() >> 8), (uint8_t)d.size()};
        fwrite(len, 1, 4, f);
        std::vector<uint8_t> td(type, type + 4);
        td.insert(td.end(), d.begin(), d.end());
        fwrite(td.data(), 1, td.size(), f);
        const uint32_t c = crc32(td.data(), td.size());
        uint8_t cc[4] = {(uint8_t)(c >> 24), (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};
        fwrite(cc, 1, 4, f);
    };
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ih = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                               (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h, 8, 2, 0, 0, 0};
    chunk("IHDR", ih);
    chunk("IDAT", z);
    chunk("IEND", {});
    return fclose(f) == 0;
}

int render(int argc, char** argv) {
    const char* out = argv[2];
    const double when = argc > 3 ? atof(argv[3]) : 1795888800.0;  // 2026-11-28 18:00 UTC
    astro::Observer o{55.8642, -4.2518, 40};
    if (argc > 5) o.latDeg = atof(argv[4]), o.lonDeg = atof(argv[5]);
    const float limit = argc > 6 ? (float)atof(argv[6]) : limitFor(1800);
    const Mat3f m = j2000ToHorizon(astro::jdFromUnix(when), o);
    const DomeColours col = nightColours();
    static Canvas old;
    oldDome(old, m, limit, col);
    static Page page;
    page.fill(1);
    DomeRenderer r(kDome, SQ_X, SQ_Y, SQ_W, SQ_H);
    r.prepare(m, limit, col);
    r.draw(page.target(3));
    const int W = 2 * SQ_W + 20, H = SQ_H;
    std::vector<uint8_t> rgbOut((size_t)W * H * 3, 0);
    auto put = [&](int x, int y, uint16_t c) {
        uint8_t* p = &rgbOut[((size_t)y * W + x) * 3];
        p[0] = (uint8_t)(((c >> 11) & 31) * 255 / 31), p[1] = (uint8_t)(((c >> 5) & 63) * 255 / 63), p[2] = (uint8_t)((c & 31) * 255 / 31);
    };
    for (int y = 0; y < SQ_H; ++y)
        for (int x = 0; x < SQ_W; ++x) {
            put(x, y, old.px[(size_t)(SQ_Y + y) * kW + SQ_X + x]);
            put(SQ_W + 20 + x, y, page.at(3, SQ_X + x, SQ_Y + y));
        }
    if (!writePng(out, W, H, rgbOut)) {
        printf("render: can't write %s\n", out);
        return 1;
    }
    printf("render: %s: left SkyDomeScreen's C, right the kernels; limit %.2f, %d stars up, %d line pieces\n", out, limit,
           r.starsShown(), r.segmentsShown());
    return 0;
}
#endif

}  // namespace

int main(int argc, char** argv) {
    const char* what = argc > 1 ? argv[1] : "frames";
    if (argc > 2 && strcmp(what, "bench") && strcmp(what, "render")) g_seed = (uint32_t)strtoul(argv[2], nullptr, 0) | 1;
    const int count = argc > 3 ? atoi(argv[3]) : 0;
    if (!strcmp(what, "digest")) return digest(count ? count : 40);
    if (!strcmp(what, "bench") && argc > 4) return bench(argv[2], atoi(argv[3]), atoi(argv[4]) != 0);
#if !defined(__riscv)
    if (!strcmp(what, "render") && argc > 2) return render(argc, argv);
#endif
#if HAVE_ASM
    if (!strcmp(what, "project")) return checkProject(count ? count : 60);
    if (!strcmp(what, "fill")) return checkFill(count ? count : 3000);
    if (!strcmp(what, "lines")) return checkLines(count ? count : 3000);
    if (!strcmp(what, "stars")) return checkStars(count ? count : 3000);
    if (!strcmp(what, "frames")) return checkFrames(count ? count : 24);
    if (!strcmp(what, "over")) return checkOver(count ? count : 12);
#endif
    printf("check project|fill|lines|stars|frames|over|digest [seed [count]] | bench WHAT REPS ASM | render OUT.png ...\n");
    return 2;
}
