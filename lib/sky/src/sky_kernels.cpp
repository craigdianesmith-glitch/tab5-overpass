// The sky dome's drawing kernels (sky_kernels.h): the C twins, the dispatch to the P4's assembly
// (sky_kernels_p4.S, with -DSKY_ASM), and DomeRenderer.
#include "sky_kernels.h"

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <algorithm>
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
    for (int i = 0; i < n; ++i) {
        const int a = (columns_ ? in[i].x0 : in[i].y0) >> 4, c = (columns_ ? in[i].x1 : in[i].y1) >> 4;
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
        const int a = (columns_ ? in[i].x0 : in[i].y0) >> 4, c = (columns_ ? in[i].x1 : in[i].y1) >> 4;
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
}

DomeRenderer::~DomeRenderer() {
    drop(points_), drop(runFirst_), drop(runCount_), drop(spans_), drop(border_), drop(rings_);
    drop(borderStart_), drop(ringsStart_), drop(hits_), drop(stars_), drop(starStart_), drop(xy_);
    drop(raw_), drop(lines_), drop(linesStart_);
}

size_t DomeRenderer::bytes() const {
    return sizeof(*this) + sizeof(StarRecord) * points_.cap + 3u * runFirst_.cap + sizeof(kernels::Span) * spans_.cap +
           sizeof(Segment) * (border_.cap + rings_.cap + raw_.cap + lines_.cap) + sizeof(StarHit) * (hits_.cap + stars_.cap) +
           sizeof(int) * (borderStart_.cap + ringsStart_.cap + starStart_.cap + linesStart_.cap) + 4u * xy_.cap;
}

void DomeRenderer::prepare(const Mat3f& m, float limitMag, const DomeColours& colours, bool swap, const StarLook& look) {
    starsShown_ = segmentsShown_ = 0;
    if (!ok_) return;
    params_ = kernels::projParams(m, dome_);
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
    if (n > 0 && grow(hits_, n)) nv = kernels::projectStars(params_, starTable(), n, hits_.p);
    if (grow(starStart_, bands_ + 1)) {
        int* st = starStart_.p;
        for (int b = 0; b <= bands_; ++b) st[b] = 0;
        auto range = [&](const StarHit& h, int& b0, int& b1) {
            const int style = look_[(uint8_t)(h.mag20 + 128)] & 0xff;
            const int r = style == kernels::kPixel ? 0 : (style == kernels::kCross ? 1 : (style > 4 ? 4 : style));
            const int v = (columns_ ? h.x16 : h.y16) >> 4;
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
            starsShown_ = nv;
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
    const float r16 = 16.0f * (dome_.radius - 0.5f);
    int nr = 0;
    for (int s = 0; s < nSegments_; ++s) {
        const int f = runFirst_.p[s], c = runCount_.p[s];
        for (int i = f + 1; i < f + c; ++i) {
            uint32_t a = xy_.p[i - 1], b = xy_.p[i];
            const bool ua = a != kernels::kHidden, ub = b != kernels::kHidden;
            if (!ua && !ub) continue;
            if (!ua) a = horizonPoint(params_, points_.p[i], points_.p[i - 1], r16);
            else if (!ub) b = horizonPoint(params_, points_.p[i - 1], points_.p[i], r16);
            if (a == kernels::kHidden || b == kernels::kHidden) continue;
            raw_.p[nr++] = {(int16_t)(a & 0xffff), (int16_t)(a >> 16), (int16_t)(b & 0xffff), (int16_t)(b >> 16)};
        }
    }
    bucketSegments(raw_.p, nr, lines_, linesStart_);
    segmentsShown_ = nr;
}

void DomeRenderer::draw(const kernels::Target& t) const {
    if (!ok_) return;
    kernels::Target c = t;
    c.x0 = std::max(t.x0, x_), c.x1 = std::min(t.x1, x_ + w_);
    c.y0 = std::max(t.y0, y_), c.y1 = std::min(t.y1, y_ + h_);
    if (c.x1 <= c.x0 || c.y1 <= c.y0) return;
    auto in = [&](uint16_t v) { return swap_ ? (uint16_t)((v >> 8) | (v << 8)) : v; };
    const uint16_t outside = in(colours_.outside), sky = in(colours_.sky), border = in(colours_.border),
                   rings = in(colours_.rings), lines = in(colours_.lines);
    kernels::StarPaint paint;
    paint.look = look_;
    paint.colour = colourTab_;
    paint.bg = colours_.sky;
    paint.swap = swap_ ? 1 : 0;
    const int origin = columns_ ? x_ : y_;
    const int b0 = bandOf(columns_ ? c.x0 : c.y0), b1 = bandOf(columns_ ? c.x1 - 1 : c.y1 - 1);
    for (int b = b0; b <= b1; ++b) {
        kernels::Target bt = c;
        const int lo = origin + (b << kBandShift), hi = lo + (1 << kBandShift);
        if (columns_) bt.x0 = std::max(c.x0, lo), bt.x1 = std::min(c.x1, hi);
        else bt.y0 = std::max(c.y0, lo), bt.y1 = std::min(c.y1, hi);
        if (bt.x1 <= bt.x0 || bt.y1 <= bt.y0) continue;
        kernels::fillColumns(bt, spans_.p + (bt.x0 - x_), outside, sky);
        if (borderStart_.p)
            kernels::drawSegments(bt, border_.p + borderStart_.p[b], borderStart_.p[b + 1] - borderStart_.p[b], border);
        if (ringsStart_.p)
            kernels::drawSegments(bt, rings_.p + ringsStart_.p[b], ringsStart_.p[b + 1] - ringsStart_.p[b], rings);
        if (linesStart_.p && lines_.p)
            kernels::drawSegments(bt, lines_.p + linesStart_.p[b], linesStart_.p[b + 1] - linesStart_.p[b], lines);
        if (starStart_.p && stars_.p)
            kernels::plotStars(bt, stars_.p + starStart_.p[b], starStart_.p[b + 1] - starStart_.p[b], paint);
    }
}

}  // namespace sky
