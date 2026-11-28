// The globe's PIE assembly (lib/globe/src/globe_kernels_pie.S) against its C twins, bit for
// bit, under qemu with the P4's PIE (see run.sh). Built for RV32 with -DGLOBE_PIE, so
// expandRow565 and lerpColumns are the device's dispatch - assembly wherever the alignment
// allows, the C round it - and expandRow565C and lerpColumnsC are the reference.
//
//   check rows [seed [reps]]  random rows (reps per width, 24 by default): every width 0..1280, both S, both byte orders, odd
//                           starts and alignments, values from real to extreme
//   check lerp [seed]       lerpColumns likewise
//   check rows4 [seed [n]]  blockRow4 (a block row's columns and blocks in one) against blockRow4C
//   check shade [seed [spans]]  shadeSpan (globe_kernels_fpu.S) against shadeSpanC: random
//                           cameras, rows, colours and light, spans of 0..322 rays at any
//                           alignment, outputs and their guards compared
//   check fill [seed]       fill565 against fill565C: every length to 1292, every alignment
//   check line [seed [n]]   lineSpan against lineSpanC: random frames and lines, edges and all, the
//                           whole frame's rows or a band of them, odd values now and then (alpha32
//                           and hw at their bounds, NaN, infinite; y0 xoff slope NaN, infinite,
//                           huge); and the assembly's callee-saved registers
//   check shadetex [seed [spans [EARTH_BIN]]]  shadeSpan with the Earth texture
//                           (globe_shade_tex_fpu) against its C: random cameras and rows as
//                           shade's, textures made by test/test_globe/synth_earth.h (plausible ones
//                           and wild ones: any texel, any relief table) and EARTH_BIN (the real
//                           earth.bin) when given, either level, every switch, odd looks
//   check detail [seed [cases [EARTH_BIN]]]  detailBlocks (globe_kernels_detail.S, the texture's
//                           per-pixel detail) against detailBlocksC: random blocks on the synthetic
//                           textures (plausible and wild) and EARTH_BIN, any place on a face, any
//                           green and share, the blend's columns in either layout, the renderer's
//                           values or extremes, 1-4 rows from any row, both byte orders
//                           [CLOUDS_BIN after EARTH_BIN: the real cloud map over it; the synthetic
//                           textures get test/test_globe/synth_clouds.h's maps] three spans in four
//                           with clouds (globe_shade_texc_fpu), half of those with their shadows
//                           (globe_shade_texs_fpu), any far edge and gain, odd looks
//   check kat               test/test_globe/shade_kat.h's rays: C and assembly give its hashes,
//                           flat, with the synthetic texture (the TexRay too) and with its clouds
//   check frames [EARTH_BIN [CLOUDS_BIN]]  whole frames of both views, PIE on and off; with the
//                           synthetic texture too, and with EARTH_BIN when given; then with clouds
//                           (synthetic, and CLOUDS_BIN over EARTH_BIN), without and with shadows
//   check bench WHAT REPS PIE   for instruction counts (run.sh COUNT=1): WHAT is expand4,
//                           expand2, lerp (a row), or sat, chase, sat2 (S = 2): the Earth of a
//                           1280x720 frame; sat+, chase+, sat2+ the whole frame; page-sat,
//                           page-chase: whole frames as the Tab5's page mode draws them
//
// Exits 0 only if nothing differs.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "globe.h"
#include "globe_kernels.h"
#include "globe_scene.h"
#include "satellite.h"
#include "../../test/test_globe/shade_kat.h"
#include "../../test/test_globe/synth_clouds.h"
#include "../../test/test_globe/synth_earth.h"

using namespace globe;
using kernels::expandRow565;
using kernels::expandRow565C;
using kernels::lerpColumns;
using kernels::lerpColumnsC;

