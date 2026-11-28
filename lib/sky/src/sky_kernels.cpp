// The sky dome's drawing kernels (sky_kernels.h): the C twins, the dispatch to the P4's assembly
// (sky_kernels_p4.S, with -DSKY_ASM), and DomeRenderer.
#include "sky_kernels.h"

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <type_traits>
#include <utility>

// The projection's sums are spelt out operation by operation, fused multiply-adds only where
// fma_() says so (as lib/globe's shading and lib/astro's fast maths do): then the assembly can
// repeat them exactly, and the host gets the same bits as the P4 whatever its compiler would
// otherwise contract. Integer code is unaffected.
#pragma GCC optimize("fp-contract=off")

namespace sky {

bool useAsm = true;

namespace kernels {

namespace {

// fmadd.s on the P4 (always_inline: the pragma above stops GCC inlining it on its own).
__attribute__((always_inline)) inline float fma_(float a, float b, float c) { return __builtin_fmaf(a, b, c); }

constexpr double kPi = 3.14159265358979323846;

// acos(z) / sqrt(1 - z^2) on [0, 1]: the Chebyshev interpolant of degree 6 (7 nodes), in powers
// of z, worked out in long double (within 2.9e-6 relative; float Horner 3.0e-6).
constexpr double kDomePoly[7] = {1.5707917009694148, -0.99954239901871986, 0.77772241673192236, -0.61605722174822769,
                                 0.41791561207751015, -0.19247486455731959, 0.041647167629444759};

// A disc of radius r: the half width of its row |dy| (dx^2 + dy^2 <= r^2 + r). Rows 2-4 used.
const int8_t kDiscHW[5][5] = {{0}, {1, 1}, {2, 2, 1}, {3, 3, 2, 1}, {4, 4, 4, 3, 2}};

inline void put(const Target& t, int x, int y, uint16_t c) {
    if ((unsigned)(x - t.x0) < (unsigned)(t.x1 - t.x0) && (unsigned)(y - t.y0) < (unsigned)(t.y1 - t.y0))
        t.base[(ptrdiff_t)x * t.xStride + (ptrdiff_t)y * t.yStride] = c;
}

inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline bool empty(const Target& t) { return t.x1 <= t.x0 || t.y1 <= t.y0; }
inline uint16_t swapped(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }
inline uint32_t pack(int x16, int y16) { return (uint32_t)(uint16_t)x16 | ((uint32_t)(uint16_t)y16 << 16); }

}  // namespace

// --- Projection ---------------------------------------------------------------------------------
ProjParams projParams(const Mat3f& mat, const Dome& d) {
    ProjParams p;
    const float east = d.eastLeft ? -1.0f : 1.0f;
    for (int i = 0; i < 3; ++i) {
        p.m[i] = east * (mat.m[i] * kUnitScale);
        p.m[3 + i] = -(mat.m[3 + i] * kUnitScale);
        p.m[6 + i] = mat.m[6 + i] * kUnitScale;
    }
    const double k = 16.0 * d.radius * (2.0 / kPi);
    for (int i = 0; i < 7; ++i) p.c[i] = static_cast<float>(kDomePoly[i] * k);
    p.cx16 = d.cx * 16.0f;
    p.cy16 = d.cy * 16.0f;
    return p;
}

void projectOne(const ProjParams& p, int16_t x, int16_t y, int16_t z, float& X, float& Y, float& up) {
    const float fx = x, fy = y, fz = z;
    float ez = p.m[6] * fx;
    float ex = p.m[0] * fx;
    float ey = p.m[3] * fx;
    ez = fma_(p.m[7], fy, ez);
    ex = fma_(p.m[1], fy, ex);
    ey = fma_(p.m[4], fy, ey);
    ez = fma_(p.m[8], fz, ez);
    ex = fma_(p.m[2], fz, ex);
    ey = fma_(p.m[5], fz, ey);
    float g = fma_(p.c[6], ez, p.c[5]);
    g = fma_(g, ez, p.c[4]);
    g = fma_(g, ez, p.c[3]);
    g = fma_(g, ez, p.c[2]);
    g = fma_(g, ez, p.c[1]);
    g = fma_(g, ez, p.c[0]);
    X = fma_(g, ex, p.cx16);
    Y = fma_(g, ey, p.cy16);
    up = ez;
}

int projectStarsC(const ProjParams& p, const StarRecord* s, int n, StarHit* out) {
    int k = 0;
    for (int i = 0; i < n; ++i) {
        float X, Y, up;
        projectOne(p, s[i].x, s[i].y, s[i].z, X, Y, up);
        if (up >= 0.0f) {
            out[k].x16 = (int16_t)(int32_t)X;
            out[k].y16 = (int16_t)(int32_t)Y;
            out[k].mag20 = s[i].mag20;
            out[k].bv50 = s[i].bv50;
            ++k;
        }
    }
    return k;
}

void projectPointsC(const ProjParams& p, const StarRecord* v, int n, uint32_t* xy) {
    for (int i = 0; i < n; ++i) {
        float X, Y, up;
        projectOne(p, v[i].x, v[i].y, v[i].z, X, Y, up);
        xy[i] = up >= 0.0f ? pack((int32_t)X, (int32_t)Y) : kHidden;
    }
}

// --- The disc -----------------------------------------------------------------------------------
void fillColumnsC(const Target& t, const Span* spans, uint16_t outside, uint16_t inside) {
    if (empty(t)) return;
    for (int x = t.x0; x < t.x1; ++x) {
        const Span s = spans[x - t.x0];
        const int lo = clampi(s.lo, t.y0, t.y1), end = clampi(s.end, lo, t.y1);
        uint16_t* col = t.base + (ptrdiff_t)x * t.xStride;
        for (int y = t.y0; y < t.y1; ++y) col[(ptrdiff_t)y * t.yStride] = (y >= lo && y < end) ? inside : outside;
    }
}

// --- Lines --------------------------------------------------------------------------------------
void drawSegmentsC(const Target& t, const Segment* s, int n, uint16_t colour) {
    if (empty(t)) return;
    for (int k = 0; k < n; ++k) {
        int X0 = s[k].x0, Y0 = s[k].y0, X1 = s[k].x1, Y1 = s[k].y1;
        int dx = X1 - X0, dy = Y1 - Y0;
        if (std::abs(dx) >= std::abs(dy)) {
            // Along x: one pixel per column, the end points' own and the centres' between.
            if (dx < 0) {
                std::swap(X0, X1), std::swap(Y0, Y1);
                dx = -dx, dy = -dy;
            }
            const int i0 = X0 >> 4, i1 = X1 >> 4;
            put(t, i0, Y0 >> 4, colour);
            if (i1 - i0 >= 2) {
                const int slope = dy * 65536 / dx;  // 1/16 px of y per 1/16 px of x, 16 bits of fraction
                const int j0 = Y0 >> 4;
                int acc = (Y0 & 15) * 65536 + ((i0 + 1) * 16 + 8 - X0) * slope;
                for (int i = i0 + 1; i < i1; ++i) {
                    put(t, i, j0 + (acc >> 20), colour);
                    acc += slope * 16;
                }
            }
            put(t, i1, Y1 >> 4, colour);
        } else {
            if (dy < 0) {
                std::swap(X0, X1), std::swap(Y0, Y1);
                dx = -dx, dy = -dy;
            }
            const int j0 = Y0 >> 4, j1 = Y1 >> 4;
            put(t, X0 >> 4, j0, colour);
            if (j1 - j0 >= 2) {
                const int slope = dx * 65536 / dy;
                const int i0 = X0 >> 4;
                int acc = (X0 & 15) * 65536 + ((j0 + 1) * 16 + 8 - Y0) * slope;
                for (int j = j0 + 1; j < j1; ++j) {
                    put(t, i0 + (acc >> 20), j, colour);
                    acc += slope * 16;
                }
            }
            put(t, X1 >> 4, j1, colour);
        }
    }
}

// --- Stars --------------------------------------------------------------------------------------
void plotStarsC(const Target& t, const StarHit* s, int n, const StarPaint& p) {
    if (empty(t)) return;
    for (int k = 0; k < n; ++k) {
        const int x = s[k].x16 >> 4, y = s[k].y16 >> 4;
        const uint16_t look = p.look[(uint8_t)(s[k].mag20 + 128)];
        const uint16_t col = p.colour[(uint8_t)(s[k].bv50 + 128)];
        const int style = look & 0xff;
        if (style == kPixel) {
            uint16_t c = blend565(p.bg, col, look >> 8);
            if (p.swap) c = swapped(c);
            put(t, x, y, c);
        } else if (style == kCross) {
            uint16_t e = blend565(p.bg, col, 16), c = col;
            if (p.swap) e = swapped(e), c = swapped(c);
            put(t, x, y - 1, e);
            put(t, x - 1, y, e);
            put(t, x, y, c);
            put(t, x + 1, y, e);
            put(t, x, y + 1, e);
        } else {
            const int r = style > 4 ? 4 : style;
            const uint16_t c = p.swap ? swapped(col) : col;
            for (int dy = -r; dy <= r; ++dy) {
                const int hw = kDiscHW[r][dy < 0 ? -dy : dy];
                for (int dx = -hw; dx <= hw; ++dx) put(t, x + dx, y + dy, c);
            }
        }
    }
}

// --- Dispatch -----------------------------------------------------------------------------------
#if defined(__riscv) && defined(SKY_ASM)
static_assert(offsetof(Target, base) == 0 && offsetof(Target, xStride) == 4 && offsetof(Target, yStride) == 8 &&
                  offsetof(Target, x0) == 12 && offsetof(Target, y0) == 16 && offsetof(Target, x1) == 20 &&
                  offsetof(Target, y1) == 24,
              "sky_kernels_p4.S's Target");
static_assert(offsetof(ProjParams, c) == 36 && offsetof(ProjParams, cx16) == 64 && offsetof(ProjParams, cy16) == 68,
              "sky_kernels_p4.S's ProjParams");
static_assert(offsetof(StarPaint, look) == 0 && offsetof(StarPaint, colour) == 4 && offsetof(StarPaint, bg) == 8 &&
                  offsetof(StarPaint, swap) == 10,
              "sky_kernels_p4.S's StarPaint");
static_assert(sizeof(StarHit) == 8 && sizeof(StarRecord) == 8 && sizeof(Segment) == 8 && sizeof(Span) == 4,
              "sky_kernels_p4.S's records");

extern "C" {
int sky_project_stars_p4(const ProjParams* p, const StarRecord* s, int n, StarHit* out);
void sky_project_points_p4(const ProjParams* p, const StarRecord* v, int n, uint32_t* xy);
void sky_fill_columns_p4(const Target* t, const Span* spans, uint32_t outside, uint32_t inside);
void sky_draw_segments_p4(const Target* t, const Segment* s, int n, uint32_t colour);
void sky_plot_stars_p4(const Target* t, const StarHit* s, int n, const StarPaint* p);
}

int projectStars(const ProjParams& p, const StarRecord* s, int n, StarHit* out) {
    return useAsm ? sky_project_stars_p4(&p, s, n, out) : projectStarsC(p, s, n, out);
}
void projectPoints(const ProjParams& p, const StarRecord* v, int n, uint32_t* xy) {
    if (useAsm) sky_project_points_p4(&p, v, n, xy);
    else projectPointsC(p, v, n, xy);
}
void fillColumns(const Target& t, const Span* spans, uint16_t outside, uint16_t inside) {
    if (useAsm && (t.yStride == 1 || t.yStride == -1)) sky_fill_columns_p4(&t, spans, outside, inside);
    else fillColumnsC(t, spans, outside, inside);
}
void drawSegments(const Target& t, const Segment* s, int n, uint16_t colour) {
    if (useAsm) sky_draw_segments_p4(&t, s, n, colour);
    else drawSegmentsC(t, s, n, colour);
}
void plotStars(const Target& t, const StarHit* s, int n, const StarPaint& p) {
    if (useAsm) sky_plot_stars_p4(&t, s, n, &p);
    else plotStarsC(t, s, n, p);
}
#else
int projectStars(const ProjParams& p, const StarRecord* s, int n, StarHit* out) { return projectStarsC(p, s, n, out); }
void projectPoints(const ProjParams& p, const StarRecord* v, int n, uint32_t* xy) { projectPointsC(p, v, n, xy); }
void fillColumns(const Target& t, const Span* spans, uint16_t outside, uint16_t inside) {
    fillColumnsC(t, spans, outside, inside);
}
void drawSegments(const Target& t, const Segment* s, int n, uint16_t colour) { drawSegmentsC(t, s, n, colour); }
void plotStars(const Target& t, const StarHit* s, int n, const StarPaint& p) { plotStarsC(t, s, n, p); }
#endif

}  // namespace kernels

// --- DomeRenderer -------------------------------------------------------------------------------
using kernels::Segment;
using kernels::StarHit;

namespace {
constexpr double kPiD = 3.14159265358979323846;
constexpr double kPieceRad = 4.0 * kPiD / 180.0;  // the lines' pieces: 4 degrees at most

int16_t toI16(double v) {
    const long r = std::lround(v);
    return (int16_t)(r < -32768 ? -32768 : (r > 32767 ? 32767 : r));
}
int16_t unit16(double v) { return toI16(v * 32767.0); }
// The same in float, for what is remade every frame a view moves (double is soft on the P4).
int16_t toI16f(float v) {
    const long r = std::lround(v);
    return (int16_t)(r < -32768 ? -32768 : (r > 32767 ? 32767 : r));
}
// floor and ceil to an int, inline (newlib's floorf and ceilf are calls); |v| well under 2^31.
inline int floorI(float v) {
    const int i = (int)v;
    return i - ((float)i > v);
}
inline int ceilI(float v) {
    const int i = (int)v;
    return i + ((float)i < v);
}

// A ring: a closed polygon of pieces about 6 pixels long (0.015 px off the circle at the
// horizon's radius), in 1/16 pixels.
int ringPieces(double r) { return std::max(24, (int)std::lround(2 * kPiD * r / 6.0)); }
void ringSegments(double cx, double cy, double r, Segment* out) {
    const int n = ringPieces(r);
    for (int i = 0; i < n; ++i) {
        const double a0 = 2 * kPiD * i / n, a1 = 2 * kPiD * ((i + 1) % n) / n;
        out[i] = {toI16((cx + r * std::cos(a0)) * 16), toI16((cy + r * std::sin(a0)) * 16), toI16((cx + r * std::cos(a1)) * 16),
                  toI16((cy + r * std::sin(a1)) * 16)};
    }
}

// The point where the great circle from a (above the horizon) to b (below) meets it, at radius
// r16 (1/16 px): a straight cut of the chord, close enough for a piece of 4 degrees or less.
uint32_t horizonPoint(const kernels::ProjParams& p, const StarRecord& a, const StarRecord& b, float r16) {
    const float ax = a.x, ay = a.y, az = a.z, bx = b.x, by = b.y, bz = b.z;
    const float ea[3] = {p.m[0] * ax + p.m[1] * ay + p.m[2] * az, p.m[3] * ax + p.m[4] * ay + p.m[5] * az,
                         p.m[6] * ax + p.m[7] * ay + p.m[8] * az};
    const float eb[3] = {p.m[0] * bx + p.m[1] * by + p.m[2] * bz, p.m[3] * bx + p.m[4] * by + p.m[5] * bz,
                         p.m[6] * bx + p.m[7] * by + p.m[8] * bz};
    const float d = ea[2] - eb[2];
    const float t = d > 0 ? ea[2] / d : 0.0f;
    const float hx = ea[0] + (eb[0] - ea[0]) * t, hy = ea[1] + (eb[1] - ea[1]) * t;
    const float h = std::sqrt(hx * hx + hy * hy);
    if (!(h > 1e-9f)) return kernels::kHidden;
    const float k = r16 / h;
    const float X = p.cx16 + hx * k, Y = p.cy16 + hy * k;
    if (!(X >= 0 && X < 32767 && Y >= 0 && Y < 32767)) return kernels::kHidden;
    return (uint32_t)(uint16_t)(int32_t)X | ((uint32_t)(uint16_t)(int32_t)Y << 16);
}
}  // namespace

// Room for n (and some to spare when it varies frame to frame, so it is seldom taken again).
template <class T>
bool DomeRenderer::grow(Buf<T>& b, int n, bool slack) {
    if (n <= b.cap) return true;
    drop(b);
    const int cap = slack ? n + n / 8 + 16 : (n > 0 ? n : 1);
    b.p = static_cast<T*>(alloc_(sizeof(T) * (size_t)cap));
    if (!b.p) return false;
    b.cap = cap;
    return true;
}

// Room for n, what is there kept (doubling).
template <class T>
bool DomeRenderer::growKeep(Buf<T>& b, int n) {
    if (n <= b.cap) return true;
    Buf<T> bigger;
    const int cap = std::max(n, 2 * b.cap + 64);
    bigger.p = static_cast<T*>(alloc_(sizeof(T) * (size_t)cap));
    if (!bigger.p) return false;
    bigger.cap = cap;
    if (b.p && b.cap > 0) std::memcpy(bigger.p, b.p, sizeof(T) * (size_t)b.cap);
    drop(b);
    b = bigger;
    return true;
}

template <class T>
void DomeRenderer::drop(Buf<T>& b) {
    if (b.p) release_(b.p);
    b.p = nullptr;
    b.cap = 0;
}

int DomeRenderer::bandOf(int v) const {
    const int b = (v - (columns_ ? x_ : y_)) >> kBandShift;
    return b < 0 ? 0 : (b >= bands_ ? bands_ - 1 : b);
}

// A stable counting sort into bands, each segment into every band its pixels reach.
void DomeRenderer::bucketSegments(const Segment* in, int n, Buf<Segment>& out, Buf<int>& start) {
    if (!grow(start, bands_ + 1)) {
        ok_ = false;
        return;
    }
    int* st = start.p;
    for (int b = 0; b <= bands_; ++b) st[b] = 0;
    const int o = columns_ ? ox_ : oy_;  // the view's coordinates to the screen's
    for (int i = 0; i < n; ++i) {
        const int a = ((columns_ ? in[i].x0 : in[i].y0) >> 4) + o, c = ((columns_ ? in[i].x1 : in[i].y1) >> 4) + o;
        const int b0 = bandOf(a < c ? a : c), b1 = bandOf(a < c ? c : a);
        for (int b = b0; b <= b1; ++b) ++st[b + 1];
    }
    for (int b = 0; b < bands_; ++b) st[b + 1] += st[b];
    if (!grow(out, st[bands_] + 1)) {
        ok_ = false;
        for (int b = 0; b <= bands_; ++b) st[b] = 0;
        return;
    }
    // st[b] walks forward as band b fills; afterwards it holds band b + 1's start.
    for (int i = 0; i < n; ++i) {
        const int a = ((columns_ ? in[i].x0 : in[i].y0) >> 4) + o, c = ((columns_ ? in[i].x1 : in[i].y1) >> 4) + o;
        const int b0 = bandOf(a < c ? a : c), b1 = bandOf(a < c ? c : a);
        for (int b = b0; b <= b1; ++b) out.p[st[b]++] = in[i];
    }
    for (int b = bands_; b > 0; --b) st[b] = st[b - 1];
    st[0] = 0;
}

DomeRenderer::DomeRenderer(const Dome& d, int x, int y, int w, int h, bool columnBands, AllocFn alloc, FreeFn release)
    : dome_(d), x_(x), y_(y), w_(w), h_(h), columns_(columnBands), alloc_(alloc ? alloc : std::malloc),
      release_(release ? release : std::free) {
    ok_ = w > 0 && h > 0;
    if (!ok_) return;
    bands_ = ((columns_ ? w : h) + (1 << kBandShift) - 1) >> kBandShift;

    // The lines' points: each segment's great circle in pieces of 4 degrees or less.
    nSegments_ = lineSegmentCount();
    int total = 0;
    auto pieces = [](Vec3f p, Vec3f q) {
        double c = (double)p.x * q.x + (double)p.y * q.y + (double)p.z * q.z;
        c /= std::sqrt(((double)p.x * p.x + (double)p.y * p.y + (double)p.z * p.z) *
                       ((double)q.x * q.x + (double)q.y * q.y + (double)q.z * q.z));
        const double ang = std::acos(c > 1 ? 1 : (c < -1 ? -1 : c));
        const int k = 1 + (int)(ang / kPieceRad);
        return k > 200 ? 200 : k;
    };
    for (int s = 0; s < nSegments_; ++s) {
        int a, b;
        lineSegment(s, a, b);
        total += pieces(lineVertexJ2000(a), lineVertexJ2000(b)) + 1;
    }
    if (!grow(points_, total, false) || !grow(runFirst_, nSegments_, false) || !grow(runCount_, nSegments_, false)) {
        ok_ = false;
        return;
    }
    int at = 0;
    for (int s = 0; s < nSegments_; ++s) {
        int a, b;
        lineSegment(s, a, b);
        const Vec3f p = lineVertexJ2000(a), q = lineVertexJ2000(b);
        const int k = pieces(p, q);
        runFirst_.p[s] = (uint16_t)at;
        runCount_.p[s] = (uint8_t)(k + 1);
        for (int i = 0; i <= k; ++i) {
            const double t = (double)i / k;
            double r[3] = {p.x + (q.x - (double)p.x) * t, p.y + (q.y - (double)p.y) * t, p.z + (q.z - (double)p.z) * t};
            const double l = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
            StarRecord& v = points_.p[at++];
            v.x = unit16(r[0] / l);
            v.y = unit16(r[1] / l);
            v.z = unit16(r[2] / l);
            v.mag20 = 0;
            v.bv50 = 0;
        }
    }
    nPoints_ = at;

    // The disc, column by column: the pixels whose centres are within the radius.
    if (!grow(spans_, w, false)) {
        ok_ = false;
        return;
    }
    const double R = d.radius;
    for (int i = 0; i < w; ++i) {
        const double dx = x + i + 0.5 - d.cx;
        kernels::Span& sp = spans_.p[i];
        sp.lo = sp.end = 0;
        if (dx * dx < R * R) {
            const double s = std::sqrt(R * R - dx * dx);
            sp.lo = toI16(std::ceil(d.cy - s - 0.5));
            sp.end = toI16(std::floor(d.cy + s - 0.5) + 1);
        }
    }

    // The rings: the horizon's just inside the disc's edge, and 30 and 60 degrees up.
    const int nb = ringPieces(R - 0.5), nr = ringPieces(R * 2 / 3) + ringPieces(R / 3);
    Segment* tmp = static_cast<Segment*>(alloc_(sizeof(Segment) * (size_t)(nb + nr)));
    if (!tmp) {
        ok_ = false;
        return;
    }
    ringSegments(d.cx, d.cy, R - 0.5, tmp);
    bucketSegments(tmp, nb, border_, borderStart_);
    ringSegments(d.cx, d.cy, R * 2 / 3, tmp);
    ringSegments(d.cx, d.cy, R / 3, tmp + ringPieces(R * 2 / 3));
    bucketSegments(tmp, nr, rings_, ringsStart_);
    release_(tmp);

    // Star colours by B-V (sky::starColor565's).
    for (int i = 0; i < 256; ++i) {
        const int bv50 = i - 128;
        colourTab_[i] = rgb565(bvToRgb(bv50 == kNoColour ? 0.6f : bv50 * 0.02f));
    }
    std::memset(look_, 0, sizeof look_);
    std::memset(&params_, 0, sizeof params_);
    setView(d);
}

DomeRenderer::~DomeRenderer() {
    drop(points_), drop(runFirst_), drop(runCount_), drop(spans_), drop(border_), drop(rings_);
    drop(borderStart_), drop(ringsStart_), drop(hits_), drop(stars_), drop(starStart_), drop(xy_);
    drop(raw_), drop(lines_), drop(linesStart_);
    drop(zSpans_), drop(zBorder_), drop(zRings_), drop(zFine_), drop(zTmp_), drop(zChunk_);
    drop(zBorderStart_), drop(zRingsStart_), drop(zFineStart_);
}

size_t DomeRenderer::bytes() const {
    return sizeof(*this) + sizeof(StarRecord) * points_.cap + 3u * runFirst_.cap + sizeof(kernels::Span) * spans_.cap +
           sizeof(Segment) * (border_.cap + rings_.cap + raw_.cap + lines_.cap) + sizeof(StarHit) * (hits_.cap + stars_.cap) +
           sizeof(int) * (borderStart_.cap + ringsStart_.cap + starStart_.cap + linesStart_.cap) + 4u * xy_.cap +
           sizeof(kernels::Span) * zSpans_.cap + sizeof(Segment) * (zBorder_.cap + zRings_.cap + zFine_.cap + zTmp_.cap) +
           sizeof(StarHit) * zChunk_.cap +
           sizeof(int) * (zBorderStart_.cap + zRingsStart_.cap + zFineStart_.cap);
}

// --- The view (setView) ---------------------------------------------------------------------------
// A zoomed view's ring of radius r about (cx, cy) (the view's pixels): the pieces of
// ringSegments' polygon (the same count, about 6 pixels each) with an end in the window, into
// zTmp_ from `at`; returns the new count. In float, each run of 16 pieces from its first and last
// points' own cosine and sine (so every joint is the same point for both its pieces) and the
// rotation by one piece between; a run whose arc can't reach the window is skipped whole.
int DomeRenderer::nearRing(float cx, float cy, float r, int at) {
    if (!(r > 1.0f)) return at;
    const float x0 = (float)wx0_, x1 = (float)(wx1_ + 1), y0 = (float)wy0_, y1 = (float)(wy1_ + 1);
    // All of it far from the window, or the window well inside it: nothing to draw.
    const float nx = std::max(std::max(x0 - cx, cx - x1), 0.0f), ny = std::max(std::max(y0 - cy, cy - y1), 0.0f);
    if (nx * nx + ny * ny > (r + 8) * (r + 8)) return at;
    const float fx = std::max(std::fabs(x0 - cx), std::fabs(x1 - cx)), fy = std::max(std::fabs(y0 - cy), std::fabs(y1 - cy));
    if (r > 8 && fx * fx + fy * fy < (r - 8) * (r - 8)) return at;
    const int n = ringPieces(r);
    const float step = (float)(2 * kPiD) / (float)n, cs = std::cos(step), sn = std::sin(step);
    constexpr int kRun = 16;
    float pc[kRun + 1], ps[kRun + 1];
    float nc = 1.0f, ns = 0.0f;  // the next run's first point (angle 0)
    for (int b = 0; b < n; b += kRun) {
        const int m = std::min(kRun, n - b);
        pc[0] = nc, ps[0] = ns;
        if (b + m >= n) nc = 1.0f, ns = 0.0f;  // closed where it began
        else nc = std::cos(step * (float)(b + m)), ns = std::sin(step * (float)(b + m));
        pc[m] = nc, ps[m] = ns;
        // The run's arc is within its length of its first point.
        const float px = cx + r * pc[0], py = cy + r * ps[0], reach = r * step * (float)m + 2;
        if (px + reach < x0 || px - reach > x1 || py + reach < y0 || py - reach > y1) continue;
        for (int k = 1; k < m; ++k) {
            pc[k] = pc[k - 1] * cs - ps[k - 1] * sn;
            ps[k] = ps[k - 1] * cs + pc[k - 1] * sn;
        }
        for (int k = 0; k < m; ++k) {
            const float ax = cx + r * pc[k], ay = cy + r * ps[k], bx = cx + r * pc[k + 1], by = cy + r * ps[k + 1];
            const bool ina = ax >= x0 && ax < x1 && ay >= y0 && ay < y1, inb = bx >= x0 && bx < x1 && by >= y0 && by < y1;
            if (!ina && !inb) continue;
            if (!push(zTmp_, at, {toI16f(ax * 16), toI16f(ay * 16), toI16f(bx * 16), toI16f(by * 16)})) {
                ok_ = false;
                return at;
            }
        }
    }
    return at;
}

void DomeRenderer::setView(const Dome& v, bool fine) {
    if (!ok_) return;
    view_ = v;
    zoomed_ = fine || v.cx != dome_.cx || v.cy != dome_.cy || v.radius != dome_.radius || v.eastLeft != dome_.eastLeft;
    // The view's coordinates: the screen's for the constructor's dome (its geometry, built once,
    // is the screen's), else with the square's centre at (1024, 1024).
    ox_ = zoomed_ ? x_ + w_ / 2 - 1024 : 0;
    oy_ = zoomed_ ? y_ + h_ / 2 - 1024 : 0;
    // The window: the square and a margin as long as a line piece can be (4 degrees at the
    // horizon, where the projection stretches pi/2 across: 0.07 R), inside [0, 2047] so that every
    // piece kept has its ends in the kernels' [0, 32767].
    const int margin = (int)(0.075f * v.radius) + 16;
    wx0_ = std::max(0, x_ - ox_ - margin), wx1_ = std::min(2047, x_ + w_ - ox_ + margin);
    wy0_ = std::max(0, y_ - oy_ - margin), wy1_ = std::min(2047, y_ + h_ - oy_ + margin);
    if (!zoomed_) return;

    // The disc, column by column (the constructor's rule, in float).
    if (!grow(zSpans_, w_, false)) {
        ok_ = false;
        return;
    }
    const float R = v.radius, R2 = R * R;
    for (int i = 0; i < w_; ++i) {
        const float dx = (float)(x_ + i) + 0.5f - v.cx;
        kernels::Span& sp = zSpans_.p[i];
        sp.lo = sp.end = 0;
        if (dx * dx < R2) {
            const float s = std::sqrt(R2 - dx * dx);
            const int lo = ceilI(v.cy - s - 0.5f) - oy_, end = floorI(v.cy + s - 0.5f) + 1 - oy_;
            sp.lo = (int16_t)(lo < -32768 ? -32768 : (lo > 32767 ? 32767 : lo));
            sp.end = (int16_t)(end < -32768 ? -32768 : (end > 32767 ? 32767 : end));
        }
    }
    // The rings near the window: the horizon's, 30 and 60 degrees up (and the zenith's cross), and
    // with fine 15, 45 and 75.
    const float cx = v.cx - ox_, cy = v.cy - oy_;
    int n = nearRing(cx, cy, R - 0.5f, 0);
    bucketSegments(zTmp_.p, n, zBorder_, zBorderStart_);
    n = nearRing(cx, cy, R * 2 / 3, 0);
    n = nearRing(cx, cy, R / 3, n);
    if (fine && cx >= wx0_ + 8 && cx < wx1_ - 8 && cy >= wy0_ + 8 && cy < wy1_ - 8) {
        const int16_t X = toI16f(cx * 16), Y = toI16f(cy * 16);
        if (!push(zTmp_, n, {(int16_t)(X - 96), Y, (int16_t)(X + 96), Y}) ||
            !push(zTmp_, n, {X, (int16_t)(Y - 96), X, (int16_t)(Y + 96)}))
            ok_ = false;
    }
    bucketSegments(zTmp_.p, n, zRings_, zRingsStart_);
    n = 0;
    if (fine) {
        n = nearRing(cx, cy, R * 5 / 6, n);
        n = nearRing(cx, cy, R / 2, n);
        n = nearRing(cx, cy, R / 6, n);
    }
    zFineCount_ = n;
    bucketSegments(zTmp_.p, n, zFine_, zFineStart_);
}


void DomeRenderer::prepare(const Mat3f& m, float limitMag, const DomeColours& colours, bool swap, const StarLook& look) {
    starsShown_ = segmentsShown_ = 0;
    if (!ok_) return;
    Dome rel = view_;  // in the view's coordinates
    rel.cx -= (float)ox_;
    rel.cy -= (float)oy_;
    params_ = kernels::projParams(m, rel);
    colours_ = colours;
    swap_ = swap;

    // How each magnitude looks, again only when the limit (or the look) changes.
    if (limitMag != lookLimit_ || std::memcmp(&look, &lookFor_, sizeof look) != 0) {
        for (int i = 0; i < 256; ++i) {
            const float mag = (i - 128) * 0.05f;  // sky::starMag's
            int style, weight = 32;
            if (mag < look.discMag) {
                style = mag < look.disc4Mag ? 4 : (mag < look.disc3Mag ? 3 : 2);
            } else if (mag < limitMag - look.crossBelowLimit) {
                style = kernels::kCross;
                weight = 16;
            } else {
                style = kernels::kPixel;
                float t = 0.7f + 0.3f * starLevel(mag, limitMag);
                if (!(t == t)) t = 1.0f;
                weight = (int)(t * 32.0f + 0.5f);
                weight = weight < 0 ? 0 : (weight > 32 ? 32 : weight);
            }
            look_[i] = (uint16_t)(style | (weight << 8));
        }
        lookLimit_ = limitMag;
        lookFor_ = look;
    }

    // The stars above the horizon, then sorted into the bands their stamps reach.
    const int n = starsBrighterThan(limitMag);
    int nv = 0;
    int up = 0;
    if (!zoomed_) {
        if (n > 0 && grow(hits_, n)) nv = kernels::projectStars(params_, starTable(), n, hits_.p);
        up = nv;
    } else if (n > 0 && grow(zChunk_, kStarChunk, false)) {
        // Zoomed: only the stars in the window (those further off can't reach the square, and
        // their int16s may have wrapped), a chunk at a time, so hits_ holds the few in view
        // rather than every star of the deeper limit (40 KB of internal RAM at V 6).
        for (int at = 0; at < n; at += kStarChunk) {
            const int m = std::min(kStarChunk, n - at);
            const int got = kernels::projectStars(params_, starTable() + at, m, zChunk_.p);
            up += got;
            for (int i = 0; i < got; ++i) {
                const StarHit& hit = zChunk_.p[i];
                if (!inWindow(hit.x16, hit.y16)) continue;
                if (nv >= hits_.cap && !growKeep(hits_, nv + 1)) break;
                hits_.p[nv++] = hit;
            }
        }
    }
    if (grow(starStart_, bands_ + 1)) {
        int* st = starStart_.p;
        for (int b = 0; b <= bands_; ++b) st[b] = 0;
        const int o = columns_ ? ox_ : oy_;  // the view's coordinates to the screen's
        auto range = [&](const StarHit& h, int& b0, int& b1) {
            const int style = look_[(uint8_t)(h.mag20 + 128)] & 0xff;
            const int r = style == kernels::kPixel ? 0 : (style == kernels::kCross ? 1 : (style > 4 ? 4 : style));
            const int v = ((columns_ ? h.x16 : h.y16) >> 4) + o;
            b0 = bandOf(v - r);
            b1 = bandOf(v + r);
        };
        for (int i = 0; i < nv; ++i) {
            int b0, b1;
            range(hits_.p[i], b0, b1);
            for (int b = b0; b <= b1; ++b) ++st[b + 1];
        }
        for (int b = 0; b < bands_; ++b) st[b + 1] += st[b];
        if (grow(stars_, st[bands_] + 1)) {
            for (int i = 0; i < nv; ++i) {
                int b0, b1;
                range(hits_.p[i], b0, b1);
                for (int b = b0; b <= b1; ++b) stars_.p[st[b]++] = hits_.p[i];
            }
            for (int b = bands_; b > 0; --b) st[b] = st[b - 1];
            st[0] = 0;
            starsShown_ = up;
        } else {
            for (int b = 0; b <= bands_; ++b) st[b] = 0;
        }
    }

    // The lines: every point projected, then the pieces with both ends up, and those crossing
    // the horizon cut where they cross it (at the horizon ring's radius).
    // At most one piece per pair of neighbouring points.
    if (!grow(xy_, nPoints_, false) || !grow(raw_, nPoints_ - nSegments_, false)) {
        if (linesStart_.p)
            for (int b = 0; b <= bands_; ++b) linesStart_.p[b] = 0;
        return;
    }
    kernels::projectPoints(params_, points_.p, nPoints_, xy_.p);
    const float r16 = 16.0f * (view_.radius - 0.5f);
    // Zoomed, a piece is kept only with both ends in the window (one that reaches the square has,
    // and one further off may have wrapped); the constructor's dome keeps every piece that's up.
    // Two loops, chosen once, so the whole sky's costs nothing more than it did.
    auto pieces = [&](auto zoomedTag) {
        constexpr bool kZoomed = decltype(zoomedTag)::value;
        auto in = [&](uint32_t p) {
            return p != kernels::kHidden && (!kZoomed || inWindow((int16_t)(p & 0xffff), (int16_t)(p >> 16)));
        };
        int nr = 0;
        for (int s = 0; s < nSegments_; ++s) {
            const int f = runFirst_.p[s], c = runCount_.p[s];
            for (int i = f + 1; i < f + c; ++i) {
                uint32_t a = xy_.p[i - 1], b = xy_.p[i];
                const bool ua = a != kernels::kHidden, ub = b != kernels::kHidden;
                if (!ua && !ub) continue;
                if (kZoomed && ((ua && !in(a)) || (ub && !in(b)))) continue;
                if (!ua) a = horizonPoint(params_, points_.p[i], points_.p[i - 1], r16);
                else if (!ub) b = horizonPoint(params_, points_.p[i - 1], points_.p[i], r16);
                if (!in(a) || !in(b)) continue;
                raw_.p[nr++] = {(int16_t)(a & 0xffff), (int16_t)(a >> 16), (int16_t)(b & 0xffff), (int16_t)(b >> 16)};
            }
        }
        return nr;
    };
    const int nr = zoomed_ ? pieces(std::true_type()) : pieces(std::false_type());
    bucketSegments(raw_.p, nr, lines_, linesStart_);
    segmentsShown_ = nr;
}

kernels::Target DomeRenderer::toView(const kernels::Target& t, const kernels::Target& bt, int ox, int oy) {
    kernels::Target v = bt;
    if (ox || oy) {
        // The same pixels, base moved by the origin (address sums as integers: the base may point
        // outside the frame, the pixels never do).
        v.base = reinterpret_cast<uint16_t*>(reinterpret_cast<uintptr_t>(t.base) +
                                             (uintptr_t)(2 * ((ptrdiff_t)ox * t.xStride + (ptrdiff_t)oy * t.yStride)));
        v.x0 -= ox, v.x1 -= ox, v.y0 -= oy, v.y1 -= oy;
    }
    return v;
}

namespace {
uint16_t swapIf(bool swap, uint16_t v) { return swap ? (uint16_t)((v >> 8) | (v << 8)) : v; }
}  // namespace

// This frame's rings, lines and stars in band b, into vt (the band, in the view's coordinates).
void DomeRenderer::drawBand(const kernels::Target& vt, int b) const {
    const Segment *borderP = zoomed_ ? zBorder_.p : border_.p, *ringsP = zoomed_ ? zRings_.p : rings_.p;
    const int *borderSt = zoomed_ ? zBorderStart_.p : borderStart_.p, *ringsSt = zoomed_ ? zRingsStart_.p : ringsStart_.p;
    const int* fineSt = zoomed_ && zFineCount_ > 0 ? zFineStart_.p : nullptr;
    if (fineSt) kernels::drawSegments(vt, zFine_.p + fineSt[b], fineSt[b + 1] - fineSt[b], swapIf(swap_, colours_.fineRings));
    if (borderSt) kernels::drawSegments(vt, borderP + borderSt[b], borderSt[b + 1] - borderSt[b], swapIf(swap_, colours_.border));
    if (ringsSt) kernels::drawSegments(vt, ringsP + ringsSt[b], ringsSt[b + 1] - ringsSt[b], swapIf(swap_, colours_.rings));
    if (linesStart_.p && lines_.p)
        kernels::drawSegments(vt, lines_.p + linesStart_.p[b], linesStart_.p[b + 1] - linesStart_.p[b], swapIf(swap_, colours_.lines));
    if (starStart_.p && stars_.p) {
        kernels::StarPaint paint;
        paint.look = look_;
        paint.colour = colourTab_;
        paint.bg = colours_.sky;
        paint.swap = swap_ ? 1 : 0;
        kernels::plotStars(vt, stars_.p + starStart_.p[b], starStart_.p[b + 1] - starStart_.p[b], paint);
    }
}

// The background (the disc's sky inside it, the square's colour outside) in the screen rectangle
// [x0, x1) x [y0, y1), clipped to vt (a band in the view's coordinates).
void DomeRenderer::fillRect(const kernels::Target& vt, int x0, int y0, int x1, int y1) const {
    kernels::Target f = vt;
    f.x0 = std::max(vt.x0, x0 - ox_), f.x1 = std::min(vt.x1, x1 - ox_);
    f.y0 = std::max(vt.y0, y0 - oy_), f.y1 = std::min(vt.y1, y1 - oy_);
    if (f.x1 <= f.x0 || f.y1 <= f.y0) return;
    const kernels::Span* spans = zoomed_ ? zSpans_.p : spans_.p;
    kernels::fillColumns(f, spans + (f.x0 + ox_ - x_), swapIf(swap_, colours_.outside), swapIf(swap_, colours_.sky));
}

void DomeRenderer::draw(const kernels::Target& t) const {
    if (!ok_) return;
    kernels::Target c = t;
    c.x0 = std::max(t.x0, x_), c.x1 = std::min(t.x1, x_ + w_);
    c.y0 = std::max(t.y0, y_), c.y1 = std::min(t.y1, y_ + h_);
    if (c.x1 <= c.x0 || c.y1 <= c.y0) return;
    const uint16_t outside = swapIf(swap_, colours_.outside), sky = swapIf(swap_, colours_.sky);
    const kernels::Span* spans = zoomed_ ? zSpans_.p : spans_.p;  // the view's disc
    const int origin = columns_ ? x_ : y_;
    const int b0 = bandOf(columns_ ? c.x0 : c.y0), b1 = bandOf(columns_ ? c.x1 - 1 : c.y1 - 1);
    for (int b = b0; b <= b1; ++b) {
        kernels::Target bt = c;
        const int lo = origin + (b << kBandShift), hi = lo + (1 << kBandShift);
        if (columns_) bt.x0 = std::max(c.x0, lo), bt.x1 = std::min(c.x1, hi);
        else bt.y0 = std::max(c.y0, lo), bt.y1 = std::min(c.y1, hi);
        if (bt.x1 <= bt.x0 || bt.y1 <= bt.y0) continue;
        const kernels::Target vt = toView(t, bt, ox_, oy_);
        kernels::fillColumns(vt, spans + (bt.x0 - x_), outside, sky);
        drawBand(vt, b);
    }
}

// --- Drawing over the page's last frame (drawOver) ----------------------------------------------------
DomeRenderer::PageMemory::PageMemory(AllocFn alloc, FreeFn release)
    : alloc_(alloc ? alloc : std::malloc), release_(release ? release : std::free) {
    std::memset(look_, 0, sizeof look_);
}

DomeRenderer::PageMemory::~PageMemory() {
    auto drop = [&](auto& a) {
        if (a.p) release_(a.p);
        a.p = nullptr, a.n = a.cap = 0;
    };
    drop(spans_), drop(stars_), drop(lines_), drop(border_), drop(rings_), drop(fine_);
    drop(starSt_), drop(linesSt_), drop(borderSt_), drop(ringsSt_), drop(fineSt_);
}

size_t DomeRenderer::PageMemory::bytes() const {
    return sizeof(*this) + sizeof(kernels::Span) * spans_.cap + sizeof(StarHit) * stars_.cap +
           sizeof(Segment) * (lines_.cap + border_.cap + rings_.cap + fine_.cap) +
           sizeof(int) * (starSt_.cap + linesSt_.cap + borderSt_.cap + ringsSt_.cap + fineSt_.cap);
}

// n of src into a (src null: n zeros, a band table with nothing in it).
template <class T>
bool DomeRenderer::PageMemory::take(Arr<T>& a, const T* src, int n) {
    if (n > a.cap) {
        if (a.p) release_(a.p);
        a.cap = n + n / 4 + 16;
        a.p = static_cast<T*>(alloc_(sizeof(T) * (size_t)a.cap));
        if (!a.p) {
            a.cap = a.n = 0;
            return false;
        }
    }
    if (n > 0) {
        if (src) std::memcpy(a.p, src, sizeof(T) * (size_t)n);
        else std::memset(a.p, 0, sizeof(T) * (size_t)n);
    }
    a.n = n;
    return true;
}

// This frame, as the page now holds it.
void DomeRenderer::remember(PageMemory& m) const {
    m.valid_ = false;
    const int nb = bands_ + 1;
    auto list = [&](PageMemory::Arr<Segment>& out, PageMemory::Arr<int>& st, const Segment* p, const int* s) {
        return m.take(st, s, nb) && m.take(out, p, s ? s[bands_] : 0);
    };
    const bool fine = zoomed_ && zFineCount_ > 0;
    if (!m.take(m.spans_, zoomed_ ? zSpans_.p : spans_.p, w_) ||
        !m.take(m.starSt_, starStart_.p, nb) || !m.take(m.stars_, stars_.p, starStart_.p && stars_.p ? starStart_.p[bands_] : 0) ||
        !list(m.lines_, m.linesSt_, lines_.p, lines_.p ? linesStart_.p : nullptr) ||
        !list(m.border_, m.borderSt_, zoomed_ ? zBorder_.p : border_.p, zoomed_ ? zBorderStart_.p : borderStart_.p) ||
        !list(m.rings_, m.ringsSt_, zoomed_ ? zRings_.p : rings_.p, zoomed_ ? zRingsStart_.p : ringsStart_.p) ||
        !list(m.fine_, m.fineSt_, fine ? zFine_.p : nullptr, fine ? zFineStart_.p : nullptr))
        return;
    if (!stars_.p) std::memset(m.starSt_.p, 0, sizeof(int) * (size_t)nb);
    std::memcpy(m.look_, look_, sizeof look_);
    m.colours_ = colours_;
    m.swap_ = swap_;
    m.ox_ = ox_, m.oy_ = oy_;
    m.valid_ = true;
}

bool DomeRenderer::drawOver(const kernels::Target& t, PageMemory& m, const Rect* repairs, int nRepairs) const {
    if (!ok_) return true;
    if (t.x0 > x_ || t.y0 > y_ || t.x1 < x_ + w_ || t.y1 < y_ + h_) {
        // Not all of the square: drawn as asked, and the page no longer known.
        draw(t);
        m.forget();
        return true;
    }
    if (!m.valid_ || m.swap_ != swap_ || std::memcmp(&m.colours_, &colours_, sizeof colours_) != 0) {
        draw(t);
        remember(m);
        return true;
    }
    kernels::Target c = t;
    c.x0 = x_, c.x1 = x_ + w_, c.y0 = y_, c.y1 = y_ + h_;
    const uint16_t sky = swapIf(swap_, colours_.sky);
    const kernels::Span* spans = zoomed_ ? zSpans_.p : spans_.p;
    // The old frame's stars painted in the sky's colour: its look, every colour the sky.
    uint16_t skyTab[256];
    for (auto& v : skyTab) v = colours_.sky;
    kernels::StarPaint erase;
    erase.look = m.look_;
    erase.colour = skyTab;
    erase.bg = colours_.sky;
    erase.swap = swap_ ? 1 : 0;
    // A box of pixels [x0, x1] x [y0, y1] (screen) well inside this frame's disc - every pixel's
    // centre a pixel or more inside its edge (its spans, in float or double, can't disagree there)
    // - so that the background there is the sky's colour. (Where the old disc was doesn't matter:
    // an old pixel only needs this frame's background put back.)
    const float cx = view_.cx, cy = view_.cy, r1 = view_.radius - 1.0f;
    auto skyUnder = [&](int x0, int y0, int x1, int y1) {
        const float dx = std::max(std::fabs(x0 + 0.5f - cx), std::fabs(x1 + 0.5f - cx));
        const float dy = std::max(std::fabs(y0 + 0.5f - cy), std::fabs(y1 + 0.5f - cy));
        return r1 > 0.0f && dx * dx + dy * dy < r1 * r1;
    };
    const int origin = columns_ ? x_ : y_;
    for (int b = 0; b < bands_; ++b) {
        kernels::Target bt = c;
        const int lo = origin + (b << kBandShift), hi = lo + (1 << kBandShift);
        if (columns_) bt.x0 = std::max(c.x0, lo), bt.x1 = std::min(c.x1, hi);
        else bt.y0 = std::max(c.y0, lo), bt.y1 = std::min(c.y1, hi);
        if (bt.x1 <= bt.x0 || bt.y1 <= bt.y0) continue;
        const kernels::Target vt = toView(t, bt, ox_, oy_), ot = toView(t, bt, m.ox_, m.oy_);
        // The band well inside this frame's disc (as a rule, zoomed in): whatever is taken out in
        // it is sky, so no piece or star need be looked at one by one.
        const bool allSky = skyUnder(bt.x0, bt.y0, bt.x1 - 1, bt.y1 - 1);
        // 1. The old frame's pieces (rings, lines): runs of those well inside this frame's disc in
        // the sky's colour, the others' boxes filled. Then its stars, the same way.
        auto erasePieces = [&](const PageMemory::Arr<Segment>& list, const PageMemory::Arr<int>& st) {
            if (!st.p || st.n <= b + 1) return;
            const Segment* s = list.p;
            int run = st.p[b];
            for (int i = allSky ? st.p[b + 1] : st.p[b]; i < st.p[b + 1]; ++i) {
                const int ax = (s[i].x0 >> 4) + m.ox_, ay = (s[i].y0 >> 4) + m.oy_, bx = (s[i].x1 >> 4) + m.ox_,
                          by = (s[i].y1 >> 4) + m.oy_;
                const int x0 = std::min(ax, bx), x1 = std::max(ax, bx), y0 = std::min(ay, by), y1 = std::max(ay, by);
                if (skyUnder(x0, y0, x1, y1)) continue;
                kernels::drawSegments(ot, s + run, i - run, sky);
                fillRect(vt, x0, y0, x1 + 1, y1 + 1);
                run = i + 1;
            }
            kernels::drawSegments(ot, s + run, st.p[b + 1] - run, sky);
        };
        erasePieces(m.fine_, m.fineSt_);
        erasePieces(m.border_, m.borderSt_);
        erasePieces(m.rings_, m.ringsSt_);
        erasePieces(m.lines_, m.linesSt_);
        if (m.starSt_.p && m.starSt_.n > b + 1) {
            const StarHit* s = m.stars_.p;
            int run = m.starSt_.p[b];
            for (int i = allSky ? m.starSt_.p[b + 1] : m.starSt_.p[b]; i < m.starSt_.p[b + 1]; ++i) {
                const int style = m.look_[(uint8_t)(s[i].mag20 + 128)] & 0xff;
                const int r = style == kernels::kPixel ? 0 : (style == kernels::kCross ? 1 : (style > 4 ? 4 : style));
                const int x = (s[i].x16 >> 4) + m.ox_, y = (s[i].y16 >> 4) + m.oy_;
                if (skyUnder(x - r, y - r, x + r, y + r)) continue;
                kernels::plotStars(ot, s + run, i - run, erase);
                fillRect(vt, x - r, y - r, x + r + 1, y + r + 1);
                run = i + 1;
            }
            kernels::plotStars(ot, s + run, m.starSt_.p[b + 1] - run, erase);
        }
        // 2. The disc's edge where it moved: in each column whose span changed, the rows between
        // the old edge and the new (the rest of the column is the same colour both times).
        if (m.spans_.n == w_) {
            const int c0 = (columns_ ? bt.x0 : c.x0) - x_, c1 = (columns_ ? bt.x1 : c.x1) - x_;
            for (int i = c0; i < c1; ++i) {
                const kernels::Span o = m.spans_.p[i], n = spans[i];
                const int olo = o.lo + m.oy_, oend = o.end + m.oy_, nlo = n.lo + oy_, nend = n.end + oy_;
                const bool oe = o.end <= o.lo, ne = n.end <= n.lo;
                if (oe && ne) continue;
                if (!oe && !ne && olo == nlo && oend == nend) continue;
                const int x = x_ + i;
                if (oe || ne || nlo >= oend || olo >= nend) {
                    // Inside only one of them, or both but apart: each column's run.
                    if (!oe) fillRect(vt, x, olo, x + 1, oend);
                    if (!ne) fillRect(vt, x, nlo, x + 1, nend);
                } else {
                    fillRect(vt, x, std::min(olo, nlo), x + 1, std::max(olo, nlo));
                    fillRect(vt, x, std::min(oend, nend), x + 1, std::max(oend, nend));
                }
            }
        }
        // 3. Where the caller drew over the sky.
        for (int k = 0; k < nRepairs; ++k) fillRect(vt, repairs[k].x0, repairs[k].y0, repairs[k].x1, repairs[k].y1);
        // 4. This frame's.
        drawBand(vt, b);
    }
    remember(m);
    return false;
}

}  // namespace sky