namespace {

uint32_t g_seed = 1;
uint32_t rnd() {  // xorshift32
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}
int range(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }  // [lo, hi]

constexpr int kMaxW = 1280;
constexpr int kCols = kMaxW / 2 + 2;
constexpr int kGuard = 64;  // elements either side, so stray writes show and over-reads stay in

// Column values for one channel. Modes: 0 the renderer's own (a lerp of grid values within
// 0..max*64, the Bayer dither), 1 a lerp of any int16 values, 2 anything within +-2^29 (the
// C's sums can't overflow), 3 the ends of those ranges and their neighbours.
void fillColumns(int32_t* c, int n, int mode, int maxSteps) {
    static const int32_t edge[] = {0, 1, -1, 2, -2, 7, 8, 16383, 16384, (1 << 19) - 1, 1 << 19, (1 << 20) - 1,
                                   1 << 20, (1 << 29), -(1 << 29), (1 << 29) - 1, -(1 << 29) + 1, 1 << 28,
                                   -(1 << 28), 32767 << 8, -32768 << 8, 65535 << 8, -65535 << 8};
    std::vector<int16_t> top(n), bot(n);
    switch (mode) {
        case 0: {
            const int fy = range(0, 256);
            for (int i = 0; i < n; ++i) top[i] = (int16_t)range(0, maxSteps * 64), bot[i] = (int16_t)range(0, maxSteps * 64);
            lerpColumnsC(top.data(), bot.data(), fy, n, c);
            break;
        }
        case 1: {
            const int fy = range(0, 256);
            for (int i = 0; i < n; ++i) top[i] = (int16_t)rnd(), bot[i] = (int16_t)rnd();
            lerpColumnsC(top.data(), bot.data(), fy, n, c);
            break;
        }
        case 2:
            for (int i = 0; i < n; ++i) c[i] = range(-(1 << 29), 1 << 29);
            break;
        default:
            for (int i = 0; i < n; ++i)
                c[i] = (rnd() & 3) ? edge[rnd() % (sizeof edge / sizeof edge[0])] : range(-(1 << 29), 1 << 29);
            break;
    }
}

// One row through both, every pixel of the buffer (and its guards) compared.
struct RowCase {
    int S, W, bxa, bxb, mode;
    bool swap;
    int colOff[3], rowOff;
};

long g_rows = 0, g_rowsAsm = 0, g_pixels = 0, g_pixelsAsm = 0, g_bad = 0;

bool runRow(const RowCase& rc, bool bayer) {
    alignas(16) static int32_t colBuf[3][kCols + 2 * kGuard];
    alignas(16) static uint16_t refBuf[kMaxW + 2 * kGuard], pieBuf[kMaxW + 2 * kGuard];
    int32_t* col[3];
    const int blocks = (rc.W + rc.S - 1) / rc.S;
    for (int c = 0; c < 3; ++c) {
        for (int i = 0; i < kCols + 2 * kGuard; ++i) colBuf[c][i] = (int32_t)rnd();  // over-reads see junk
        col[c] = colBuf[c] + kGuard + rc.colOff[c];
        fillColumns(col[c], blocks + 1, rc.mode, c == 1 ? 63 : 31);
    }
    int32_t th[8];
    for (int k = 0; k < 4; ++k) {
        static const uint8_t bay[4] = {0, 8, 2, 10};
        th[k] = bayer ? (((bay[k] + (int)(rnd() & 5)) & 15) << 10) + 8 : range(-(1 << 29), 1 << 29);
        th[k + 4] = th[k];
    }
    for (int i = 0; i < kMaxW + 2 * kGuard; ++i) refBuf[i] = pieBuf[i] = (uint16_t)rnd();
    uint16_t* ref = refBuf + kGuard + rc.rowOff;
    uint16_t* pie = pieBuf + kGuard + rc.rowOff;
    expandRow565C(col[0], col[1], col[2], rc.S, rc.bxa, rc.bxb, rc.W, th, rc.swap, ref);
    expandRow565(col[0], col[1], col[2], rc.S, rc.bxa, rc.bxb, rc.W, th, rc.swap, pie);
    // Did the assembly take part? (The dispatch's own test, repeated.)
    const int whole = std::min(rc.bxb, rc.W / rc.S);
    const unsigned mis = (unsigned)((uintptr_t)(pie + rc.bxa * rc.S) & 15), bytes = 2u * rc.S;
    bool viaAsm = false;
    if (whole - rc.bxa >= 4 && mis % bytes == 0) {
        const int b0 = rc.bxa + (int)(((16 - mis) & 15) / bytes);
        const int quads = (whole - b0) >> 2;
        if (quads > 0) viaAsm = true, g_pixelsAsm += 4L * quads * rc.S;
    }
    ++g_rows;
    g_rowsAsm += viaAsm;
    g_pixels += std::max(0, std::min(rc.W, rc.bxb * rc.S) - rc.bxa * rc.S);
    if (memcmp(refBuf, pieBuf, sizeof refBuf) != 0) {
        if (g_bad < 10) {
            int first = -1, count = 0;
            for (int i = 0; i < kMaxW + 2 * kGuard; ++i)
                if (refBuf[i] != pieBuf[i]) count++, first = first < 0 ? i - kGuard - rc.rowOff : first;
            printf("MISMATCH S=%d W=%d bx %d..%d mode %d swap %d cols+%d/%d/%d row+%d: %d px, first x=%d (C %04x PIE %04x)\n",
                   rc.S, rc.W, rc.bxa, rc.bxb, rc.mode, rc.swap, rc.colOff[0], rc.colOff[1], rc.colOff[2], rc.rowOff,
                   count, first, ref[first], pie[first]);
        }
        ++g_bad;
        return false;
    }
    return true;
}

int checkRows(int reps) {
    for (int W = 0; W <= kMaxW; ++W) {
        for (int rep = 0; rep < reps; ++rep) {
            RowCase rc;
            rc.S = (rep & 1) ? 2 : 4;
            rc.swap = (rep & 2) != 0;
            rc.W = W;
            const int blocks = (W + rc.S - 1) / rc.S;
            if (rep < 4) {
                rc.bxa = 0, rc.bxb = blocks;  // the whole row
            } else {
                rc.bxa = range(0, blocks);
                rc.bxb = range(rc.bxa, blocks);
            }
            rc.mode = (rep >> 2) & 3;
            if (rep >= 16) rc.mode = (int)(rnd() & 3);
            for (int c = 0; c < 3; ++c) rc.colOff[c] = (rep < 8) ? 0 : range(0, 3);
            rc.rowOff = (rep < 8) ? 0 : (rnd() & 1) ? range(0, 7) : 4 * range(0, 1);
            runRow(rc, rc.mode < 2 || (rnd() & 1));
        }
    }
    printf("rows: %ld rows (%ld through the assembly), %ld span pixels (%ld by the assembly): %ld differ\n", g_rows,
           g_rowsAsm, g_pixels, g_pixelsAsm, g_bad);
    return g_bad == 0 ? 0 : 1;
}

int checkLerp() {
    alignas(16) static int16_t top[kCols + 2 * kGuard], bot[kCols + 2 * kGuard];
    alignas(16) static int32_t ref[kCols + 2 * kGuard], pie[kCols + 2 * kGuard];
    long cases = 0, values = 0, bad = 0;
    for (int n = 0; n <= kCols; ++n) {
        for (int rep = 0; rep < 24; ++rep) {
            const int fy = rep == 0 ? 0 : rep == 1 ? 256 : range(0, 256);
            const int to = range(0, 7), bo = range(0, 7), oo = range(0, 3);
            for (int i = 0; i < kCols + 2 * kGuard; ++i) {
                const int m = rep % 3;
                top[i] = m == 0 ? (int16_t)range(0, 4032) : m == 1 ? (int16_t)rnd() : (rnd() & 1 ? 32767 : -32768);
                bot[i] = m == 0 ? (int16_t)range(0, 4032) : m == 1 ? (int16_t)rnd() : (rnd() & 1 ? 32767 : -32768);
                ref[i] = pie[i] = (int32_t)rnd();
            }
            lerpColumnsC(top + kGuard + to, bot + kGuard + bo, fy, n, ref + kGuard + oo);
            lerpColumns(top + kGuard + to, bot + kGuard + bo, fy, n, pie + kGuard + oo);
            ++cases;
            values += n;
            if (memcmp(ref, pie, sizeof ref) != 0) {
                if (bad < 10) printf("MISMATCH lerp n=%d fy=%d offsets %d/%d/%d\n", n, fy, to, bo, oo);
                ++bad;
            }
        }
    }
    printf("lerp: %ld calls, %ld columns: %ld differ\n", cases, values, bad);
    return bad == 0 ? 0 : 1;
}

// Block rows (blockRow4: the columns of four pixel rows and their blocks in one): random grid
// rows - the renderer's values or any int16, extremes too - at any column, frames to 736 wide at
// any 2-byte alignment and stride (16-byte rows or not), 1-4 rows, both byte orders, random
// dither; the whole buffer and its guards compared with blockRow4C's.
int checkRows4(int reps) {
    using kernels::kWork4;
    constexpr int kW = kernels::kMaxWidth4, kRowsMax = 4, kStr = kW + 24, G = 64;
    static EarthScratch::Row top, bot;
    static std::vector<uint16_t> ref((size_t)kStr * kRowsMax + 2 * G), got(ref.size());
    static int32_t workA[kWork4 + 8], workB[kWork4 + 8];
    long calls = 0, viaAsm = 0, bad = 0, px = 0;
    for (int rep = 0; rep < reps; ++rep) {
        const int W = rep < 40 ? 720 : range(4, kW);
        // Mostly rows of whole 16 bytes (where the assembly can go), now and then not.
        const int stride = (rnd() & 3) ? ((W + 7) & ~7) + 8 * range(0, 2) : W + range(0, 23);
        const int rows = (rnd() & 3) ? 4 : range(1, 4);
        const int blocks = (W + 3) / 4;
        int bxa = (rnd() & 1) ? 0 : range(0, blocks), bxb = (rnd() & 1) ? blocks : range(bxa, blocks);
        if (rep < 40) bxa = rep & 1, bxb = blocks - (rep & 2);
        const int mode = rnd() % 3;
        for (int i = 0; i < EarthScratch::kCols; ++i) {
            int16_t* t[6] = {top.r, top.g, top.b, bot.r, bot.g, bot.b};
            for (int c = 0; c < 6; ++c)
                t[c][i] = mode == 0 ? (int16_t)range(0, (c % 3 == 1 ? 63 : 31) * 64)
                          : mode == 1 ? (int16_t)rnd()
                                      : (int16_t)((rnd() & 1) ? 32767 - (int)(rnd() & 3) : -32768 + (int)(rnd() & 3));
        }
        int32_t th[4][8];
        for (int r = 0; r < 4; ++r)
            for (int k = 0; k < 4; ++k) {
                static const uint8_t bay[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
                th[r][k] = th[r][k + 4] = (rnd() & 3) ? (bay[r][k] << 10) + 8 : range(-(1 << 29), 1 << 29);
            }
        const bool swap = (rnd() & 1) != 0;
        const int off = (rnd() & 3) ? 4 * range(0, 1) : range(0, 7);
        for (size_t i = 0; i < ref.size(); ++i) ref[i] = got[i] = (uint16_t)rnd();
        for (int i = 0; i < kWork4 + 8; ++i) workA[i] = workB[i] = (int32_t)rnd();
        uint16_t* r0 = reinterpret_cast<uint16_t*>(((uintptr_t)(ref.data() + G) + 15) & ~(uintptr_t)15) + off;
        uint16_t* g0 = got.data() + (r0 - ref.data());
        const int wo = range(0, 3);  // the work at any 4-byte alignment
        kernels::blockRow4C(top.r, bot.r, EarthScratch::kCols, bxa, bxb, W, rows, th, swap, r0, stride, workA + wo);
        kernels::usePie = true;
        kernels::blockRow4(top.r, bot.r, EarthScratch::kCols, bxa, bxb, W, rows, th, swap, g0, stride, workB + wo);
        // The dispatch's own test, repeated: did the assembly take part?
        const unsigned mis = (unsigned)((uintptr_t)(g0 + 4 * bxa) & 15);
        const int b0 = bxa + (mis == 8 ? 1 : 0), quads = (std::min(bxb, W / 4) - b0) >> 2;
        viaAsm += bxb + 1 - bxa > 1 && ((stride * 2) & 15) == 0 && (mis == 0 || mis == 8) && quads > 0;
        ++calls;
        px += (long)rows * std::max(0, std::min(W, 4 * bxb) - 4 * bxa);
        // And the columns left in the work (rows4Cols: detailBlocks reads them).
        bool colsSame = true;
        const int n = bxb + 1 - bxa;
        if (n > 1)
            for (int r = 0; r < rows; ++r)
                for (int c = 0; c < 3; ++c)
                    colsSame = colsSame && !memcmp(kernels::rows4Cols(workA + wo) + (4 * c + r) * kernels::kWorkCols4,
                                                   kernels::rows4Cols(workB + wo) + (4 * c + r) * kernels::kWorkCols4,
                                                   4 * (size_t)n);
        if (ref != got || !colsSame) {
            if (bad < 10) {
                size_t i = 0;
                while (i < ref.size() && ref[i] == got[i]) ++i;
                printf("MISMATCH rows4 W=%d stride %d rows %d bx %d..%d mode %d swap %d off %d: first at %ld (C %04x asm %04x)%s\n",
                       W, stride, rows, bxa, bxb, mode, swap, off, (long)(i - (r0 - ref.data())),
                       i < ref.size() ? ref[i] : 0, i < ref.size() ? got[i] : 0, colsSame ? "" : ", the work's columns differ");
            }
            ++bad;
        }
    }
    printf("rows4: %ld block rows (%ld through the assembly), %ld pixels: %ld differ\n", calls, viaAsm, px, bad);
    return bad == 0 && viaAsm > calls / 4 ? 0 : 1;
}

// --- Spans of rays ----------------------------------------------------------------------------
float frand(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() >> 8) * (1.0f / 16777216.0f); }
Vec3f unitRand() {
    for (;;) {
        const Vec3f v = {frand(-1, 1), frand(-1, 1), frand(-1, 1)};
        const float l = length(v);
        if (l > 0.1f && l <= 1) return v * (1.0f / l);
    }
}

// A camera and a row as EarthPass sets them up (globe.cpp), from random but plausible values:
// the eye 1.0005 to 12 radii out, any orientation, any row of a 1280-wide frame or beyond,
// random colours and light. mode 1 makes the colours and constants anything within a range
// the renderer never uses, so that no sum is checked only where it happens to be tame.
kernels::ShadeParams randomParams(int mode, float& u0, float& du, int& n) {
    kernels::ShadeParams p;
    const float r = (rnd() & 1) ? frand(1.0005f, 1.2f) : frand(1.0005f, 12.0f);
    const Vec3f eye = unitRand() * r;
    Vec3f fwd = (rnd() & 3) ? normalize(eye * -1.0f + unitRand() * frand(0, 1.2f)) : unitRand();
    Vec3f up = normalize(cross(cross(fwd, unitRand()), fwd));
    if (!(length(up) > 0.5f)) up = normalize(cross(fwd, Vec3f{0.3f, 0.5f, 0.8f}));
    const Vec3f right = cross(fwd, up);
    const float focal = frand(80, 2000), inv2F = 0.5f / focal;
    const float rg = std::min(frand(1.005f, 1.05f), 0.5f * (1.0f + r));
    p.E = eye;
    p.K1 = dot(eye, eye) - 1.0f;
    p.invGlow = 1.0f / (rg * rg - 1.0f);
    p.right2 = right * 2.0f;
    p.fwd = fwd;
    p.eR = dot(eye, p.right2);
    p.eF = dot(eye, fwd);
    p.sun = unitRand();
    p.satDir = unitRand();
    p.cosFoot = (rnd() & 3) ? 1.0f / r : (rnd() & 1) ? 2.0f : frand(-1, 1);
    p.tw = std::sin(frand(0.5f, 12) * 0.0174533f);
    p.invTw = 0.5f / std::max(p.tw, 1e-4f);
    p.landScale = (rnd() & 7) ? 1.0f / 65536.0f : 0.0f;
    const float cmax = mode ? 200.0f : 1.0f;
    auto steps = [&]() {
        return kernels::Steps{frand(0, 31) * cmax, frand(0, 63) * cmax, frand(0, 31) * cmax};
    };
    auto diff = [&]() {
        return kernels::Steps{frand(-31, 31) * cmax, frand(-63, 63) * cmax, frand(-31, 31) * cmax};
    };
    p.nO = steps(), p.dN = diff(), p.dO = steps(), p.dD = diff();
    p.atm = steps(), p.space = steps(), p.footAdd = steps();
    if (mode) p.landScale *= frand(0.5f, 3), p.invGlow *= frand(-3, 3), p.tw = frand(-0.5f, 0.5f), p.invTw = frand(-50, 50);
    const float y = frand(-400, 1100), cy = 360;
    const float v = (cy - y) * inv2F;
    p.v2 = v * v;
    p.A = fwd * (1.0f - p.v2) + up * (2.0f * v);
    p.eA = dot(p.E, p.A);
    const int S = (rnd() & 1) ? 4 : 2;
    n = (rnd() & 3) ? range(0, 1280 / S + 2) : range(0, 5);
    u0 = (frand(-200, 1480) - 640) * inv2F;
    du = S * inv2F;
    return p;
}

int checkShade(int spans) {
    constexpr int kMax = 1280 / 2 + 2, G = 8;
    static int16_t ref[3][kMax + 2 * G], got[3][kMax + 2 * G];
    long rays = 0, bad = 0, badSpans = 0, earth = 0;
    for (int sp = 0; sp < spans; ++sp) {
        float u0, du;
        int n;
        const kernels::ShadeParams p = randomParams(sp % 5 == 4, u0, du, n);
        const int off = range(0, 3);  // any 2-byte alignment
        for (int c = 0; c < 3; ++c)
            for (int i = 0; i < kMax + 2 * G; ++i) ref[c][i] = got[c][i] = (int16_t)rnd();
        kernels::shadeSpanC(p, u0, du, n, ref[0] + G + off, ref[1] + G + off, ref[2] + G + off);
        kernels::usePie = true;
        kernels::shadeSpan(p, u0, du, n, got[0] + G + off, got[1] + G + off, got[2] + G + off);
        rays += n;
        long d = 0;
        for (int c = 0; c < 3; ++c)
            for (int i = 0; i < kMax + 2 * G; ++i) d += ref[c][i] != got[c][i];
        for (int i = 0; i < n; ++i) earth += ref[0][G + off + i] != (int16_t)(int)std::fmin(p.space.r * 64, 31 * 64);
        if (d) {
            if (badSpans < 10) {
                int first = -1;
                for (int i = 0; i < kMax + 2 * G && first < 0; ++i)
                    for (int c = 0; c < 3; ++c)
                        if (ref[c][i] != got[c][i]) first = i - G - off;
                printf("MISMATCH span %d n=%d: %ld values, first at ray %d (C %d %d %d, asm %d %d %d)\n", sp, n, d, first,
                       ref[0][G + off + first], ref[1][G + off + first], ref[2][G + off + first],
                       got[0][G + off + first], got[1][G + off + first], got[2][G + off + first]);
            }
            ++badSpans, bad += d;
        }
    }
    printf("shade: %d spans, %ld rays (%ld not plain space): %ld spans, %ld values differ\n", spans, rays, earth,
           badSpans, bad);
    return badSpans == 0 ? 0 : 1;
}

int checkFill() {
    constexpr int kMax = 1300, G = 16;
    alignas(16) static uint16_t ref[kMax + 2 * G], got[kMax + 2 * G];
    long calls = 0, px = 0, bad = 0;
    for (int n = 0; n <= kMax - 8; ++n) {
        for (int rep = 0; rep < 8; ++rep) {
            const int off = rep < 8 ? rep : range(0, 7);
            const uint16_t v = (uint16_t)rnd();
            for (int i = 0; i < kMax + 2 * G; ++i) ref[i] = got[i] = (uint16_t)rnd();
            kernels::fill565C(ref + G + off, n, v);
            kernels::fill565(got + G + off, n, v);
            ++calls, px += n;
            if (memcmp(ref, got, sizeof ref) != 0) {
                if (bad < 10) printf("MISMATCH fill n=%d offset %d\n", n, off);
                ++bad;
            }
        }
    }
    printf("fill: %ld calls, %ld pixels: %ld differ\n", calls, px, bad);
    return bad == 0 ? 0 : 1;
}

}  // namespace

// The line's assembly called with every callee-saved register (s0-s11, fs0-fs11), gp and tp
// set to a pattern first: the mask of those it changed (bit i s_i, 12 + i fs_i, 24 gp, 25 tp,
// 26 sp), each put back. (The compare of the pixels can't see a register the kernel forgot
// to restore: its caller's values just go wrong later.)
extern "C" void globe_line_fpu(const kernels::LineSpan* l);
extern "C" uint32_t line_abi_call(const kernels::LineSpan* l);
extern "C" {
uint32_t g_abi_sp;
}
asm(R"(
    .text
    .align  2
    .type   line_abi_call, @function
line_abi_call:
    .option push
    .option norelax
    addi    sp, sp, -112
    sw      ra, 108(sp)
    .irp    i, 0,1,2,3,4,5,6,7,8,9,10,11
    sw      s\i, 104-4*\i(sp)
    fsw     fs\i, 56-4*\i(sp)
    .endr
    sw      gp, 8(sp)
    sw      tp, 4(sp)
    lui     t0, %hi(g_abi_sp)
    sw      sp, %lo(g_abi_sp)(t0)
    .irp    i, 0,1,2,3,4,5,6,7,8,9,10,11
    li      s\i, 0x5a5a0000+\i
    li      t0, 0x3e1e0000+\i
    fmv.w.x fs\i, t0
    .endr
    call    globe_line_fpu
    li      a0, 0
    .irp    i, 0,1,2,3,4,5,6,7,8,9,10,11
    li      t0, 0x5a5a0000+\i
    beq     t0, s\i, 1f
    li      t1, 1<<\i
    or      a0, a0, t1
1:
    li      t0, 0x3e1e0000+\i
    fmv.x.w t1, fs\i
    beq     t0, t1, 2f
    li      t1, 1<<(12+\i)
    or      a0, a0, t1
2:
    .endr
    lui     t0, %hi(g_abi_sp)
    lw      t1, %lo(g_abi_sp)(t0)
    beq     t1, sp, 3f
    li      t2, 1<<26
    or      a0, a0, t2
    mv      sp, t1
3:
    lw      t1, 8(sp)
    beq     t1, gp, 4f
    li      t2, 1<<24
    or      a0, a0, t2
    mv      gp, t1
4:
    lw      t1, 4(sp)
    beq     t1, tp, 5f
    li      t2, 1<<25
    or      a0, a0, t2
    mv      tp, t1
5:
    .irp    i, 0,1,2,3,4,5,6,7,8,9,10,11
    lw      s\i, 104-4*\i(sp)
    flw     fs\i, 56-4*\i(sp)
    .endr
    lw      ra, 108(sp)
    addi    sp, sp, 112
    ret
    .option pop
    .size   line_abi_call, .-line_abi_call
)");

namespace {

// Lines' pixels: random frames (stride past the width, either byte order), random lines as
// drawLine sets them up and beyond (columns and rows off every edge, slopes to +-1, widths to
// 8, any alpha), and now and then the values the assembly treats apart or that sit on its
// edges; the whole buffer and its guards compared, and the assembly's callee-saved registers.
int checkLine(int lines) {
    constexpr int G = 64;
    constexpr size_t kTotal = (size_t)1290 * 720 + 2 * G;
    std::vector<uint16_t> ref(kTotal), got(kTotal);
    for (size_t i = 0; i < kTotal; ++i) ref[i] = got[i] = (uint16_t)rnd();  // kept equal while all agree
    long bad = 0, pixels = 0, abiBad = 0;
    for (int k = 0; k < lines; ++k) {
        const bool big = (k % 1000) == 0;
        const int w = big ? 1280 : range(1, 300), h = big ? 720 : range(1, 200), stride = w + ((rnd() & 1) ? 0 : range(1, 9));
        const size_t total = (size_t)stride * h + 2 * G;
        kernels::LineSpan l;
        l.px = nullptr, l.stride = stride, l.w = w;
        // The whole frame's rows, or a band of them (as drawOverlay() draws), empty now and then.
        l.ylo = 0, l.yhi = h;
        if (rnd() & 1) {
            l.ylo = range(0, h), l.yhi = range(l.ylo, h);
            if ((rnd() & 7) == 0) l.yhi = l.ylo;
        }
        l.steep = (rnd() & 1) != 0;
        const int limI = l.steep ? h : w, limJ = l.steep ? w : h;
        const float x0 = frand(-20, limI + 20), x1 = x0 + frand(0, limI + 20);
        l.i0 = (int)std::ceil(x0 - 0.5f), l.i1 = (int)std::ceil(x1 - 0.5f);
        l.slope = (rnd() & 3) ? frand(-1, 1) : (float)range(-1, 1);
        l.y0 = frand(-12, limJ + 12);
        l.xoff = 0.5f - x0;
        const float width = (rnd() & 3) ? frand(0.6f, 3) : frand(0, 8);
        l.hw = 0.5f * width * std::sqrt(1 + l.slope * l.slope);
        l.alpha32 = ((rnd() & 3) ? frand(0.05f, 1) : frand(0, 1.5f)) * 32.0f;
        l.colour = (uint16_t)rnd();
        l.swap = (rnd() & 1) != 0;
        // alpha32 at the a = 0 and a = 32 bounds of an inside pixel (0.5, 31.5) and either side,
        // 0, -0, negative, tiny, huge, infinite, NaN; hw 0, -0, negative, NaN, -inf, tiny, exact
        // and wide; y0, xoff or slope NaN, infinite, huge or a zero. (Never hw +inf or huge: then
        // the C's loop over j would run through 2^32 rows.)
        if ((rnd() & 7) == 0) {
            static const float a[] = {-1.0f, -0.0f, 0.0f, 1e-30f, 0.49f, 0.5f, 0.50000006f, 31.499998f, 31.5f,
                                      32.0f, 47.0f, 1e30f, 3.4028235e38f, NAN, INFINITY, -INFINITY};
            l.alpha32 = a[rnd() % (sizeof a / sizeof a[0])];
        }
        if ((rnd() & 7) == 0) {
            static const float hws[] = {0.0f, -0.0f, -1.0f, 1e-30f, 0.25f, 0.5f, 1.0f, 2.5f, 20.0f, 150.0f, NAN, -INFINITY};
            l.hw = hws[rnd() % (sizeof hws / sizeof hws[0])];
        }
        if ((rnd() & 15) == 0) {
            static const float v[] = {NAN, INFINITY, -INFINITY, 1e20f, -1e20f, 0.0f, -0.0f};
            const int which = (int)(rnd() % 3);
            float& f = which == 0 ? l.y0 : which == 1 ? l.xoff : l.slope;
            f = v[rnd() % (sizeof v / sizeof v[0])];
        } else if ((rnd() & 15) == 0) {
            // A slope so steep that one column (xi = i + xoff = 0 exactly) is at y0 and those
            // either side are past +-2^31, where floor saturates: j1 - j0 wraps round there.
            static const float s[] = {3e9f, -3e9f, 1e10f, -1e10f, 1e30f, -1e30f};
            l.slope = s[rnd() % (sizeof s / sizeof s[0])];
            l.xoff = -(float)range(l.i0 - 2, l.i0 + 40);
        }
        l.px = ref.data() + G;
        kernels::lineSpanC(l);
        l.px = got.data() + G;
        const uint32_t abi = line_abi_call(&l);  // lineSpan's assembly (usePie), watched
        if (abi) {
            if (abiBad < 10) printf("ABI: line %d changed callee-saved registers (mask %08x)\n", k, abi);
            ++abiBad;
        }
        if (std::isfinite(l.hw) && l.hw >= 0) pixels += std::max(0, l.i1 - l.i0) * (int)(2 * l.hw + 2);
        if (memcmp(ref.data(), got.data(), total * 2) != 0) {
            if (bad < 10) {
                size_t i = 0;
                while (ref[i] == got[i]) ++i;
                printf("MISMATCH line %d (%dx%d steep %d swap %d): first at %ld (C %04x asm %04x)\n", k, w, h, l.steep,
                       l.swap, (long)i - G, ref[i], got[i]);
            }
            ++bad;
            got = ref;
        }
    }
    printf("line: %d lines, about %ld pixels covered: %ld differ, %ld left a callee-saved register changed\n", lines,
           pixels, bad, abiBad);
    return bad == 0 && abiBad == 0 ? 0 : 1;
}

// The known answer (test/test_globe/shade_kat.h): the P4's C and its assembly against the hash
// test_globe expects of the host's C.
int checkKat() {
    static shade_kat::Span sp[shade_kat::kSpans];
    shade_kat::spans(sp);
    uint32_t hc = 2166136261u, ha = hc;
    for (const shade_kat::Span& s : sp) {
        int16_t r[400], g[400], b[400];
        kernels::shadeSpanC(s.p, s.u0, s.du, s.n, r, g, b);
        hc = shade_kat::hash(r, g, b, s.n, hc);
        kernels::usePie = true;
        kernels::shadeSpan(s.p, s.u0, s.du, s.n, r, g, b);
        ha = shade_kat::hash(r, g, b, s.n, ha);
    }
    printf("kat: C %08x, assembly %08x, expected %08x\n", hc, ha, shade_kat::kExpected);
    // With the synthetic texture: both levels, everything on.
    const std::vector<uint8_t> tex = synth_earth::make(1);
    uint32_t tc = 2166136261u, ta = tc;
    for (int level = 0; level < 2; ++level)
        for (const shade_kat::Span& s : sp) {
            kernels::ShadeParams p = s.p;
            if (!kernels::texLevel(tex.data(), level, p.tex)) return printf("texLevel failed\n"), 2;
            shade_kat::texLook(p.tex);
            int16_t r[400], g[400], b[400];
            kernels::TexRay x[400];
            kernels::shadeSpanC(p, s.u0, s.du, s.n, r, g, b, x);
            tc = shade_kat::hashRays(x, s.n, shade_kat::hash(r, g, b, s.n, tc));
            kernels::shadeSpan(p, s.u0, s.du, s.n, r, g, b, x);
            ta = shade_kat::hashRays(x, s.n, shade_kat::hash(r, g, b, s.n, ta));
        }
    printf("kat textured: C %08x, assembly %08x, expected %08x\n", tc, ta, shade_kat::kExpectedTex);
    // With the clouds over it: both levels, without and with the shadows.
    const std::vector<uint8_t> clouds = synth_clouds::make(1);
    uint32_t cc = 2166136261u, ca = cc;
    for (int shadows = 0; shadows < 2; ++shadows)
        for (int level = 0; level < 2; ++level)
            for (const shade_kat::Span& s : sp) {
                kernels::ShadeParams p = s.p;
                if (!kernels::texLevel(tex.data(), level, p.tex)) return printf("texLevel failed\n"), 2;
                shade_kat::texLook(p.tex);
                if (!shade_kat::cloudsLook(p, clouds.data(), level, shadows != 0)) return printf("cloudLevel failed\n"), 2;
                int16_t r[400], g[400], b[400];
                kernels::TexRay x[400];
                kernels::shadeSpanC(p, s.u0, s.du, s.n, r, g, b, x);
                cc = shade_kat::hashRays(x, s.n, shade_kat::hash(r, g, b, s.n, cc));
                kernels::shadeSpan(p, s.u0, s.du, s.n, r, g, b, x);
                ca = shade_kat::hashRays(x, s.n, shade_kat::hash(r, g, b, s.n, ca));
            }
    printf("kat clouds: C %08x, assembly %08x, expected %08x\n", cc, ca, shade_kat::kExpectedClouds);
    return hc == shade_kat::kExpected && ha == shade_kat::kExpected && tc == shade_kat::kExpectedTex &&
                   ta == shade_kat::kExpectedTex && cc == shade_kat::kExpectedClouds && ca == shade_kat::kExpectedClouds
               ? 0
               : 1;
}

// --- The Earth texture --------------------------------------------------------------------------
std::vector<uint8_t> readFile(const char* path) {
    std::vector<uint8_t> b;
    FILE* f = path ? fopen(path, "rb") : nullptr;
    if (!f) return b;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
    fclose(f);
    return b;
}

// The look globe.cpp gives the shading (earthLevel), or (odd) anything near it.
void texLook(kernels::TexParams& tp, uint32_t flags, bool odd) {
    tp.flags = flags;
    tp.reliefGain = 1, tp.darkest = 0.25f;
    tp.nightMul = {0.045f, 0.050f, 0.060f}, tp.lightColour = {1.0f, 0.82f, 0.55f}, tp.lightGain = 0.9f;
    tp.glintColour = {0.42f, 0.40f, 0.35f}, tp.glintMin = 0.6f;
    if (odd) {
        tp.reliefGain = frand(-3, 6), tp.darkest = frand(-1, 1);
        tp.nightMul = {frand(-1, 2), frand(-1, 2), frand(-1, 2)};
        tp.lightColour = {frand(-2, 3), frand(-2, 3), frand(-2, 3)}, tp.lightGain = frand(-2, 4);
        tp.glintColour = {frand(-2, 3), frand(-2, 3), frand(-2, 3)}, tp.glintMin = frand(-1.5f, 1);
        tp.haze = frand(-1, 2), tp.limbDark = frand(-1, 2);
        tp.nightOcean = {frand(-1, 2), frand(-1, 2), frand(-1, 2)};
        tp.nightLand = {frand(-1, 2), frand(-1, 2), frand(-1, 2)};
        tp.rimNight = frand(-1, 2), tp.glowNight = frand(-1, 2), tp.footLift = frand(-1, 2);
        tp.lightsLin = frand(-1, 2);
    }
}

// The clouds as globe.cpp sets them up (earthLevel), or (odd) anything near: map on the texture's
// level (the far level 1 with level 0, past a random edge or never), shadows or not.
void cloudLook(kernels::ShadeParams& p, const uint8_t* map, int level, bool shadows, bool odd) {
    kernels::TexParams& tp = p.tex;
    const uint8_t *c0 = nullptr, *c1 = nullptr;
    int n0 = 0, n1 = 0;
    int32_t fb0 = 0, fb1 = 0;
    if (!kernels::cloudLevel(map, 0, c0, n0, fb0) || !kernels::cloudLevel(map, 1, c1, n1, fb1)) return;
    tp.cloud = level ? c1 : c0;
    tp.cloudFaceBytes = level ? fb1 : fb0;
    tp.cloudRowBytes = (level ? n1 : n0) + 2;
    tp.cloudFar = nullptr;
    if (!level && (rnd() & 7)) tp.cloudFar = c1, tp.cloudFarFaceBytes = fb1, tp.cloudFarRowBytes = n1 + 2;
    const int fk = (int)(rnd() & 3);  // the far rays: a few, many, none, any
    tp.cloudFarK = fk == 0 ? 0.05f : fk == 1 ? frand(0, 0.01f) : fk == 2 ? INFINITY : frand(-1, 100);
    tp.cloudTab = kernels::cloudTable();
    tp.cloudGain = (rnd() & 1) ? 1.0f : frand(0.3f, 1.0f);
    tp.flags |= kernels::kTexClouds | (shadows ? kernels::kTexShadows : 0u);
    if (odd) {
        tp.cloudGain = frand(-0.5f, 1.5f), tp.cloudLift = frand(-0.3f, 0.3f);
        tp.cloudDiffuseMin = frand(-1, 2), tp.cloudDiffuseMax = frand(-1, 3), tp.cloudDiffuseSd = frand(0.05f, 2);
        tp.cloudSunsetW = frand(-3, 12);
        tp.cloudDay = {frand(-1, 2), frand(-1, 2), frand(-1, 2)};
        tp.cloudSunset = {frand(-1, 2), frand(-1, 2), frand(-1, 2)};
        tp.cloudNight = {frand(-1, 2), frand(-1, 2), frand(-1, 2)};
        tp.cloudLightsThrough = frand(-1, 2);
        tp.cloudHeight = frand(-0.01f, 0.05f), tp.cloudShadowMax = frand(-0.01f, 0.05f);
        tp.cloudShadow = frand(-1, 2), tp.cloudEmboss = frand(-6, 6);
    }
    // The clouds' light by the Sun's height, for this look (made afresh whenever it changes).
    static kernels::CloudLight light;
    kernels::cloudLight(p, light);
    tp.cloudLight = &light;
}

int checkShadeTex(int spans, const char* earthPath, const char* cloudsPath) {
    std::vector<std::vector<uint8_t>> tex = {synth_earth::make(1), synth_earth::make(2), synth_earth::make(3, true),
                                             synth_earth::make(4, true)};
    std::vector<uint8_t> real = readFile(earthPath);
    if (earthPath && real.empty()) return printf("can't read %s\n", earthPath), 2;
    if (!real.empty()) tex.push_back(std::move(real));
    // The clouds: synth_clouds.h's (plausible and wild) on the synthetic textures, the real map
    // (CLOUDS_BIN) on the real texture; none a quarter of the time.
    const std::vector<uint8_t> synthC[2] = {synth_clouds::make(1), synth_clouds::make(2, true)};
    const std::vector<uint8_t> realC = readFile(cloudsPath);
    if (cloudsPath && realC.empty()) return printf("can't read %s\n", cloudsPath), 2;
    long withClouds = 0, withShadows = 0;
    constexpr int kMax = 1280 / 2 + 2, G = 8;
    static int16_t ref[3][kMax + 2 * G], got[3][kMax + 2 * G];
    static kernels::TexRay refX[kMax + 2 * G], gotX[kMax + 2 * G];
    long rays = 0, bad = 0, badSpans = 0, earth = 0, withRays = 0;
    long perTex[8] = {};
    for (int sp = 0; sp < spans; ++sp) {
        float u0, du;
        int n;
        const bool odd = sp % 5 == 4;
        kernels::ShadeParams p = randomParams(odd, u0, du, n);
        // The real file most of the time when there is one: it is what the device draws.
        const int t = tex.size() > 4 && (rnd() & 1) ? 4 : (int)(rnd() % 4);
        const int level = (int)(rnd() & 1);
        if (!kernels::texLevel(tex[t].data(), level, p.tex)) return printf("texLevel failed\n"), 2;
        texLook(p.tex, rnd() & 7, odd);
        if ((rnd() & 3) == 0) p.tex.flags = 7;
        const uint8_t* cm = t == 4 ? (realC.empty() ? nullptr : realC.data()) : synthC[rnd() & 1].data();
        if (cm && (rnd() & 3)) {
            const bool shadows = (rnd() & 1) != 0;
            cloudLook(p, cm, level, shadows, odd);
            withClouds += p.tex.cloud != nullptr;
            withShadows += p.tex.cloud != nullptr && shadows;
        }
        ++perTex[t];
        const int off = range(0, 3);
        for (int c = 0; c < 3; ++c)
            for (int i = 0; i < kMax + 2 * G; ++i) ref[c][i] = got[c][i] = (int16_t)rnd();
        for (int i = 0; i < kMax + 2 * G; ++i) {
            const uint32_t a = rnd(), b = rnd();
            memcpy(&refX[i], &a, 4), memcpy(reinterpret_cast<uint8_t*>(&refX[i]) + 4, &b, 4);
            gotX[i] = refX[i];
        }
        // Half the spans want each ray's TexRay (the texture's per-pixel detail).
        const bool wantRays = (rnd() & 1) != 0;
        withRays += wantRays;
        kernels::usePie = false;
        kernels::shadeSpan(p, u0, du, n, ref[0] + G + off, ref[1] + G + off, ref[2] + G + off,
                           wantRays ? refX + G + off : nullptr);
        kernels::usePie = true;
        kernels::shadeSpan(p, u0, du, n, got[0] + G + off, got[1] + G + off, got[2] + G + off,
                           wantRays ? gotX + G + off : nullptr);
        rays += n;
        long d = 0;
        for (int c = 0; c < 3; ++c)
            for (int i = 0; i < kMax + 2 * G; ++i) d += ref[c][i] != got[c][i];
        for (int i = 0; i < kMax + 2 * G; ++i) d += memcmp(&refX[i], &gotX[i], sizeof(kernels::TexRay)) != 0;
        for (int i = 0; i < n; ++i) earth += ref[0][G + off + i] != (int16_t)(int)std::fmin(p.space.r * 64, 31 * 64);
        if (d) {
            if (badSpans < 10) {
                int first = -1;
                for (int i = 0; i < kMax + 2 * G && first < 0; ++i)
                    for (int c = 0; c < 3; ++c)
                        if (ref[c][i] != got[c][i]) first = i - G - off;
                printf("MISMATCH span %d tex %d flags %u n=%d: %ld values, first at ray %d (C %d %d %d, asm %d %d %d)\n",
                       sp, t, p.tex.flags, n, d, first, ref[0][G + off + first], ref[1][G + off + first],
                       ref[2][G + off + first], got[0][G + off + first], got[1][G + off + first],
                       got[2][G + off + first]);
            }
            ++badSpans, bad += d;
        }
    }
    printf("shadetex: %d spans (textures %ld %ld %ld %ld %ld; %ld with TexRay; %ld with clouds, %ld of them with shadows), "
           "%ld rays (%ld not plain space): %ld spans, %ld values differ\n",
           spans, perTex[0], perTex[1], perTex[2], perTex[3], perTex[4], withRays, withClouds, withShadows, rays, earth,
           badSpans, bad);
    return badSpans == 0 ? 0 : 1;
}

// --- The texture's per-pixel detail -------------------------------------------------------------
// A block's place and green from four corners, as globe.cpp's earthDetail sets them up.
void detailCoef(int TL, int TR, int BL, int BR, bool exact, int32_t& v, int32_t& vk, int32_t& vr, int32_t& vkr) {
    const int32_t X = BR - BL - TR + TL;
    const int32_t s0 = 64 * TL + 8 * (TR - TL) + 8 * (BL - TL) + X, sr = 16 * (BL - TL) + 2 * X;
    const int32_t k0 = 16 * (TR - TL) + 2 * X, kr = 4 * X;
    if (!exact)
        v = (s0 + 32) >> 6, vr = (sr + 32) >> 6, vk = (k0 + 32) >> 6, vkr = (kr + 32) >> 6;
    else
        v = 16 * s0, vr = 16 * sr, vk = 16 * k0, vkr = 16 * kr;
}

int checkDetail(int cases, const char* earthPath) {
    std::vector<std::vector<uint8_t>> tex = {synth_earth::make(1), synth_earth::make(2), synth_earth::make(3, true)};
    std::vector<uint8_t> real = readFile(earthPath);
    if (earthPath && real.empty()) return printf("can't read %s\n", earthPath), 2;
    if (!real.empty()) tex.push_back(std::move(real));
    constexpr int kBlocks = 40, kColsN = 200, kStride = 4 * 64 + 24, kRows = 4, G = 64;
    static kernels::DetailBlock blk[kBlocks];
    static int32_t cols[3 * 4 * kColsN + 16];
    static std::vector<uint16_t> ref((size_t)kStride * kRows + 2 * G), got(ref.size());
    long calls = 0, blocks = 0, pixels = 0, bad = 0, clamped = 0;
    for (int cs = 0; cs < cases; ++cs) {
        const int t = tex.size() > 3 && (rnd() & 1) ? 3 : (int)(rnd() % 3);
        kernels::TexParams tp;
        if (!kernels::texLevel(tex[t].data(), (int)(rnd() & 1), tp)) return printf("texLevel failed\n"), 2;
        const int N = tp.n;
        kernels::DetailArgs a;
        // The columns as blockRow4 leaves them (channel, row, column) or as a pixel row's (channel,
        // column; one row).
        const bool rows4 = (rnd() & 1) != 0;
        a.chanStride = rows4 ? 4 * kColsN : kColsN;
        a.rowStride = rows4 ? kColsN : 0;
        a.r0 = range(0, 3);
        a.rows = rows4 ? range(1, 4 - a.r0) : 1;
        const int mode = rnd() % 4;  // the columns: 0 the renderer's, 1 any int16 lerped, 2 wide, 3 extremes
        for (int i = 0; i < 3 * 4 * kColsN; ++i) {
            const int c = i / a.chanStride % 3, mx = c == 1 ? 63 : 31;
            cols[i] = mode == 0 ? range(0, mx * 64) * 256 + range(-64, 64)
                      : mode == 1 ? (int32_t)(int16_t)rnd() * 256 + range(-32768, 32767)
                      : mode == 2 ? range(-(1 << 24), 1 << 24)
                                  : ((rnd() & 1) ? (mx + 1) * 16384 - range(0, 3) : range(-3, 3));
        }
        a.cols = cols + range(0, 3);
        a.rowBytes = tp.rowBytes;
        a.stride = kStride - range(0, 16);
        a.swap = (int32_t)(rnd() & 1);
        static const uint8_t bay[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
        for (int r = 0; r < 4; ++r)
            for (int k = 0; k < 4; ++k) a.th[r][k] = (rnd() & 3) ? (bay[r][k] << 10) + 8 : range(0, 1 << 22);
        for (size_t i = 0; i < ref.size(); ++i) ref[i] = got[i] = (uint16_t)rnd();
        uint16_t* const base = reinterpret_cast<uint16_t*>(((uintptr_t)(ref.data() + G) + 3) & ~(uintptr_t)3);
        const size_t baseOff = base - ref.data();
        a.n = (rnd() & 7) ? range(1, kBlocks) : range(0, 2);
        for (int b = 0; b < a.n; ++b) {
            kernels::DetailBlock& d = blk[b];
            const int f = range(0, 5);
            d.face = tp.level + (size_t)f * tp.faceBytes;
            d.px = base + 4 * range(0, (kStride - 16) / 4 - 1) + (rnd() & 1);  // any 2-byte alignment
            d.col = range(0, kColsN - 2);
            d.m = (rnd() & 3) ? range(0, 255) : (rnd() & 1) ? 255 : 0;
            // The corners: on the face (centres at 16 .. 32 N + 16, kept 8 inside for the rounding),
            // near each other or anywhere on it.
            const int lo = 24, hi = 32 * N + 8;
            int iu[4], iv[4], g[4];
            const int spread = (rnd() & 1) ? range(0, 200) : hi - lo;
            const int cu = range(lo, hi), cv = range(lo, hi);
            for (int k = 0; k < 4; ++k) {
                iu[k] = std::min(hi, std::max(lo, cu + range(-spread, spread)));
                iv[k] = std::min(hi, std::max(lo, cv + range(-spread, spread)));
                g[k] = (rnd() & 7) ? range(0, 2016) : (rnd() & 1) ? 2016 : 0;
            }
            detailCoef(iu[0], iu[1], iu[2], iu[3], false, d.iu, d.iuK, d.iuR, d.iuKR);
            detailCoef(iv[0], iv[1], iv[2], iv[3], false, d.iv, d.ivK, d.ivR, d.ivKR);
            detailCoef(g[0] * 1024, g[1] * 1024, g[2] * 1024, g[3] * 1024, false, d.y, d.yK, d.yR, d.yKR);
            if (rnd() & 1) detailCoef(g[0], g[1], g[2], g[3], true, d.y, d.yK, d.yR, d.yKR);  // globe.cpp's way
        }
        a.blocks = blk;
        // The reference into ref, the assembly into got (the same places: got's pointers moved over).
        kernels::DetailArgs ag = a;
        static kernels::DetailBlock blkG[kBlocks];
        for (int b = 0; b < a.n; ++b) blkG[b] = blk[b], blkG[b].px = got.data() + (blk[b].px - ref.data());
        ag.blocks = blkG;
        kernels::detailBlocksC(a);
        kernels::usePie = true;
        kernels::detailBlocks(ag);
        ++calls;
        blocks += a.n;
        pixels += 4L * a.rows * a.n;
        // How many pixels came out at a channel's end (the clamp's path), for the record.
        for (int b = 0; b < a.n; ++b)
            for (int r = a.r0; r < a.r0 + a.rows; ++r)
                for (int k = 0; k < 4; ++k) {
                    const uint16_t v = blk[b].px[(size_t)r * a.stride + k];
                    clamped += v == 0 || v == 0xFFFF;
                }
        if (ref != got) {
            if (bad < 10) {
                size_t i = 0;
                while (ref[i] == got[i]) ++i;
                printf("MISMATCH detail case %d tex %d n %d rows4 %d r0 %d rows %d mode %d swap %d: first at %ld (C %04x asm %04x)\n",
                       cs, t, a.n, rows4, a.r0, a.rows, mode, a.swap, (long)i - (long)baseOff, ref[i], got[i]);
            }
            ++bad;
        }
    }
    printf("detail: %ld calls, %ld blocks, %ld pixels (%ld black or white): %ld differ\n", calls, blocks, pixels, clamped,
           bad);
    return bad == 0 ? 0 : 1;
}

// --- Whole frames -----------------------------------------------------------------------------
const char* kIss =
    "ISS (ZARYA),1998-067A,2026-11-27T03:17:57.838272,15.49629659,.00073816,51.6313,213.6849,69.8495,290.3287,0,U,"
    "25544,999,59701,.1195567E-3,.6288E-4,0";

struct FrameCase {
    const char* name;
    ViewMode mode;
    float zoom, yaw, pitch;
    int step;        // Style::shadeStep (0 = by the disc's size)
    double dtHours;  // from the base time
    int w, h, stride, pixOff;
    bool swap, bands;
    int turn = 0;  // Frame::turn: 1 the Tab5's pages (720 x 1280, the screen turned)
    const uint8_t* earth = nullptr;  // Style::earth
    float detailPx = -1;             // Style::earthDetailPx (-1 its default)
    const uint8_t* clouds = nullptr; // Style::clouds
    bool shadows = false;            // Style::cloudShadows
};

std::vector<uint16_t> renderOnce(const Scene& sc, const FrameCase& fc, bool pie, uint32_t* hashOut) {
    std::vector<uint16_t> buf((size_t)fc.stride * fc.h + 24, 0x5a5a);
    uint16_t* base = reinterpret_cast<uint16_t*>(((uintptr_t)buf.data() + 2 + 15) / 16 * 16);  // as the Tab5's
    Frame f{base + fc.pixOff, fc.w, fc.h, fc.stride, fc.swap, fc.turn};
    View v;
    v.mode = fc.mode, v.zoom = fc.zoom, v.yawDeg = fc.yaw, v.pitchDeg = fc.pitch;
    Style st;
    st.shadeStep = fc.step;
    st.earth = fc.earth;
    if (fc.detailPx >= 0) st.earthDetailPx = fc.detailPx;
    st.clouds = fc.clouds;
    st.cloudShadows = fc.shadows;
    kernels::usePie = pie;
    if (fc.bands) {
        // As the Tab5 draws it: 48-row bands, each core its own scratch (from a heap that gives
        // 4-byte alignment), each band's overlay from the list right after its Earth.
        static std::vector<uint8_t> mem(2 * sizeof(EarthScratch) + 64);
        static OverlayList list;
        EarthScratch* s0 = reinterpret_cast<EarthScratch*>(((uintptr_t)mem.data() + 15) / 16 * 16 + 4);
        EarthScratch* s1 = reinterpret_cast<EarthScratch*>((uintptr_t)s0 + sizeof(EarthScratch) + 8);
        const bool ok = buildOverlay(sc, v, f, list, nullptr, &st);
        for (int y = 0, i = 0; y < fc.h; y += 48, ++i) {
            renderEarth(sc, v, f, y, std::min(fc.h, y + 48), &st, i & 1 ? s1 : s0);
            if (ok) drawOverlay(list, f, y, std::min(fc.h, y + 48));
        }
        if (!ok) renderOverlay(sc, v, f, nullptr, &st);
    } else {
        render(sc, v, f, nullptr, &st);
    }
    kernels::usePie = true;
    // The frame, its stride's padding and a pixel either side (where nothing may be drawn).
    std::vector<uint16_t> out(f.pixels - 1, f.pixels + (size_t)fc.stride * fc.h + 1);
    uint32_t hsh = 2166136261u;
    for (uint16_t p : out) hsh = (hsh ^ p) * 16777619u;
    if (hashOut) *hashOut = hsh;
    return out;
}

std::unique_ptr<astro::Satellite> iss() { return astro::Satellite::fromCsv(kIss); }

int checkFrames(const char* earthPath, const char* cloudsPath) {
    auto sat = iss();
    if (!sat) return printf("no satellite\n"), 2;
    const double jd0 = astro::jdFromUnix(1795795470.0);
    static const std::vector<uint8_t> synth = synth_earth::make(1);
    static const std::vector<uint8_t> real = readFile(earthPath);
    if (earthPath && real.empty()) return printf("can't read %s\n", earthPath), 2;
    static const std::vector<uint8_t> synthC = synth_clouds::make(1);
    static const std::vector<uint8_t> realC = readFile(cloudsPath);
    if (cloudsPath && realC.empty()) return printf("can't read %s\n", cloudsPath), 2;
    std::vector<FrameCase> cases = {
        {"satellite 1280x720", ViewMode::Satellite, 1, 0, 0, 0, 0, 1280, 720, 1280, 0, true, true},
        {"satellite unswapped", ViewMode::Satellite, 1, 0, 0, 0, 0, 1280, 720, 1280, 0, false, false},
        {"satellite +6h", ViewMode::Satellite, 1, 0, 0, 0, 6, 1280, 720, 1280, 0, true, true},
        {"satellite +12h", ViewMode::Satellite, 1, 0, 0, 0, 12, 1280, 720, 1280, 0, true, true},
        {"satellite +18h panned", ViewMode::Satellite, 1, 35, -20, 0, 18, 1280, 720, 1280, 0, true, true},
        {"satellite zoom 3", ViewMode::Satellite, 3, 0, 0, 0, 3, 1280, 720, 1280, 0, true, true},
        {"satellite zoom 12", ViewMode::Satellite, 12, 0, 0, 0, 9, 1280, 720, 1280, 0, true, true},
        {"satellite S=2", ViewMode::Satellite, 1, 0, 0, 2, 0, 1280, 720, 1280, 0, true, true},
        {"satellite S=2 +12h", ViewMode::Satellite, 2, 10, 5, 2, 12, 1280, 720, 1280, 0, false, true},
        {"chase", ViewMode::Chase, 1, 0, 0, 0, 0, 1280, 720, 1280, 0, true, true},
        {"chase +6h", ViewMode::Chase, 1, 60, 10, 0, 6, 1280, 720, 1280, 0, true, true},
        {"chase +12h zoom 4", ViewMode::Chase, 4, -90, 30, 0, 12, 1280, 720, 1280, 0, true, true},
        {"chase S=2", ViewMode::Chase, 1, 0, 0, 2, 0, 1280, 720, 1280, 0, true, false},
        {"odd 1279x719 stride 1290", ViewMode::Satellite, 1, 0, 0, 0, 0, 1279, 719, 1290, 0, true, true},
        {"odd 1001x563 S=2 unswapped", ViewMode::Satellite, 1, 0, 0, 2, 4, 1001, 563, 1001, 1, false, false},
        {"frame at +2 bytes", ViewMode::Satellite, 1, 0, 0, 0, 0, 1280, 720, 1280, 1, true, true},
        {"frame at +8 bytes", ViewMode::Chase, 1, 0, 0, 0, 0, 1280, 720, 1280, 4, true, true},
        {"frame at +4 bytes S=2", ViewMode::Satellite, 1, 0, 0, 2, 0, 1280, 720, 1280, 2, true, true},
        {"small 320x240", ViewMode::Satellite, 1, 0, 0, 0, 0, 320, 240, 320, 0, true, false},
        // The Tab5's pages: portrait, the screen turned, native byte order.
        {"page satellite", ViewMode::Satellite, 1, 0, 0, 0, 0, 720, 1280, 720, 0, false, true, 1},
        {"page satellite +9h", ViewMode::Satellite, 1, 20, -10, 0, 9, 720, 1280, 720, 0, false, true, 1},
        {"page chase", ViewMode::Chase, 1, 0, 0, 0, 0, 720, 1280, 720, 0, false, true, 1},
        {"page chase +6h", ViewMode::Chase, 1, 60, 10, 0, 6, 720, 1280, 720, 0, false, true, 3},
        {"page chase whole", ViewMode::Chase, 2, -30, 20, 0, 15, 720, 1280, 720, 0, false, false, 1},
        {"page zoom 3 (S=2)", ViewMode::Satellite, 3, 0, 0, 0, 3, 720, 1280, 720, 0, false, true, 1},
        {"page swapped +8 bytes", ViewMode::Chase, 1, 0, 0, 0, 0, 720, 1280, 720, 4, true, true, 1},
        {"page 704 wide", ViewMode::Satellite, 1, 0, 0, 4, 2, 704, 1240, 712, 2, false, true, 1},
    };
    // The same frames with the Earth texture: the synthetic one, and the real one when given (every
    // other case, both views, both levels: zoom 3 and 12 draw level 1).
    const size_t plain = cases.size();
    for (size_t i = 0; i < plain; ++i) {
        FrameCase fc = cases[i];
        fc.earth = synth.data();
        cases.push_back(fc);
    }
    if (!real.empty())
        for (size_t i = 0; i < plain; i += 2) {
            FrameCase fc = cases[i];
            fc.earth = real.data();
            cases.push_back(fc);
        }
    // The texture's per-pixel detail everywhere it can go (Style::earthDetailPx far past any
    // texel), in the pages (blockRow4's columns) and in wide frames (a pixel row's), and none.
    const std::vector<FrameCase> detail = {
        {"page chase, detail everywhere", ViewMode::Chase, 1, 0, 0, 0, 0, 720, 1280, 720, 0, false, true, 1, nullptr, 1000},
        {"page satellite, detail everywhere", ViewMode::Satellite, 1, 15, 5, 0, 2, 720, 1280, 720, 0, false, true, 1, nullptr, 1000},
        {"page swapped, detail everywhere", ViewMode::Chase, 2, 40, -10, 0, 7, 720, 1280, 720, 4, true, true, 3, nullptr, 1000},
        {"satellite 1280, detail everywhere", ViewMode::Satellite, 1, 0, 0, 0, 1, 1280, 720, 1280, 0, true, true, 0, nullptr, 1000},
        {"chase 1279 odd, detail everywhere", ViewMode::Chase, 1, -20, 0, 0, 5, 1279, 719, 1290, 1, false, false, 0, nullptr, 1000},
        {"page satellite, detail 8 px", ViewMode::Satellite, 1, 0, 0, 0, 0, 720, 1280, 720, 0, false, true, 1, nullptr, 8},
        {"page chase, no detail", ViewMode::Chase, 1, 0, 0, 0, 0, 720, 1280, 720, 0, false, true, 1, nullptr, 0},
    };
    for (FrameCase fc : detail) {
        fc.earth = synth.data();
        cases.push_back(fc);
        if (!real.empty()) {
            fc.earth = real.data();
            cases.push_back(fc);
        }
    }
    // The clouds (after every frame without them, whose hashes are as they were before the clouds):
    // synth_clouds.h's over the synthetic texture, the real map over the real one when both are
    // given; every other plain case, both views and levels (zoom 3 and 12 on level 1, the far rays on
    // level 1 with level 0), the detail's cases, without and with the shadows.
    const size_t before = cases.size();
    for (int shadows = 0; shadows < 2; ++shadows) {
        for (size_t i = shadows; i < plain; i += 2) {
            FrameCase fc = cases[i];
            fc.earth = synth.data(), fc.clouds = synthC.data(), fc.shadows = shadows != 0;
            cases.push_back(fc);
            if (!real.empty() && !realC.empty()) {
                fc.earth = real.data(), fc.clouds = realC.data();
                cases.push_back(fc);
            }
        }
        for (FrameCase fc : detail) {
            fc.earth = synth.data(), fc.clouds = synthC.data(), fc.shadows = shadows != 0;
            cases.push_back(fc);
            if (!real.empty() && !realC.empty()) {
                fc.earth = real.data(), fc.clouds = realC.data();
                cases.push_back(fc);
            }
        }
    }
    printf("frames: %zu without clouds, %zu with\n", before, cases.size() - before);
    int bad = 0, frames = 0;
    long pixels = 0;
    for (const FrameCase& fc : cases) {
        Scene sc;
        buildScene(*sat, astro::Observer{55.8642, -4.2518, 40}, jd0 + fc.dtHours / 24.0, sc);
        uint32_t hc = 0, hp = 0;
        const std::vector<uint16_t> c = renderOnce(sc, fc, false, &hc);
        const std::vector<uint16_t> p = renderOnce(sc, fc, true, &hp);
        long diff = 0;
        for (size_t i = 0; i < c.size(); ++i) diff += c[i] != p[i];
        ++frames;
        pixels += (long)fc.w * fc.h;
        printf("frame %-28s %-5s%-8s %4dx%-4d C %08x PIE %08x: %ld differ\n", fc.name,
               !fc.earth ? "flat" : fc.earth == synth.data() ? "synth" : "earth",
               !fc.clouds ? "" : fc.shadows ? "+shadow" : "+clouds", fc.w, fc.h, hc, hp, diff);
        if (diff) ++bad;
    }
    printf("frames: %d frames, %ld pixels: %d differ\n", frames, pixels, bad);
    return bad == 0 ? 0 : 1;
}

// --- Counting ---------------------------------------------------------------------------------
int bench(const char* what, int reps, bool pie) {
    kernels::usePie = pie;
    if (!strcmp(what, "expand4") || !strcmp(what, "expand2") || !strcmp(what, "lerp")) {
        // A full 1280-pixel row of the renderer's own values, in EarthScratch-like places.
        const int S = what[6] == '2' ? 2 : 4, blocks = kMaxW / S;
        static EarthScratch es;
        for (int c = 0; c < 3; ++c) {
            int32_t* col = c == 0 ? es.r : c == 1 ? es.g : es.b;
            fillColumns(col, blocks + 1, 0, c == 1 ? 63 : 31);
            int16_t* t = es.rows[0].r + c * EarthScratch::kCols;
            for (int i = 0; i < EarthScratch::kCols; ++i) t[i] = (int16_t)range(0, 4032);
        }
        alignas(16) static uint16_t row[kMaxW];
        const int32_t th[8] = {8, 8200, 2056, 10248, 8, 8200, 2056, 10248};
        volatile uint32_t sink = 0;
        for (int i = 0; i < reps; ++i) {
            if (what[0] == 'l') {
                lerpColumns(es.rows[0].r, es.rows[1].r, 96, 322, es.r);
                lerpColumns(es.rows[0].g, es.rows[1].g, 96, 322, es.g);
                lerpColumns(es.rows[0].b, es.rows[1].b, 96, 322, es.b);
            } else {
                expandRow565(es.r, es.g, es.b, S, 0, blocks, kMaxW, th, true, row);
            }
            sink += row[i & 1023] + (uint32_t)es.r[i & 255];
        }
        printf("%s x%d pie %d\n", what, reps, pie);
        return 0;
    }
    auto sat = iss();
    const double jd0 = astro::jdFromUnix(1795795470.0);
    Scene sc;
    buildScene(*sat, astro::Observer{55.8642, -4.2518, 40}, jd0, sc);
    // The Earth alone (as the Tab5's two cores draw it: 48-row bands), or with the overlay
    // (stars, lines, the satellite) as well: WHAT ends in "+". page-sat, page-chase: the Tab5's
    // page mode as GlobeScreen draws it - three 720 x 1280 pages in turn with their memory, the
    // overlay's list drawn into each band after its Earth, a frame 4 s of 60x on from the last.
    View v;
    if (!strncmp(what, "chase", 5) || !strcmp(what, "page-chase")) v.mode = ViewMode::Chase;
    Style st;
    if (!strncmp(what, "sat2", 4)) st.shadeStep = 2;
    static EarthScratch s0, s1;
    if (!strncmp(what, "page-", 5)) {
        static std::vector<uint16_t> pages(3 * 720 * 1280 + 32);
        uint16_t* p0 = reinterpret_cast<uint16_t*>(((uintptr_t)pages.data() + 63) & ~(uintptr_t)63);
        static PageMemory mems[3];
        static OverlayList list;
        for (int i = 0; i < reps; ++i) {
            buildScene(*sat, astro::Observer{55.8642, -4.2518, 40}, jd0 + i * 4.0 / 86400.0, sc);
            Frame f{p0 + (size_t)(i % 3) * 720 * 1280, 720, 1280, 720, false, 1};
            f.memory = &mems[i % 3];
            prepareMemory(mems[i % 3], f, &st);
            const bool ok = buildOverlay(sc, v, f, list, nullptr, &st);
            for (int y = 0, b = 0; y < 1280; y += 48, ++b) {
                renderEarth(sc, v, f, y, std::min(1280, y + 48), &st, b & 1 ? &s1 : &s0);
                if (ok) drawOverlay(list, f, y, std::min(1280, y + 48));
            }
            if (!ok) renderOverlay(sc, v, f, nullptr, &st);
        }
        printf("%s x%d pie %d\n", what, reps, pie);
        return 0;
    }
    alignas(16) static uint16_t px[1280 * 720];  // as the Tab5's frame
    const Frame f{px, 1280, 720, 1280, true};
    for (int i = 0; i < reps; ++i) {
        for (int y = 0, b = 0; y < 720; y += 48, ++b) renderEarth(sc, v, f, y, y + 48, &st, b & 1 ? &s1 : &s0);
        if (what[strlen(what) - 1] == '+') renderOverlay(sc, v, f, nullptr, &st);
    }
    printf("%s x%d pie %d\n", what, reps, pie);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const char* what = argc > 1 ? argv[1] : "rows";
    if (argc > 2 && strcmp(what, "bench")) g_seed = (uint32_t)strtoul(argv[2], nullptr, 0) | 1;
    if (!strcmp(what, "rows")) return checkRows(argc > 3 ? std::max(4, atoi(argv[3])) : 24);
    if (!strcmp(what, "lerp")) return checkLerp();
    if (!strcmp(what, "rows4")) return checkRows4(argc > 3 ? atoi(argv[3]) : 20000);
    if (!strcmp(what, "shade")) return checkShade(argc > 3 ? atoi(argv[3]) : 20000);
    if (!strcmp(what, "shadetex"))
        return checkShadeTex(argc > 3 ? atoi(argv[3]) : 20000, argc > 4 ? argv[4] : nullptr, argc > 5 ? argv[5] : nullptr);
    if (!strcmp(what, "fill")) return checkFill();
    if (!strcmp(what, "kat")) return checkKat();
    if (!strcmp(what, "detail")) return checkDetail(argc > 3 ? atoi(argv[3]) : 20000, argc > 4 ? argv[4] : nullptr);
    if (!strcmp(what, "line")) return checkLine(argc > 3 ? atoi(argv[3]) : 200000);
    if (!strcmp(what, "frames")) return checkFrames(argc > 2 ? argv[2] : nullptr, argc > 3 ? argv[3] : nullptr);
    if (!strcmp(what, "bench") && argc > 4) return bench(argv[2], atoi(argv[3]), atoi(argv[4]) != 0);
    printf("check rows|lerp|shade|shadetex|detail|fill|line|kat|frames [seed] | check bench WHAT REPS PIE\n");
    return 2;
}
