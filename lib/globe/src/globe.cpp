// The globe renderer (globe.h). Written for Overpass from scratch; single precision
// throughout, nothing allocated. The space-and-Earth pass writes every pixel of the frame
// (through the loops in globe_kernels.cpp); stars, lines, markers and the satellite's model
// are then blended over it.
#include "globe.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#ifdef GLOBE_TUNE
#include <cstdio>
#include <cstdlib>
#endif

#include "globe_kernels.h"

namespace globe {

namespace {
#include "coastlines.inc"
}  // namespace

namespace {

constexpr float kBig = 1e30f;
using kernels::blend565;

// --- Colour --------------------------------------------------------------------------------
struct Rgb {
    float r, g, b;
};
inline Rgb rgb(uint32_t c) { return {(float)((c >> 16) & 0xff), (float)((c >> 8) & 0xff), (float)(c & 0xff)}; }
inline uint16_t to565(uint32_t c) {
    return (uint16_t)((((c >> 16) & 0xf8) << 8) | (((c >> 8) & 0xfc) << 3) | ((c & 0xff) >> 3));
}
inline uint16_t to565(Rgb c) {
    auto ch = [](float v) { return (uint32_t)std::max(0.0f, std::min(255.0f, v)); };
    return to565((ch(c.r) << 16) | (ch(c.g) << 8) | ch(c.b));
}
inline uint16_t swap16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// 4x4 ordered dither thresholds (sixteenths), so the dark blues don't band in RGB565.
constexpr uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

struct Canvas {
    uint16_t* px;
    int w, h, stride;
    bool swap;
    int ylo, yhi;  // the rows drawn into: [ylo, yhi), within [0, h)
    uint16_t enc(uint16_t c) const { return swap ? swap16(c) : c; }
    uint16_t* row(int y) const { return px + (size_t)y * stride; }
    void blend(int x, int y, uint16_t c, float alpha) const {
        if ((unsigned)x >= (unsigned)w || y < ylo || y >= yhi) return;
        const uint32_t a = (uint32_t)(alpha * 32.0f + 0.5f);
        if (a == 0) return;
        uint16_t& p = px[(size_t)y * stride + x];
        p = a >= 32 ? enc(c) : enc(blend565(enc(p), c, a));
    }
};

// --- What a page is known to hold (PageMemory) --------------------------------------------
// Row y's piece c: its pixels [32c - ph, 32c + 32 - ph) clipped to the row, ph the row's first
// pixel's place in its 64 bytes.
inline int rowPhase(const uint16_t* row) { return (int)(((uintptr_t)row >> 1) & 31); }
inline uint32_t lowBits(int n) { return n >= 32 ? ~0u : n <= 0 ? 0 : (1u << n) - 1; }
// The lowest set bit's place (x != 0), without the P4's library call for it.
inline int lowestBit(uint32_t x) {
    static const uint8_t kDeBruijn[32] = {0,  1,  28, 2,  29, 14, 24, 3, 30, 22, 20, 15, 25, 17, 4,  8,
                                          31, 27, 13, 23, 21, 19, 16, 7, 26, 12, 18, 6,  11, 5,  10, 9};
    return kDeBruijn[((x & (0u - x)) * 0x077CB531u) >> 27];
}

bool memoryReady(const PageMemory* m, const Canvas& cv) {
    return m && m->ready && m->pixels == cv.px && m->width == cv.w && m->height == cv.h && m->stride == cv.stride;
}

// The pieces holding any of a row's pixels [a, b) (none when a >= b).
inline uint32_t piecesOf(int a, int b, int ph) {
    return a >= b ? 0u : lowBits(((b - 1 + ph) >> 5) + 1) & ~lowBits((a + ph) >> 5);
}

// The cover over frame row y (PageMemory::CoverRows): its columns [lo, hi) clipped to [0, w);
// false for none.
inline bool coverOf(const PageMemory& m, int w, int y, int& lo, int& hi) {
    const int at = m.coverAt[y];
    if (!at) return false;
    const PageMemory::CoverRows& c = m.cover[at - 1];
    const int d = std::min(y - c.y0, c.y1 - 1 - y);
    const int in = d < c.n ? c.inset[d] : 0;
    lo = std::max(0, c.x0 + in), hi = std::min(w, c.x1 - in);
    return lo < hi;
}

// Whether frame pixel (x, y) is a cover's (y within the canvas's rows).
inline bool underCover(const PageMemory* m, const Canvas& cv, int x, int y) {
    int lo, hi;
    return m && m->covers && y >= cv.ylo && y < cv.yhi && coverOf(*m, cv.w, y, lo, hi) && x >= lo && x < hi;
}

// A cover's pixels kept and put back round something that draws over them (PageMemory's covers):
// the Earth's blocks cut by a cover's edges (the blocks wholly under it are not drawn at all), an
// overlay line (its kernel draws anywhere in its box). The cover then holds the owner's paint
// still. A row whose pixels don't fit is left to the owner to paint again.
template <int kPx, int kSegs>
struct CoverKeep {
    uint16_t px[kPx];
    struct Seg {
        uint16_t* at;
        int16_t n, off;
    } seg[kSegs];
    int segs = 0, used = 0;

    // The Earth: rows y0 .. y0 + rows - 1 (rows <= 4), blocks [bxa, bxb) of S pixels. [s0, s1): the
    // blocks under the cover in every row, not to be drawn (s0 = s1 = bxb: none); the cover's pixels
    // in the others kept.
    void blocks(PageMemory& m, const Canvas& cv, int y0, int rows, int S, int bxa, int bxb, int& s0, int& s1) {
        s0 = s1 = bxb;
        int lo[4], hi[4];
        bool all = true, any = false;
        for (int r = 0; r < rows; ++r) {
            const bool has = coverOf(m, cv.w, y0 + r, lo[r], hi[r]);
            if (!has) lo[r] = hi[r] = 0;
            all = all && has, any = any || has;
        }
        if (!any) return;
        if (all) {
            int a = bxa, b = bxb;
            for (int r = 0; r < rows; ++r) a = std::max(a, (lo[r] + S - 1) / S), b = std::min(b, hi[r] / S);
            if (a < b) s0 = a, s1 = b;
        }
        const int xa = S * bxa, xe = std::min(cv.w, S * bxb);  // drawn: [xa, S s0) and [S s1, xe)
        for (int r = 0; r < rows; ++r) {
            uint16_t* row = cv.row(y0 + r);
            if (!keep(row, std::max(lo[r], xa), std::min(hi[r], std::min(xe, S * s0))) ||
                !keep(row, std::max(lo[r], std::max(xa, S * s1)), std::min(hi[r], xe)))
                m.held[y0 + r] = 0;
        }
    }
    // An overlay line (OverlayItem::kLine), in the canvas's rows: in each row, the pixels its kernel
    // may draw there (kernels::lineSpan: along the major axis i, the pixels j from floor(yc - hw) to
    // floor(yc + hw), yc = y0 + slope (i + xoff)), worked out again here two pixels wider each way
    // than they can be, within its box. The float sums differ from the kernel's by far less than a
    // pixel; across a row of a line not steep they are divided by the slope, so for one nearly flat
    // (under 1/64) the box's whole row instead.
    void line(PageMemory& m, const Canvas& cv, const OverlayItem& it) {
        const float y0 = it.line.y0, xoff = it.line.xoff, slope = it.line.slope, hw = it.line.hw;
        const bool flat = std::fabs(slope) < 1.0f / 64;
        const float inv = flat ? 0.0f : 1.0f / slope;
        for (int i = 0; i < m.covers; ++i) {
            const PageMemory::CoverRows& c = m.cover[i];
            if (it.x1 < c.x0 || it.x0 >= c.x1) continue;
            const int ya = std::max(std::max<int>(it.y0, c.y0), cv.ylo), yb = std::min(std::min<int>(it.y1, c.y1 - 1), cv.yhi - 1);
            for (int y = ya; y <= yb; ++y) {
                int lo, hi;
                if (!coverOf(m, cv.w, y, lo, hi) || it.x1 < lo || it.x0 >= hi) continue;
                int a = it.x0, b = it.x1;  // the row's pixels, inclusive
                if (it.flag) {             // steep: i is the row
                    const float yc = y0 + slope * ((float)y + xoff);
                    a = std::max(a, (int)std::floor(yc - hw) - 2), b = std::min(b, (int)std::floor(yc + hw) + 2);
                } else if (!flat) {  // j is the row: the columns whose yc is within reach of it
                    const float t0 = ((float)y - hw - y0) * inv - xoff, t1 = ((float)y + 1.0f + hw - y0) * inv - xoff;
                    const float l = std::fmin(t0, t1) - 2.0f, r = std::fmax(t0, t1) + 2.0f;
                    const int a2 = (int)std::floor(std::fmin(std::fmax(l, (float)a), (float)(b + 1)));
                    b = (int)std::ceil(std::fmax(std::fmin(r, (float)b), (float)(a - 1)));
                    a = a2;
                }
                if (!keep(cv.row(y), std::max(lo, a), std::min(hi, b + 1))) m.held[y] = 0;
            }
        }
    }
    bool keep(uint16_t* row, int a, int b) {
        if (a >= b) return true;
        if (segs == kSegs || used + (b - a) > kPx) return false;
        seg[segs++] = {row + a, (int16_t)(b - a), (int16_t)used};
        std::memcpy(px + used, row + a, sizeof(uint16_t) * (size_t)(b - a));
        used += b - a;
        return true;
    }
    void put() const {
        for (int k = 0; k < segs; ++k) std::memcpy(seg[k].at, px + seg[k].off, sizeof(uint16_t) * (size_t)seg[k].n);
    }
};
using EarthKeep = CoverKeep<256, 8>;
using LineKeep = CoverKeep<384, 48>;

// Clears the pieces of rows [ya, yb] holding any of columns [xa, xb] (inclusive; clipped to
// the frame and to the canvas's rows). overCovers: what was drawn may have gone over a cover's
// pixels too, so the cover's rows there no longer hold the owner's paint (by its whole rectangle).
void memoryDrawn(PageMemory& m, const Canvas& cv, int xa, int ya, int xb, int yb, bool overCovers) {
    xa = std::max(xa, 0), xb = std::min(xb, cv.w - 1);
    ya = std::max(ya, cv.ylo), yb = std::min(yb, cv.yhi - 1);
    if (xa > xb || ya > yb) return;
    for (int i = 0; overCovers && i < m.covers; ++i) {
        const PageMemory::CoverRows& c = m.cover[i];
        if (xb < c.x0 || xa >= c.x1) continue;
        for (int y = std::max(ya, (int)c.y0); y <= std::min(yb, c.y1 - 1); ++y) m.held[y] = 0;
    }
    auto keep = [&](int ph) { return ~(lowBits(((xb + ph) >> 5) + 1) & ~lowBits((xa + ph) >> 5)); };
    if ((cv.stride & 15) == 0) {
        // Every other row has the same phase (a page's 1440-byte rows: 0, 16, 0, ...): two masks.
        for (int k = 0; k < 2 && ya + k <= yb; ++k) {
            const uint32_t kp = keep(rowPhase(cv.row(ya + k)));
            for (int y = ya + k; y <= yb; y += 2) m.clean[y] &= kp;
        }
        return;
    }
    for (int y = ya; y <= yb; ++y) m.clean[y] &= keep(rowPhase(cv.row(y)));
}

// [x0, x1) of a row filled with v but for the pieces set in `clean`.
void fillSkipping(uint16_t* row, int x0, int x1, uint16_t v, int ph, uint32_t clean) {
    if (x0 >= x1) return;
    const uint32_t span = lowBits(((x1 - 1 + ph) >> 5) + 1) & ~lowBits((x0 + ph) >> 5);
    uint32_t dirty = span & ~clean;  // the pieces to fill
    if (dirty == span) {
        kernels::fill565(row + x0, x1 - x0, v);
        return;
    }
    while (dirty) {  // each run of them
        const int c = lowestBit(dirty);
        const uint32_t from = dirty >> c;
        const int c2 = ~from ? c + lowestBit(~from) : 32;
        const int a = std::max(x0, 32 * c - ph), b = std::min(x1, 32 * c2 - ph);
        kernels::fill565(row + a, b - a, v);
        dirty &= ~lowBits(c2);
    }
}

// A row of the Earth's pass: space in [0, pa) and [pb, W) (the Earth's own pixels in between
// are the caller's). With a memory, only the space that wasn't there already, and the row's
// pieces now wholly space noted; a cover's pixels left alone (the owner's), and a piece counted
// as space when its pixels outside the cover are.
void fillSides(const Canvas& cv, PageMemory* mem, int y, int pa, int pb, uint16_t bg) {
    uint16_t* row = cv.row(y);
    const int W = cv.w;
    if (!mem) {
        kernels::fill565(row, pa, bg);
        kernels::fill565(row + pb, W - pb, bg);
        return;
    }
    uint32_t* clean = mem->clean;
    const int ph = rowPhase(row);
    const uint32_t old = clean[y];
    const int n = (W + ph + 31) >> 5;
    int lo, hi;
    if (coverOf(*mem, W, y, lo, hi)) {
        fillSkipping(row, 0, std::min(pa, lo), bg, ph, old);
        fillSkipping(row, hi, pa, bg, ph, old);
        fillSkipping(row, pb, lo, bg, ph, old);
        fillSkipping(row, std::max(pb, hi), W, bg, ph, old);
        clean[y] = lowBits(n) & ~piecesOf(pa, std::min(pb, lo), ph) & ~piecesOf(std::max(pa, hi), pb, ph);
        return;
    }
    fillSkipping(row, 0, pa, bg, ph, old);
    fillSkipping(row, pb, W, bg, ph, old);
    const int left = pa >= W ? n : (pa + ph) >> 5, right = pb <= 0 ? 0 : (pb + ph + 31) >> 5;
    clean[y] = lowBits(left) | (lowBits(n) & ~lowBits(right));
}

// --- Antialiased primitives -----------------------------------------------------------------
// Liang-Barsky against a box; false when nothing is left.
bool clipLine(float& x0, float& y0, float& x1, float& y1, float xmin, float ymin, float xmax, float ymax) {
    float t0 = 0, t1 = 1;
    const float dx = x1 - x0, dy = y1 - y0;
    const float p[4] = {-dx, dx, -dy, dy};
    const float q[4] = {x0 - xmin, xmax - x0, y0 - ymin, ymax - y0};
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0) {
            if (q[i] < 0) return false;
        } else {
            const float t = q[i] / p[i];
            if (p[i] < 0) {
                if (t > t1) return false;
                if (t > t0) t0 = t;
            } else {
                if (t < t0) return false;
                if (t < t1) t1 = t;
            }
        }
    }
    const float nx0 = x0 + t0 * dx, ny0 = y0 + t0 * dy;
    x1 = x0 + t1 * dx;
    y1 = y0 + t1 * dy;
    x0 = nx0;
    y0 = ny0;
    return true;
}

// --- What the overlay draws --------------------------------------------------------------
// Each line, circle and polygon is worked out as an OverlayItem, then drawn: at once
// (renderOverlay), or kept in a list and drawn band by band (buildOverlay, drawOverlay). Either
// way the same item gives the same pixels.
inline int16_t box16(float v) { return (int16_t)(int)std::fmax(std::fmin(v, 32000.0f), -32000.0f); }
// A box edge a pixel or more beyond v either way (no floor call: truncation is within one of it).
inline int16_t boxLo(float v) { return (int16_t)((int)std::fmax(std::fmin(v, 32000.0f), -32000.0f) - 2); }
inline int16_t boxHi(float v) { return (int16_t)((int)std::fmax(std::fmin(v, 32000.0f), -32000.0f) + 2); }

// A line of the given width with exact area coverage across it. Each pixel column (or row,
// for steep lines) whose centre lies in [start, end) is drawn, so a polyline's segments
// meet without doubling up at the joints. False when nothing of it is on the frame.
bool lineItem(int w, int h, float x0, float y0, float x1, float y1, uint16_t c, float alpha, float width,
              OverlayItem& it) {
    const float m = width + 2;
    if (!clipLine(x0, y0, x1, y1, -m, -m, w + m, h + m)) return false;
    float dx = x1 - x0, dy = y1 - y0;
    const bool steep = std::fabs(dy) > std::fabs(dx);
    if (steep) {
        std::swap(x0, y0);
        std::swap(x1, y1);
        std::swap(dx, dy);
    }
    if (dx == 0) return false;
    if (x1 < x0) {
        std::swap(x0, x1);
        std::swap(y0, y1);
        dx = -dx;
        dy = -dy;
    }
    const float slope = dy / dx;
    const int i0 = (int)std::ceil(x0 - 0.5f), i1 = (int)std::ceil(x1 - 0.5f);
    if (i1 <= i0) return false;
    it.kind = OverlayItem::kLine;
    it.flag = steep;
    it.colour = c;
    it.line.y0 = y0, it.line.xoff = 0.5f - x0, it.line.slope = slope;
    it.line.hw = 0.5f * width * std::sqrt(1 + slope * slope);
    it.line.alpha32 = alpha * 32.0f;
    // Across the line, a pixel or two more than it can reach (the box only says where to look).
    const float ya = it.line.y0 + it.line.slope * ((float)i0 + it.line.xoff),
                yb = it.line.y0 + it.line.slope * ((float)(i1 - 1) + it.line.xoff);
    const int16_t jlo = boxLo(std::fmin(ya, yb) - it.line.hw - 1), jhi = boxHi(std::fmax(ya, yb) + it.line.hw + 1);
    const int16_t ilo = box16((float)i0), ihi = box16((float)(i1 - 1));
    if (steep)
        it.x0 = jlo, it.x1 = jhi, it.y0 = ilo, it.y1 = ihi;
    else
        it.x0 = ilo, it.x1 = ihi, it.y0 = jlo, it.y1 = jhi;
    return true;
}

void drawLineItem(const Canvas& cv, const OverlayItem& it) {
    kernels::LineSpan l;
    l.px = cv.px, l.stride = cv.stride, l.w = cv.w, l.ylo = cv.ylo, l.yhi = cv.yhi;
    l.i0 = it.flag ? it.y0 : it.x0, l.i1 = (it.flag ? it.y1 : it.x1) + 1;
    l.y0 = it.line.y0, l.xoff = it.line.xoff, l.slope = it.line.slope;
    l.hw = it.line.hw, l.alpha32 = it.line.alpha32;
    l.colour = it.colour, l.swap = cv.swap, l.steep = it.flag != 0;
    kernels::lineSpan(l);  // the pixels (in assembly on the P4)
}

// A filled circle (ring = false) or a ring of the given width, antialiased.
void circleItem(float cx, float cy, float r, uint16_t c, float alpha, bool ring, float width, OverlayItem& it) {
    const float outer = ring ? r + width * 0.5f : r;
    it.kind = OverlayItem::kCircle;
    it.flag = ring;
    it.colour = c;
    it.circle.cx = cx, it.circle.cy = cy, it.circle.r = r, it.circle.alpha = alpha, it.circle.width = width;
    it.x0 = box16(std::floor(cx - outer - 1)), it.x1 = box16(std::ceil(cx + outer + 1));
    it.y0 = box16(std::floor(cy - outer - 1)), it.y1 = box16(std::ceil(cy + outer + 1));
}

// The C primitives below leave a cover's pixels alone (mem: the page's memory, or null): the owner's
// opaque paint goes over them anyway.
void drawCircleItem(const Canvas& cv, const OverlayItem& it, const PageMemory* mem) {
    const float cx = it.circle.cx, cy = it.circle.cy, r = it.circle.r, alpha = it.circle.alpha,
                width = it.circle.width;
    const bool ring = it.flag != 0;
    const uint16_t c = it.colour;
    const int x0 = std::max<int>(it.x0, 0), x1 = std::min<int>(it.x1, cv.w - 1);
    const int y0 = std::max<int>(it.y0, cv.ylo), y1 = std::min<int>(it.y1, cv.yhi - 1);
    for (int y = y0; y <= y1; ++y) {
        int lo = 0, hi = 0;
        if (mem && mem->covers) coverOf(*mem, cv.w, y, lo, hi);
        for (int x = x0; x <= x1; ++x) {
            if (x >= lo && x < hi) continue;
            const float ddx = x + 0.5f - cx, ddy = y + 0.5f - cy;
            const float d = std::sqrt(ddx * ddx + ddy * ddy);
            const float cov = ring ? clamp01(width * 0.5f + 0.5f - std::fabs(d - r)) : clamp01(r + 0.5f - d);
            if (cov > 0) cv.blend(x, y, c, cov * alpha);
        }
    }
}

// A convex polygon filled at pixel centres (its edges antialiased are lines of their own).
void drawConvexItem(const Canvas& cv, const OverlayList::Poly& pg, uint16_t c, const PageMemory* mem) {
    const float* xs = pg.xs;
    const float* ys = pg.ys;
    const int n = pg.n;
    float ymin = ys[0], ymax = ys[0];
    for (int i = 1; i < n; ++i) ymin = std::min(ymin, ys[i]), ymax = std::max(ymax, ys[i]);
    const int y0 = std::max(cv.ylo, (int)std::ceil(ymin - 0.5f)),
              y1 = std::min(cv.yhi - 1, (int)std::floor(ymax - 0.5f));
    const uint16_t v = cv.enc(c);
    for (int y = y0; y <= y1; ++y) {
        const float yc = y + 0.5f;
        float xl = kBig, xr = -kBig;
        for (int i = 0; i < n; ++i) {
            const int j = (i + 1) % n;
            if ((ys[i] <= yc && ys[j] > yc) || (ys[j] <= yc && ys[i] > yc)) {
                const float x = xs[i] + (yc - ys[i]) * (xs[j] - xs[i]) / (ys[j] - ys[i]);
                xl = std::min(xl, x), xr = std::max(xr, x);
            }
        }
        const int a = std::max(0, (int)std::ceil(xl - 0.5f)), b = std::min(cv.w - 1, (int)std::floor(xr - 0.5f));
        uint16_t* row = cv.row(y);
        int lo = 0, hi = 0;
        if (mem && mem->covers) coverOf(*mem, cv.w, y, lo, hi);
        for (int x = a; x <= b; ++x)
            if (x < lo || x >= hi) row[x] = v;
    }
}

void drawItem(const Canvas& cv, const OverlayItem& it, const OverlayList::Poly* polys, PageMemory* mem) {
    if (it.y1 < cv.ylo || it.y0 >= cv.yhi) return;
    if (it.kind == OverlayItem::kLine) {
        if (mem && mem->covers) {
            LineKeep keep;
            keep.line(*mem, cv, it);
            drawLineItem(cv, it);
            keep.put();
        } else {
            drawLineItem(cv, it);
        }
    } else if (it.kind == OverlayItem::kCircle) {
        drawCircleItem(cv, it, mem);
    } else {
        drawConvexItem(cv, polys[it.poly], it.colour, mem);
    }
    if (mem) memoryDrawn(*mem, cv, it.x0, it.y0, it.x1, it.y1, false);
}

// A star: a pixel, and a faint cross round the bright ones (none over a cover: see drawCircleItem).
void drawDot(const Canvas& cv, const OverlayList::Dot& d, uint16_t c, PageMemory* mem) {
    if (d.y + 1 < cv.ylo || d.y - 1 >= cv.yhi) return;
    const int x = d.x, y = d.y;
    const float a = d.a;
    auto put = [&](int px, int py, float pa) {
        if (!underCover(mem, cv, px, py)) cv.blend(px, py, c, pa);
    };
    put(x, y, a);
    if (a > 0.5f) {
        put(x + 1, y, a * 0.3f);
        put(x - 1, y, a * 0.3f);
        put(x, y + 1, a * 0.3f);
        put(x, y - 1, a * 0.3f);
    }
    if (mem) memoryDrawn(*mem, cv, x - 1, y - 1, x + 1, y + 1, false);
}

// Where the overlay's pieces go: drawn at once onto the canvas (list null), or kept in the list.
struct Emitter {
    const Canvas& cv;      // the whole frame (for the set-up's clipping, and drawing at once)
    OverlayList* list;
    PageMemory* mem;       // drawing at once: the memory to note it in, if any
    uint16_t dotColour;

    void item(const OverlayItem& it) {
        if (!list) {
            drawItem(cv, it, nullptr, mem);
            return;
        }
        if (list->items >= OverlayList::kMaxItems) {
            list->full = true;
            return;
        }
        list->item[list->items++] = it;
    }
    void dot(int x, int y, float a) {
        const OverlayList::Dot d = {(int16_t)x, (int16_t)y, a};
        if (!list) {
            drawDot(cv, d, dotColour, mem);
            return;
        }
        if (list->dots >= OverlayList::kMaxDots) {
            list->full = true;
            return;
        }
        list->dot[list->dots++] = d;
    }
    void line(float x0, float y0, float x1, float y1, uint16_t c, float alpha, float width) {
        OverlayItem it;
        if (lineItem(cv.w, cv.h, x0, y0, x1, y1, c, alpha, width, it)) item(it);
    }
    void circle(float cx, float cy, float r, uint16_t c, float alpha, bool ring = false, float width = 1) {
        OverlayItem it;
        circleItem(cx, cy, r, c, alpha, ring, width, it);
        item(it);
    }
    // A convex polygon filled at pixel centres, then its edges antialiased.
    void convex(const float* xs, const float* ys, int n, uint16_t c) {
        OverlayList::Poly pg;
        pg.n = n;
        float xmin = xs[0], xmax = xs[0], ymin = ys[0], ymax = ys[0];
        for (int i = 0; i < n; ++i) {
            pg.xs[i] = xs[i], pg.ys[i] = ys[i];
            xmin = std::min(xmin, xs[i]), xmax = std::max(xmax, xs[i]);
            ymin = std::min(ymin, ys[i]), ymax = std::max(ymax, ys[i]);
        }
        OverlayItem it;
        it.kind = OverlayItem::kConvex;
        it.flag = 0;
        it.colour = c;
        it.x0 = boxLo(xmin), it.x1 = boxHi(xmax);
        it.y0 = boxLo(ymin), it.y1 = boxHi(ymax);
        if (!list) {
            drawConvexItem(cv, pg, c, mem);
            if (mem) memoryDrawn(*mem, cv, it.x0, it.y0, it.x1, it.y1, false);
        } else if (list->polys >= OverlayList::kMaxPolys) {
            list->full = true;
        } else {
            it.poly = list->polys;
            list->poly[list->polys++] = pg;
            item(it);
        }
        for (int i = 0; i < n; ++i) {
            const int j = (i + 1) % n;
            line(xs[i], ys[i], xs[j], ys[j], c, 0.85f, 1.0f);
        }
    }
};

// --- The Earth's outline on the screen ------------------------------------------------------
// The stereographic lens keeps a sphere's outline a circle wherever the view is turned.
struct ScreenCircle {
    float x = 0, y = 0, r = -1;  // r < 0: nothing on the screen
};
float glowRadius(const Camera& cam, const Style& st) {
    // Never round the eye itself (a satellite lower than the glow's top).
    return std::min(1.0f + st.atmosphereKm / kEarthRadiusKm, 0.5f * (1.0f + length(cam.eye)));
}
ScreenCircle sphereOutline(const Camera& cam, float rho) {
    ScreenCircle c;
    const float dist = length(cam.eye);
    const Vec3f toCentre = cam.eye * (-1.0f / dist);
    const float X = dot(toCentre, cam.right), Y = dot(toCentre, cam.up), Z = dot(toCentre, cam.fwd);
    const float gamma = std::atan2(std::sqrt(X * X + Y * Y), Z);  // the centre's angle off the axis
    const float alpha = std::asin(std::min(1.0f, rho / dist));     // the sphere's angular radius
    const float hi = gamma + alpha;
    if (!(dist > rho) || hi > kPi - 0.02f) {  // round behind the eye: take it as the whole screen
        c.x = cam.cx, c.y = cam.cy, c.r = kBig;
        return c;
    }
    const float r1 = 2 * cam.focal * std::tan(0.5f * (gamma - alpha)), r2 = 2 * cam.focal * std::tan(0.5f * hi);
    const float l = std::sqrt(X * X + Y * Y);
    const float ux = l > 1e-9f ? X / l : 1.0f, uy = l > 1e-9f ? Y / l : 0.0f;
    const float m = 0.5f * (r1 + r2);
    c.x = cam.cx + m * ux;
    c.y = cam.cy - m * uy;
    c.r = 0.5f * (r2 - r1);
    return c;
}

// --- The Earth texture (docs/EARTH_TEXTURE.md) -----------------------------------------------
#ifdef GLOBE_TUNE
// Tuning the look on the PC (never on the device): GT_<field>=a[,b,c] in the environment.
void tuneSteps(const char* name, kernels::Steps& v) {
    if (const char* e = std::getenv(name)) std::sscanf(e, "%f,%f,%f", &v.r, &v.g, &v.b);
}
void tuneFloat(const char* name, float& v) {
    if (const char* e = std::getenv(name)) v = (float)std::atof(e);
}
void globeTune(kernels::TexParams& tp) {
    tuneSteps("GT_nightOcean", tp.nightOcean), tuneSteps("GT_nightLand", tp.nightLand);
    tuneSteps("GT_nightMul", tp.nightMul), tuneSteps("GT_lightColour", tp.lightColour);
    tuneFloat("GT_rimNight", tp.rimNight), tuneFloat("GT_glowNight", tp.glowNight);
    tuneFloat("GT_footLift", tp.footLift), tuneFloat("GT_lightsLin", tp.lightsLin);
    tuneFloat("GT_lightGain", tp.lightGain);
}
void globeTuneClouds(kernels::TexParams& tp) {
    tuneSteps("GT_cloudNight", tp.cloudNight), tuneSteps("GT_cloudSunset", tp.cloudSunset);
    tuneFloat("GT_cloudLightsThrough", tp.cloudLightsThrough), tuneFloat("GT_cloudLift", tp.cloudLift);
}
#endif

// The level of earth.bin a frame is drawn from (the coarser once the rays are more than
// Style::earthLevelTexels level-0 texels apart on the ground nearest the eye: spacing, in Earth
// radii), and the shading's look; rayAngle the rays' angle apart at the view's centre (S / F), for
// the clouds' far rays. False (the flat colours) without a file, or for one this code doesn't read.
bool earthLevel(const uint8_t* file, float spacing, float rayAngle, const Style& st, kernels::TexParams& tp, int& level) {
    float texel0 = 0;
    int levels = 0;
    if (!kernels::texLevel(file, 0, tp, &texel0, &levels)) return false;
    level = levels >= 2 && spacing > st.earthLevelTexels * texel0 ? 1 : 0;
    if (level && !kernels::texLevel(file, 1, tp)) return false;
    tp.flags = (st.earthRelief ? kernels::kTexRelief : 0u) | (st.earthLights ? kernels::kTexLights : 0u) |
               (st.earthGlint ? kernels::kTexGlint : 0u);
    tp.reliefGain = st.reliefGain;
    // The look (tools/preview_earth.py's): sodium-warm lights, the glint a little warm.
    tp.darkest = 0.25f;
    tp.lightColour = {1.00f, 0.82f, 0.55f};
    tp.lightGain = 0.9f * (level ? st.farLightsGain : 1.0f);
    tp.glintColour = {0.42f, 0.40f, 0.35f};
    tp.glintMin = 0.6f;
    // The haze only near the rim (edge^12; the flat colours' edge^3 / 2 washed over the whole disc).
    tp.haze = 0.5f;
    tp.limbDark = 0.25f;
    // The night (EARTH_TEXTURE.md 6.3): dark - a moonless navy sea, the land a charcoal a shade above
    // it with a trace of the day's colours (deserts, snow and coasts still read) - so that the towns'
    // lights stand out; the rim, the glow past it and the footprint's lift subdued; the fainter towns
    // lifted a little.
    tp.nightOcean = {0.012f, 0.022f, 0.060f};
    tp.nightLand = {0.040f, 0.042f, 0.048f};
    tp.nightMul = {0.045f, 0.050f, 0.060f};
    tp.rimNight = 0.06f, tp.glowNight = 0.06f;
    tp.footLift = 0.25f;
    tp.lightsLin = 0.15f;
#ifdef GLOBE_TUNE
    globeTune(tp);
#endif
    // Level 1's brightest light texels are capped at code 155 (tools/gen_earth.py's FAR_LIGHTS_CAP) so
    // that its gain can't take a town past full scale - the lights' screen blend rolls
    // off only while lg <= 1. The curve above lifts code 155 from 0.369 to 0.406: the gain is held to
    // what keeps it at 1 (2.47 where it was 2.7).
    if (level) {
        const float q = 155.0f / 255.0f;
        tp.lightGain = std::min(tp.lightGain, 1.0f / (q * (tp.lightsLin + (1.0f - tp.lightsLin) * q)));
    }
    // The clouds (docs/CLOUDS.md 6): the cloud map's level with the texture level's N, so that the
    // texture fetch's place and weights index it; with the texture on level 0, level 1 for the rays
    // near the limb, which needs level 1's N a quarter of level 0's. A map that doesn't fit: none.
    tp.cloud = tp.cloudFar = nullptr;
    const uint8_t *c0, *c1;
    int n0, n1;
    int32_t fb0, fb1;
    if (st.clouds && kernels::cloudLevel(st.clouds, 0, c0, n0, fb0) && kernels::cloudLevel(st.clouds, 1, c1, n1, fb1) &&
        n1 * 4 == n0 && (level ? n1 : n0) == tp.n) {
        tp.cloud = level ? c1 : c0;
        tp.cloudFaceBytes = level ? fb1 : fb0;
        tp.cloudRowBytes = (level ? n1 : n0) + 2;
        if (!level) tp.cloudFar = c1, tp.cloudFarFaceBytes = fb1, tp.cloudFarRowBytes = n1 + 2;
        // A ray tn (in |d|) along lands tn rayAngle / cos(view to ground) from the next, along the view
        // (stereographic: |d| cancels); far past cloudFarTexels level-0 texels: tn^2 > K (1 - edge).
        const float far = st.cloudFarTexels * texel0 / std::max(rayAngle, 1e-9f);
        tp.cloudFarK = far * far;
        tp.cloudTab = kernels::cloudTable();
        tp.cloudGain = std::min(1.0f, std::max(0.0f, st.cloudOpacity));
        tp.flags |= kernels::kTexClouds | (st.cloudShadows ? kernels::kTexShadows : 0u);
        // The look (tools/preview_clouds.py's).
        tp.cloudLift = 0.055f;
        tp.cloudDiffuseMin = 0.52f, tp.cloudDiffuseMax = 1.0f, tp.cloudDiffuseSd = 0.45f, tp.cloudSunsetW = 5.0f;
        tp.cloudDay = {0.97f, 0.98f, 1.00f};
        tp.cloudSunset = {1.00f, 0.76f, 0.58f};
        tp.cloudNight = {0.048f, 0.054f, 0.074f};
        tp.cloudLightsThrough = 0.5f;
        tp.cloudHeight = 7.0f / kEarthRadiusKm, tp.cloudShadowMax = 60.0f / kEarthRadiusKm;
        tp.cloudShadow = 0.55f, tp.cloudEmboss = 1.6f;
#ifdef GLOBE_TUNE
        globeTuneClouds(tp);
#endif
    }
    return true;
}

// The rays' spacing on the ground nearest the eye (Earth radii) for rays S pixels apart.
float raySpacing(const Camera& cam, int S) { return (length(cam.eye) - 1.0f) * (float)S / cam.focal; }

// --- Space and the shaded Earth -----------------------------------------------------------
static_assert(EarthScratch::kWork4 == kernels::kWork4, "EarthScratch::work4 holds blockRow4's work");
// The frame's shading constants, and each row's (kernels::ShadeParams), with the glow's
// outline for the spans.
struct EarthPass {
    kernels::ShadeParams p;
    // p's shading set-up (kernels::prepareShade() once the texture's look is in p.tex): the band's, on
    // drawSpaceAndEarth()'s stack (prepareEarth() makes an EarthPass without one).
    kernels::ShadePrep* prep = nullptr;
    ScreenCircle glow;
    float inv2F, cx, cy;
    Vec3f up;

    EarthPass(const Scene& s, const Camera& cam, const Style& st) {
        p.E = cam.eye;
        const float rg = glowRadius(cam, st);
        p.K1 = dot(cam.eye, cam.eye) - 1.0f;
        p.invGlow = 1.0f / (rg * rg - 1.0f);
        glow = sphereOutline(cam, rg);
        p.right2 = cam.right * 2.0f;
        p.fwd = cam.fwd;
        p.eR = dot(cam.eye, p.right2);
        p.eF = dot(cam.eye, cam.fwd);
        p.sun = s.sun;
        p.satDir = normalize(s.sat);
        p.cosFoot = s.satValid && st.footprintFill ? 1.0f / std::max(1.0f, length(s.sat)) : 2.0f;
        p.tw = std::sin(st.terminatorDeg * kDeg);
        p.invTw = 0.5f / std::max(p.tw, 1e-4f);
        p.landScale = st.land ? 1.0f / 65536.0f : 0.0f;
        auto steps = [](uint32_t c) {
            const Rgb v = rgb(c);
            return kernels::Steps{v.r * (31.0f / 255), v.g * (63.0f / 255), v.b * (31.0f / 255)};
        };
        auto minus = [](kernels::Steps a, kernels::Steps b) { return kernels::Steps{a.r - b.r, a.g - b.g, a.b - b.b}; };
        p.nO = steps(st.oceanNight);
        p.dN = minus(steps(st.landNight), p.nO);
        p.dO = steps(st.oceanDay);
        p.dD = minus(steps(st.landDay), p.dO);
        p.atm = steps(st.atmosphere);
        p.space = steps(st.space);
        p.footAdd = {4 * 31.0f / 255, 5 * 63.0f / 255, 6 * 31.0f / 255};
        inv2F = 0.5f / cam.focal;
        cx = cam.cx;
        cy = cam.cy;
        up = cam.up;
    }

    float u(float x) const { return (x - cx) * inv2F; }

    // Sets up the row at screen height y; returns the span [x0, x1] (within [xmin, xmax])
    // inside the glow's outline, false when there is none.
    bool row(float y, float xmin, float xmax, float& x0, float& x1) {
        const float v = (cy - y) * inv2F;
        p.v2 = v * v;
        p.A = p.fwd * (1.0f - p.v2) + up * (2.0f * v);
        p.eA = dot(p.E, p.A);
        if (glow.r < 0) return false;
        const float dy = y - glow.y, h = glow.r * glow.r - dy * dy;
        if (h <= 0) return false;
        const float w = std::sqrt(h);
        x0 = std::max(xmin, glow.x - w);
        x1 = std::min(xmax, glow.x + w);
        return x0 < x1;
    }
};

// The grid spacing for the Earth: the style's, or (0) the smallest of 1, 2 and 4 that keeps
// the samples (the disc and its glow, area / S^2) within the style's limit.
int blockSize(const Camera& cam, const Style& st) {
    if (st.shadeStep > 0) return st.shadeStep >= 4 ? 4 : st.shadeStep;
    const ScreenCircle c = sphereOutline(cam, glowRadius(cam, st));
    const float rad = std::min(c.r, 4096.0f);
    const float area = std::min(kPi * rad * rad, (float)cam.width * cam.height);
    int S = 1;
    while (S < 4 && area > (float)st.maxEarthSamples * S * S) S *= 2;
    return S;
}

// Every pixel shaded on its own, or one colour per S x S block (the style's blend off,
// shadeStep 3, or a frame too wide for the grid), dithered block by block.
void earthBlocks(EarthPass& ep, const Canvas& cv, uint16_t bg, PageMemory* mem, int S, int rowBegin, int rowEnd,
                 uint32_t& samples) {
    const int W = cv.w, H = std::min(cv.h, rowEnd);
    const float halfS = 0.5f * S;
    const int blocks = (W + S - 1) / S;
    constexpr int kChunk = 64;
    int16_t cr[kChunk], cg[kChunk], cb[kChunk];
    int y0 = std::max(0, rowBegin);
    y0 = (y0 + S - 1) / S * S;  // a block row belongs to the band holding its first row
    for (; y0 < H; y0 += S) {
        const int rows = std::min(S, cv.h - y0);
        float xl = 0, xr = 0;
        int bxa = 0, bxb = 0;
        if (ep.row(y0 + halfS, 0, (float)W, xl, xr)) {
            bxa = std::max(0, (int)std::ceil((xl - halfS) / S));
            bxb = std::min(blocks, (int)std::floor((xr - halfS) / S) + 1);
            if (bxb < bxa) bxb = bxa;
        }
        const int pa = std::min(W, bxa * S), pb = std::min(W, bxb * S);
        for (int r = 0; r < rows; ++r) fillSides(cv, mem, y0 + r, pa, pb, bg);
        EarthKeep keep;
        int s0 = bxb, s1 = bxb;  // the blocks under a cover: not drawn
        if (mem && mem->covers && bxb > bxa) keep.blocks(*mem, cv, y0, rows, S, bxa, bxb, s0, s1);
        const uint8_t* th = kBayer[(y0 / S) & 3];
        for (int c0 = bxa; c0 < bxb; c0 += kChunk) {
            const int n = std::min(kChunk, bxb - c0);
            kernels::shadeRow(*ep.prep, ep.p, ep.u(c0 * S + halfS), S * ep.inv2F, n, cr, cg, cb);
            for (int i = 0; i < n; ++i) {
                if (c0 + i >= s0 && c0 + i < s1) continue;
                const int t = th[(c0 + i) & 3] << 2;  // sixteenths into the 64ths of the samples
                const uint16_t v = cv.enc((uint16_t)((((cr[i] + t) >> 6) << 11) | (((cg[i] + t) >> 6) << 5) |
                                                     ((cb[i] + t) >> 6)));
                const int px0 = (c0 + i) * S, m = std::min(S, W - px0);
                for (int r = 0; r < rows; ++r) {
                    uint16_t* row = cv.row(y0 + r) + px0;
                    for (int k = 0; k < m; ++k) row[k] = v;
                }
            }
        }
        keep.put();
        samples += (uint32_t)(bxb - bxa);
    }
}

// The texture's per-pixel detail (kernels::detailBlocks, docs/EARTH_TEXTURE.md 6.2) over a block
// row's pixel rows r0 .. r0 + rows - 1 (S = 4), after the blend drew them from the columns at
// cols (channel c of pixel row r, column bx - colBase, at cols + c chanStride + r rowStride): its
// blocks with all four rays on one face, by day (their shares m summing to kDetailMinM or more),
// wholly inside the frame, where the rays along the block's top or left edge are spanMin 32nds of
// a texel apart or more (a texel smaller than Style::earthDetailPx pixels). Each block's place on
// the face and the rays' green, bilinear at the pixels' centres (k + 1/2, r + 1/2) / 4: v(k, r) 64
// = 64 TL + 8 (TR - TL)(2k + 1) + 8 (BL - TL)(2r + 1) + X (2k + 1)(2r + 1), X = BR - BL - TR + TL,
// as a + r ar + k (ak + r akr) - rounded to whole 32nds for the place, exact for the green.
constexpr int kDetailMinM = 16;
static_assert(sizeof(EarthScratch::Row::tex) >= EarthScratch::kTexCols * sizeof(kernels::TexRay) &&
                  alignof(kernels::TexRay) <= alignof(uint16_t),
              "EarthScratch::Row::tex holds the rays' TexRay");
static_assert(sizeof(EarthScratch::detail) >= EarthScratch::kDetailChunk * sizeof(kernels::DetailBlock) &&
                  alignof(kernels::DetailBlock) <= alignof(int64_t),
              "EarthScratch::detail holds a chunk of DetailBlock");
// The clouds' light by the Sun's height (kernels::CloudLight), one for all the bands: made for the
// look when it isn't (prepareEarth(), or the first band to find it out of date: only safe one band at
// a time), read by every band after.
kernels::CloudLight g_cloudLight;
void cloudLightFor(kernels::ShadeParams& p) {
    kernels::cloudLight(p, g_cloudLight);
    p.tex.cloudLight = &g_cloudLight;
}
inline const kernels::TexRay* texRays(const EarthScratch::Row& gr) {
    return reinterpret_cast<const kernels::TexRay*>(gr.tex);
}
void earthDetail(const kernels::TexParams& tx, const EarthScratch::Row& top, const EarthScratch::Row& bot, int bxa,
                 int bxb, int width, int spanMin, const Canvas& cv, int y0, int r0, int rows, const int32_t* cols,
                 int chanStride, int rowStride, int colBase, EarthScratch& scratch) {
    const int lo = std::max(bxa, std::max(top.lo, bot.lo));
    const int hi = std::min(std::min(bxb, width / 4), std::min(top.hi, bot.hi) - 1);
    if (lo >= hi) return;
    kernels::DetailArgs a;
    a.blocks = reinterpret_cast<const kernels::DetailBlock*>(scratch.detail);
    kernels::DetailBlock* const buf = reinterpret_cast<kernels::DetailBlock*>(scratch.detail);
    a.n = 0;
    a.cols = cols, a.chanStride = chanStride, a.rowStride = rowStride;
    a.rowBytes = tx.rowBytes, a.stride = cv.stride, a.r0 = r0, a.rows = rows, a.swap = cv.swap ? 1 : 0;
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) a.th[r][k] = (kBayer[(y0 + r) & 3][k] << 10) + 8;
    const kernels::TexRay *T = texRays(top), *B = texRays(bot);
    uint16_t* const row0 = cv.row(y0);
    auto big = [spanMin](int d) { return (unsigned)(d + spanMin - 1) >= (unsigned)(2 * spanMin - 1); };  // |d| >= spanMin
    // Most blocks fail on their spread (the cheapest test, first); the top right ray is the next
    // block's top left.
    int pu = T[lo].iu, pv = T[lo].iv;
    for (int bx = lo; bx < hi; ++bx) {
        const int tu = pu, tv = pv;
        pu = T[bx + 1].iu, pv = T[bx + 1].iv;
        if (!big(pu - tu) && !big(pv - tv) && !big(B[bx].iu - tu) && !big(B[bx].iv - tv)) continue;
        const kernels::TexRay &tl = T[bx], &tr = T[bx + 1], &bl = B[bx], &br = B[bx + 1];
        if (tl.face == kernels::kNoFace || tl.face != tr.face || tl.face != bl.face || tl.face != br.face) continue;
        const int msum = tl.m + tr.m + bl.m + br.m;
        if (msum < kDetailMinM) continue;
        kernels::DetailBlock& d = buf[a.n++];
        d.face = tx.level + (size_t)(tl.face >> 2) * tx.faceBytes;
        d.px = row0 + 4 * bx;
        d.col = bx - colBase;
        d.m = (msum + 2) >> 2;
        auto coef = [](int TL, int TR, int BL, int BR, int one, int32_t& v, int32_t& vk, int32_t& vr, int32_t& vkr) {
            const int32_t X = BR - BL - TR + TL;
            const int32_t s0 = 64 * TL + 8 * (TR - TL) + 8 * (BL - TL) + X, sr = 16 * (BL - TL) + 2 * X;
            const int32_t k0 = 16 * (TR - TL) + 2 * X, kr = 4 * X;
            if (one == 1) {  // to whole units, nearest
                v = (s0 + 32) >> 6, vr = (sr + 32) >> 6, vk = (k0 + 32) >> 6, vkr = (kr + 32) >> 6;
            } else {  // the green in 2^-15 of a step (TexRay::g 2^-5): exact
                v = 16 * s0, vr = 16 * sr, vk = 16 * k0, vkr = 16 * kr;
            }
        };
        coef(tl.iu, tr.iu, bl.iu, br.iu, 1, d.iu, d.iuK, d.iuR, d.iuKR);
        coef(tl.iv, tr.iv, bl.iv, br.iv, 1, d.iv, d.ivK, d.ivR, d.ivKR);
        coef(tl.g, tr.g, bl.g, br.g, 1024, d.y, d.yK, d.yR, d.yKR);
        if (a.n == EarthScratch::kDetailChunk) {
            kernels::detailBlocks(a);
            a.n = 0;
        }
    }
    if (a.n) kernels::detailBlocks(a);
}

// The grid: rays every S pixels (S = 2 or 4) at the corners of S x S blocks, each pixel then
// the bilinear blend of its block's corners, dithered. Corners off the Earth and its glow
// are space, so the limb and the glow's edge come out antialiased.
void earthGrid(EarthPass& ep, const Canvas& cv, uint16_t bg, PageMemory* mem, int S, int rowBegin, int rowEnd,
               EarthScratch& scratch, uint32_t& samples, float detailPx) {
    const int W = cv.w, H = std::min(cv.h, rowEnd);
    const int shift = S == 2 ? 1 : 2;
    const int cols = W / S + 2;  // corners 0 .. ceil(W / S)
    const int blocks = (W + S - 1) / S;
    const int16_t spR = (int16_t)(ep.p.space.r * 64), spG = (int16_t)(ep.p.space.g * 64),
                  spB = (int16_t)(ep.p.space.b * 64);
    using Row = EarthScratch::Row;
    // The texture's per-pixel detail: S = 4, its rays' places kept (Row::tex).
    const bool detail = ep.p.tex.level && S == 4 && detailPx > 0 && cols <= EarthScratch::kTexCols;
    const int spanMin = detail ? std::max(1, (int)std::ceil(128.0f / detailPx)) : 0;
    // A grid row: its rays where they meet the glow's sphere, space either side.
    auto fill = [&](Row& gr, int gy) {
        float xl, xr;
        gr.lo = gr.hi = 0;
        if (ep.row((float)(gy * S), 0, (float)(cols - 1) * S, xl, xr)) {
            gr.lo = std::max(0, (int)std::ceil(xl / S));
            gr.hi = std::min(cols, (int)std::floor(xr / S) + 1);
            if (gr.hi < gr.lo) gr.hi = gr.lo;
        }
        const int n = gr.hi - gr.lo;
        if (n > 0)
            kernels::shadeRow(*ep.prep, ep.p, ep.u((float)(gr.lo * S)), S * ep.inv2F, n, gr.r + gr.lo, gr.g + gr.lo, gr.b + gr.lo,
                               detail ? reinterpret_cast<kernels::TexRay*>(gr.tex) + gr.lo : nullptr);
        samples += (uint32_t)n;
    };
    auto pad = [&](Row& gr, int lo, int hi) {  // space at [lo, hi) outside the row's own rays
        auto put = [&](int a, int b) {
            for (int gx = a; gx < b; ++gx) gr.r[gx] = spR, gr.g[gx] = spG, gr.b[gx] = spB;
        };
        if (gr.lo >= gr.hi) {
            put(lo, hi);
        } else {
            put(lo, std::min(hi, gr.lo));
            put(std::max(lo, gr.hi), hi);
        }
    };

    // S = 4: each block row in one call (kernels::blockRow4); the dither rows are kBayer's 0-3,
    // the block rows starting at multiples of 4. Else row by row.
    const bool rows4 = S == 4 && W <= kernels::kMaxWidth4;
    int32_t th4[4][8];
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 8; ++k) th4[r][k] = (kBayer[r][k & 3] << 10) + 8;
    int by = (std::max(0, rowBegin) + S - 1) / S;  // block rows belong to the band holding their first row
    Row* top = &scratch.rows[0];
    Row* bot = &scratch.rows[1];
    if (by * S < H) fill(*top, by);
    for (; by * S < H; ++by) {
        fill(*bot, by + 1);
        // Blocks with a corner on the Earth or its glow.
        const int lo = std::min(top->lo == top->hi ? cols : top->lo, bot->lo == bot->hi ? cols : bot->lo);
        const int hi = std::max(top->hi, bot->hi);
        int bxa = 0, bxb = 0;
        if (lo < hi) {
            bxa = std::max(0, lo - 1);
            bxb = std::min(blocks, hi);
            pad(*top, bxa, bxb + 1);
            pad(*bot, bxa, bxb + 1);
        }
        const int pa = std::min(W, bxa * S), pb = std::min(W, bxb * S);
        const int y0 = by * S, rows = std::min(S, cv.h - y0);
        if (rows4) {
            for (int r = 0; r < rows; ++r) fillSides(cv, mem, y0 + r, pa, pb, bg);
            if (bxb > bxa) {
                EarthKeep keep;
                int s0 = bxb, s1 = bxb;  // the blocks under a cover: not drawn
                if (mem && mem->covers) keep.blocks(*mem, cv, y0, rows, 4, bxa, bxb, s0, s1);
                // Blocks [a, b): the kernel's work then holds their columns, from a, for the detail.
                auto draw = [&](int a, int b) {
                    if (b <= a) return;
                    kernels::blockRow4(top->r, bot->r, EarthScratch::kCols, a, b, W, rows, th4, cv.swap, cv.row(y0),
                                       cv.stride, scratch.work4);
                    if (detail)
                        earthDetail(ep.p.tex, *top, *bot, a, b, W, spanMin, cv, y0, 0, rows,
                                    kernels::rows4Cols(scratch.work4), 4 * kernels::kWorkCols4, kernels::kWorkCols4, a,
                                    scratch);
                };
                draw(bxa, s0);
                draw(s1, bxb);
                keep.put();
            }
            std::swap(top, bot);
            continue;
        }
        for (int r = 0; r < rows; ++r) {
            uint16_t* row = cv.row(y0 + r);
            fillSides(cv, mem, y0 + r, pa, pb, bg);
            if (bxb <= bxa) continue;
            const int fy = ((2 * r + 1) << 7) >> shift;  // the row's centre, 0..256
            const int n = bxb + 1 - bxa;
            kernels::lerpColumns(top->r + bxa, bot->r + bxa, fy, n, scratch.r + bxa);
            kernels::lerpColumns(top->g + bxa, bot->g + bxa, fy, n, scratch.g + bxa);
            kernels::lerpColumns(top->b + bxa, bot->b + bxa, fy, n, scratch.b + bxa);
            // Thresholds in the blend's units (14 bits of fraction), twice over so that a
            // block can index from x & 3; plus a little so that rounding never takes a
            // channel below zero.
            const uint8_t* thr = kBayer[(y0 + r) & 3];
            int32_t th[8];
            for (int k = 0; k < 8; ++k) th[k] = (thr[k & 3] << 10) + 8;
            EarthKeep keep;
            int s0 = bxb, s1 = bxb;  // the blocks under a cover: not drawn
            if (mem && mem->covers) keep.blocks(*mem, cv, y0 + r, 1, S, bxa, bxb, s0, s1);
            auto draw = [&](int a, int b) {
                if (b <= a) return;
                kernels::expandRow565(scratch.r, scratch.g, scratch.b, S, a, b, W, th, cv.swap, row);
                if (detail)
                    earthDetail(ep.p.tex, *top, *bot, a, b, W, spanMin, cv, y0, r, 1, scratch.r, EarthScratch::kCols, 0,
                                0, scratch);
            };
            draw(bxa, s0);
            draw(s1, bxb);
            keep.put();
        }
        std::swap(top, bot);
    }
}

void drawSpaceAndEarth(const Scene& s, const Camera& cam, const Style& st, const Canvas& cv, PageMemory* mem,
                       int rowBegin, int rowEnd, EarthScratch* scratch, uint32_t& samples) {
    EarthPass ep(s, cam, st);
    const uint16_t bg = cv.enc(to565(st.space));
    PageMemory* m = nullptr;
    if (memoryReady(mem, cv)) {
        if (mem->bg == bg) {
            m = mem;
        } else {  // drawn in another colour than prepareMemory() was told: these rows known for nothing
            for (int y = std::max(0, rowBegin); y < std::min(cv.h, rowEnd); ++y) mem->clean[y] = 0, mem->held[y] = 0;
        }
    }
    const int S = blockSize(cam, st);
    int level;
    if (!earthLevel(st.earth, raySpacing(cam, S), (float)S / cam.focal, st, ep.p.tex, level)) ep.p.tex.level = nullptr;
    if (ep.p.tex.level && ep.p.tex.cloud) cloudLightFor(ep.p);
    kernels::ShadePrep prep;  // the band's shading set-up, once (the rows' own fields per span)
    kernels::prepareShade(ep.p, prep);
    ep.prep = &prep;
    if (st.blend && (S == 2 || S == 4) && cv.w / S + 2 <= EarthScratch::kCols) {
        static EarthScratch shared;
        earthGrid(ep, cv, bg, m, S, rowBegin, rowEnd, scratch ? *scratch : shared, samples, st.earthDetailPx);
    } else {
        earthBlocks(ep, cv, bg, m, S, rowBegin, rowEnd, samples);
    }
}

// --- Stars ------------------------------------------------------------------------------------
struct Star {
    Vec3f dir;  // in the sky's (TEME-like) frame
    float level;
};
constexpr int kStars = 1400;

const Star* starField() {
    // Decorative: an even scatter with a few bright ones, fixed for good (an LCG).
    static Star stars[kStars];
    static bool made = false;
    if (!made) {
        uint32_t seed = 0x2545F491u;
        auto rnd = [&seed]() {
            seed = seed * 1664525u + 1013904223u;
            return (float)(seed >> 8) * (1.0f / 16777216.0f);
        };
        for (auto& st : stars) {
            const float z = rnd() * 2 - 1, a = rnd() * 2 * kPi, r = std::sqrt(1 - z * z);
            st.dir = {r * std::cos(a), r * std::sin(a), z};
            const float u = rnd();
            st.level = 0.12f + 0.88f * u * u * u * u;
        }
        made = true;
    }
    return stars;
}

void drawStars(const Scene& s, const Camera& cam, const Style& st, Emitter& em) {
    const Canvas& cv = em.cv;
    const Star* stars = starField();
    const float cg = std::cos(s.gmstRad), sg = std::sin(s.gmstRad);
    const Vec3f E = cam.eye;
    const float rg = glowRadius(cam, st);
    const float Kg = dot(E, E) - rg * rg;
    const float f2 = 2 * cam.focal;
    for (int i = 0; i < kStars; ++i) {
        const Vec3f t = stars[i].dir;
        const Vec3f d = {t.x * cg + t.y * sg, -t.x * sg + t.y * cg, t.z};  // as temeToEcef
        const float den = 1.0f + dot(d, cam.fwd);                           // stereographic
        if (den < 0.1f) continue;
        const float e = dot(E, d);
        if (e < 0 && e * e >= Kg) continue;  // behind the Earth or its glow
        const float sx = cam.cx + f2 * dot(d, cam.right) / den;
        const float sy = cam.cy - f2 * dot(d, cam.up) / den;
        if (sx < 0 || sy < 0 || sx >= cv.w || sy >= cv.h) continue;
        em.dot((int)sx, (int)sy, stars[i].level * 0.8f);
    }
}

// --- Lines on the sphere --------------------------------------------------------------------
struct SphereLiner {
    const Camera& cam;
    Emitter& em;
    uint16_t color;
    float alpha, width;
    uint32_t* segments;
    // Faded by day (the Earth texture's lines): over the terminator's band, as the shading's day
    // colours come in, the alpha goes to dayShare of itself; or by night (nightShare: the footprint's
    // outline over the dark night side). sun null: no fade.
    const Vec3f* sun = nullptr;
    float dayShare = 1, nightShare = 1, invTw = 0;

    float height(Vec3f p) const { return dot(p, cam.eye) - 1.0f; }  // > 0: faces the eye

    // The alpha of the piece from p to q: the shading's terminator (smooth(sd / 2 tw + 1/2)) at its
    // middle.
    float alphaOf(Vec3f p, Vec3f q) const {
        if (!sun) return alpha;
        const float t = clamp01(0.5f * dot(p + q, *sun) * invTw + 0.5f);
        const float k = t * t * (3.0f - 2.0f * t);
        if (nightShare < 1) return alpha * (nightShare + (1.0f - nightShare) * k);
        return alpha * (1.0f - k * (1.0f - dayShare));
    }

    // Projected and drawn, halved on the sphere while it is long on the screen (the lens
    // bends straight lines, most of all close to the eye).
    void draw(Vec3f p, Vec3f q, float xp, float yp, float xq, float yq, int depth) const {
        const float dx = xq - xp, dy = yq - yp;
        if (depth < 5 && dx * dx + dy * dy > 48.0f * 48.0f) {
            const Vec3f m = normalize(p + q);
            float xm, ym;
            if (project(cam, m, xm, ym)) {
                draw(p, m, xp, yp, xm, ym, depth + 1);
                draw(m, q, xm, ym, xq, yq, depth + 1);
                return;
            }
        }
        em.line(xp, yp, xq, yq, color, alphaOf(p, q), width);
        ++*segments;
    }

    void piece(Vec3f p, Vec3f q) const {
        const float hp = height(p), hq = height(q);
        constexpr float kEps = -1e-5f;  // keeps points exactly on the horizon (the footprint)
        if (hp < kEps && hq < kEps) return;
        if (hp < kEps) p = normalize(p + (q - p) * (hp / (hp - hq)));
        else if (hq < kEps) q = normalize(p + (q - p) * (hp / (hp - hq)));
        float xp, yp, xq, yq;
        if (!project(cam, p, xp, yp) || !project(cam, q, xq, yq)) return;
        // Both off the same side of the screen: nothing to draw.
        const float m = 4 * width + 64;
        const Canvas& cv = em.cv;
        if ((xp < -m && xq < -m) || (yp < -m && yq < -m) || (xp > cv.w + m && xq > cv.w + m) ||
            (yp > cv.h + m && yq > cv.h + m))
            return;
        draw(p, q, xp, yp, xq, yq, 0);
    }

    // A great-circle segment between two unit vectors, in pieces of at most 2.5 degrees.
    void segment(Vec3f a, Vec3f b) const {
        const float c = dot(a, b);
        constexpr float kCosStep = 0.99904822f;  // cos(2.5 degrees)
        if (c >= kCosStep) {
            piece(a, b);
            return;
        }
        if (height(a) < -0.5f && height(b) < -0.5f) return;  // both well round the back
        int n = (int)std::ceil(std::acos(std::max(-1.0f, c)) / (2.5f * kDeg));
        if (n > 72) n = 72;
        Vec3f prev = a;
        for (int i = 1; i <= n; ++i) {
            const Vec3f next = i == n ? b : normalize(a + (b - a) * ((float)i / n));
            piece(prev, next);
            prev = next;
        }
    }
};

struct Graticule {
    static constexpr int kStep = 3;  // degrees between points
    static constexpr int kMeridianPts = 180 / kStep + 1, kParallelPts = 360 / kStep + 1;
    Vec3f meridians[12][kMeridianPts];
    Vec3f parallels[5][kParallelPts];
    Graticule() {
        for (int m = 0; m < 12; ++m)
            for (int i = 0; i < kMeridianPts; ++i) meridians[m][i] = fromLatLon(-90.0f + i * kStep, m * 30.0f);
        for (int p = 0; p < 5; ++p)
            for (int i = 0; i < kParallelPts; ++i) parallels[p][i] = fromLatLon(-60.0f + p * 30.0f, i * kStep);
    }
};

const Graticule& graticule() {
    static const Graticule g;
    return g;
}

constexpr int kFootprintPts = 144;

uint32_t nowUs() {
    using namespace std::chrono;
    return (uint32_t)duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

// --- The satellite -----------------------------------------------------------------------------
// Whether the Earth hides a point from the eye.
bool behindEarth(const Camera& cam, Vec3f p) {
    const Vec3f ds = p - cam.eye;
    const float dist = length(ds);
    if (dist < 1e-6f) return false;
    const Vec3f d = ds * (1.0f / dist);
    const float e = dot(cam.eye, d), D = e * e - (dot(cam.eye, cam.eye) - 1.0f);
    return D > 0 && e < 0 && (-e - std::sqrt(D)) < dist;
}

// The satellite's local axes: along its track, across it, and up from the Earth.
void satAxesOf(Vec3f sat, Vec3f vel, Vec3f& along, Vec3f& across, Vec3f& up) {
    up = normalize(sat);
    along = vel - up * dot(vel, up);
    if (length(along) < 1e-4f) along = cross(Vec3f{0, 0, 1}, up);
    if (length(along) < 1e-4f) along = Vec3f{1, 0, 0};
    along = normalize(along);
    across = cross(along, up);
}
void satAxes(const Scene& s, Vec3f& along, Vec3f& across, Vec3f& up) { satAxesOf(s.sat, s.satVel, along, across, up); }

// The chase view's model, flat-shaded, lit by the Sun (dim in the Earth's shadow): boxes and
// flat panels, drawn far side first. Its size is a symbol's (a fixed share of the distance from
// the eye), not the satellite's own. Three: a generic satellite (a body and two wings on a truss
// across the track); the ISS (its truss across the track with four pairs of gold arrays at each
// end, the modules along the track, white radiators); Tiangong (the T of Tianhe along the track
// and the two labs across it, a large blue pair of arrays at each lab's end, a ship docked aft).
// Arrays turn about the axis they hang from to face the Sun, as the real ones track it.
// What the model needs of a Scene (sat, satVel, sun, satSunlit, satModel): the splash draws one
// with no Scene (drawModelAt), and a Scene is 8 KB.
struct ModelPose {
    Vec3f sat, vel, sun;
    bool sunlit;
    uint8_t model;
};
void drawSatelliteModel(const ModelPose& s, const Camera& cam, Emitter& em) {
    Vec3f al, ac, up;
    satAxesOf(s.sat, s.vel, al, ac, up);
    const Vec3f C = s.sat;
    const float b = 0.025f * length(C - cam.eye);
    const Vec3f sun = s.sun;
    const float ambient = 0.22f;
    auto shade = [&](Vec3f n) {  // n faces the eye
        return s.sunlit ? ambient + (1 - ambient) * std::max(0.0f, dot(n, sun)) : ambient * 0.8f;
    };

    struct Face {
        Vec3f v[4];
        Vec3f n;
        Rgb colour;
        bool panel;
        float depth;
    };
    // Static, not on the stack: 32 faces are 2.5 KB, and the Tab5's loop task, which builds the
    // overlay (GlobeScreen: core 1 only), has about 2 KB to spare (on its stack they overflowed
    // it, 29 Nov). The ISS takes 22, Tiangong 21.
    constexpr int kMaxFaces = 32;
    static Face faces[kMaxFaces];
    int nf = 0;
    // A box: its centre and three half-extent vectors (at right angles); the faces towards the eye.
    auto box = [&](Vec3f c, Vec3f hx, Vec3f hy, Vec3f hz, Rgb colour) {
        const Vec3f ax[3] = {hx, hy, hz};
        for (int k = 0; k < 3; ++k)
            for (int sgn = -1; sgn <= 1; sgn += 2) {
                if (nf >= kMaxFaces) return;
                const Vec3f n = normalize(ax[k]) * (float)sgn;
                const Vec3f fc = c + ax[k] * (float)sgn;
                if (dot(n, cam.eye - fc) <= 0) continue;  // facing away
                const Vec3f a = ax[(k + 1) % 3], d = ax[(k + 2) % 3];
                Face& f = faces[nf++];
                f.v[0] = fc - a - d, f.v[1] = fc + a - d, f.v[2] = fc + a + d, f.v[3] = fc - a + d;
                f.n = n, f.colour = colour, f.panel = false;
            }
    };
    // A flat panel: its centre, half its length and half its width (vectors), its normal; seen
    // from either side.
    auto panel = [&](Vec3f c, Vec3f hl, Vec3f hw, Vec3f n, Rgb colour, bool cells) {
        if (nf >= kMaxFaces) return;
        Face& f = faces[nf++];
        f.v[0] = c - hl - hw, f.v[1] = c + hl - hw, f.v[2] = c + hl + hw, f.v[3] = c - hl + hw;
        f.n = dot(n, cam.eye - c) >= 0 ? n : n * -1.0f;
        f.colour = colour, f.panel = cells;
    };
    // An array's normal when it turns about `axis` to face the Sun, and the direction it spreads
    // in (in its plane, square to the axis).
    auto sunFacing = [&](Vec3f axis, Vec3f& n, Vec3f& spread) {
        n = sun - axis * dot(sun, axis);
        n = length(n) > 1e-3f ? normalize(n) : up;
        spread = cross(n, axis);
    };

    if (s.model == kModelIss) {
        // Metres times u: the truss, 110 m, spans 8.8 b, the largest of the three (it is).
        const float u = 0.08f * b;
        const Rgb truss = rgb(0xaab0b8), module = rgb(0xe6e9ed), gold = rgb(0xc8953c), radiator = rgb(0xf2f4f6);
        box(C, ac * (55 * u), al * (1.6f * u), up * (1.6f * u), truss);
        // The modules along the track: the US segment forward, the Russian aft, Kibo and Columbus
        // across at the front.
        box(C + al * (8 * u), al * (16 * u), ac * (2.2f * u), up * (2.2f * u), module);
        box(C - al * (22 * u), al * (14 * u), ac * (2.0f * u), up * (2.0f * u), module);
        box(C + al * (20 * u), ac * (11 * u), al * (2.2f * u), up * (2.2f * u), module);
        // The radiators: hanging below the truss either side of the middle.
        for (int sgn = -1; sgn <= 1; sgn += 2)
            panel(C + ac * (22 * u * sgn) - up * (10 * u), up * (8 * u), ac * (4 * u), al, radiator, false);
        // The arrays: at each end, two places along the truss, a wing either way from it.
        Vec3f n, spread;
        sunFacing(ac, n, spread);
        for (int sgn = -1; sgn <= 1; sgn += 2)
            for (float at : {38.0f, 50.0f})
                for (int way = -1; way <= 1; way += 2)
                    panel(C + ac * (at * u * sgn) + spread * (19 * u * way), spread * (16 * u), ac * (5.5f * u), n, gold,
                          true);
    } else if (s.model == kModelTiangong) {
        // Metres times u: the labs' arrays, tip to tip about 58 m, span about 5.8 b.
        const float u = 0.1f * b;
        const Rgb module = rgb(0xe2e5e9), blue = rgb(0x3f63a8), ship = rgb(0xc9ccd0);
        box(C, al * (1.6f * u), ac * (1.6f * u), up * (1.6f * u), module);                      // the node
        box(C - al * (9 * u), al * (7.5f * u), ac * (2.1f * u), up * (2.1f * u), module);       // Tianhe
        box(C - al * (21 * u), al * (4.5f * u), ac * (1.4f * u), up * (1.4f * u), ship);        // a ship aft
        for (int sgn = -1; sgn <= 1; sgn += 2)
            box(C + ac * (10.5f * u * sgn), ac * (8.9f * u), al * (2.1f * u), up * (2.1f * u), module);  // the labs
        Vec3f n, spread;
        sunFacing(ac, n, spread);
        for (int sgn = -1; sgn <= 1; sgn += 2)
            for (int way = -1; way <= 1; way += 2)
                panel(C + ac * (17.5f * u * sgn) + spread * (15 * u * way), spread * (13 * u), ac * (2.4f * u), n, blue, true);
        // Tianhe's own smaller pair, aft.
        Vec3f n2, spread2;
        sunFacing(al, n2, spread2);
        for (int way = -1; way <= 1; way += 2)
            panel(C - al * (13 * u) + spread2 * (8 * u * way), spread2 * (5.5f * u), al * (1.5f * u), n2, blue, true);
    } else {
        const Rgb body = rgb(0xdfe3e8), wing = rgb(0x3d6fb3);
        // The body: +-1.3 along, +-0.8 across and up.
        box(C, al * (1.3f * b), ac * (0.8f * b), up * (0.8f * b), body);
        // The wings: across the track 1.6 .. 5.6 either side, 1.1 wide, facing the Sun.
        Vec3f pn = sun - ac * dot(sun, ac);
        pn = length(pn) > 1e-3f ? normalize(pn) : up;
        const Vec3f w = cross(pn, ac) * (1.1f * b);
        for (int sgn = -1; sgn <= 1; sgn += 2)
            panel(C + ac * (3.6f * b * sgn), ac * (2.0f * b), w, pn, wing, true);
        // The truss, under everything.
        float x0, y0, x1, y1;
        if (project(cam, C - ac * (5.6f * b), x0, y0) && project(cam, C + ac * (5.6f * b), x1, y1))
            em.line(x0, y0, x1, y1, to565(0x8a96a3), 1.0f, 2.0f);
    }

    for (int i = 0; i < nf; ++i) {
        const Vec3f c = (faces[i].v[0] + faces[i].v[2]) * 0.5f;
        faces[i].depth = length(c - cam.eye);
    }
    for (int i = 1; i < nf; ++i)  // farthest first
        for (int j = i; j > 0 && faces[j - 1].depth < faces[j].depth; --j) std::swap(faces[j - 1], faces[j]);

    for (int i = 0; i < nf; ++i) {
        const Face& f = faces[i];
        float xs[4], ys[4];
        bool ok = true;
        for (int k = 0; k < 4 && ok; ++k) ok = project(cam, f.v[k], xs[k], ys[k]);
        if (!ok) continue;
        const float l = shade(f.n);
        const Rgb c = {f.colour.r * l, f.colour.g * l, f.colour.b * l};
        em.convex(xs, ys, 4, to565(c));
        if (f.panel) {
            // A frame and a centre line, lighter, as the cells' edges catch the light.
            const uint16_t edge = to565(Rgb{c.r * 1.5f + 30, c.g * 1.5f + 30, c.b * 1.5f + 30});
            for (int k = 0; k < 4; ++k) em.line(xs[k], ys[k], xs[(k + 1) % 4], ys[(k + 1) % 4], edge, 0.9f, 1.0f);
            em.line((xs[0] + xs[3]) * 0.5f, (ys[0] + ys[3]) * 0.5f, (xs[1] + xs[2]) * 0.5f, (ys[1] + ys[2]) * 0.5f, edge,
                    0.6f, 1.0f);
        }
    }
}

// The pulled-back marker in the satellite's view: a dot with wings across its track.
void drawSatelliteIcon(const Scene& s, const Camera& cam, Emitter& em, uint32_t colour, float x, float y) {
    float tx = 1, ty = 0, ax, ay;
    if (project(cam, s.sat + s.satVel * 0.02f, ax, ay)) {
        const float l = std::sqrt((ax - x) * (ax - x) + (ay - y) * (ay - y));
        if (l > 1e-4f) tx = (ax - x) / l, ty = (ay - y) / l;
    }
    const float px = -ty, py = tx;  // the panels lie across the track
    const uint16_t panel = to565(0x9ecbff);
    em.line(x - px * 12, y - py * 12, x + px * 12, y + py * 12, to565(0x101418), 0.6f, 6.0f);
    em.line(x - px * 11, y - py * 11, x - px * 4, y - py * 4, panel, 1.0f, 3.5f);
    em.line(x + px * 4, y + py * 4, x + px * 11, y + py * 11, panel, 1.0f, 3.5f);
    em.circle(x, y, 3.2f, to565(colour), 1.0f);
}

const Style& styleOr(const Style* style) {
    static const Style kDefault;
    return style ? *style : kDefault;
}
Canvas canvasOf(const Frame& f) {
    return Canvas{f.pixels, f.width, f.height, f.stride > 0 ? f.stride : f.width, f.swapBytes, 0, f.height};
}

}  // namespace

// --- Public -------------------------------------------------------------------------------
Vec3f fromLatLon(float latDeg, float lonDeg) {
    const float la = latDeg * kDeg, lo = lonDeg * kDeg;
    return {std::cos(la) * std::cos(lo), std::cos(la) * std::sin(lo), std::sin(la)};
}

void toLatLon(Vec3f d, float& latDeg, float& lonDeg) {
    latDeg = std::atan2(d.z, std::sqrt(d.x * d.x + d.y * d.y)) / kDeg;
    lonDeg = std::atan2(d.y, d.x) / kDeg;
}

void clampView(View& v) {
    if (!std::isfinite(v.yawDeg)) v.yawDeg = 0;
    if (!std::isfinite(v.pitchDeg)) v.pitchDeg = 0;
    if (!std::isfinite(v.zoom)) v.zoom = 1;
    if (v.mode == ViewMode::Chase) {
        // All the way round the satellite; from just below its level to nearly overhead.
        v.yawDeg = std::remainder(v.yawDeg, 360.0f);
        v.pitchDeg = std::max(kChaseMinPitchDeg, std::min(kChaseMaxPitchDeg, v.pitchDeg));
    } else {
        v.yawDeg = std::max(-kMaxPanDeg, std::min(kMaxPanDeg, v.yawDeg));
        v.pitchDeg = std::max(-kMaxPanDeg, std::min(kMaxPanDeg, v.pitchDeg));
    }
    v.zoom = std::max(kMinZoom, std::min(kMaxZoom, v.zoom));
}

namespace {
// The chase camera: behind and above the satellite, looking at it with the Earth below.
Camera chaseCamera(const Scene& s, const View& v, Camera c) {
    Vec3f al, ac, up;
    satAxes(s, al, ac, up);
    const float dist = kChaseDistance * v.zoom;
    const float az = v.yawDeg * kDeg, el = (kChaseBasePitchDeg + v.pitchDeg) * kDeg;
    const Vec3f off = al * (-std::cos(el) * std::cos(az)) + ac * (std::cos(el) * std::sin(az)) + up * std::sin(el);
    c.eye = s.sat + off * dist;
    const float r = length(c.eye);
    if (r < 1.002f) c.eye = c.eye * (1.002f / r);  // never under the ground
    // Aim a little below the satellite, so that it sits above the middle with the Earth under it.
    c.fwd = normalize(s.sat - up * (0.18f * dist) - c.eye);
    Vec3f u = up - c.fwd * dot(up, c.fwd);
    if (length(u) < 1e-3f) u = al - c.fwd * dot(al, c.fwd);
    c.up = normalize(u);
    c.right = cross(c.fwd, c.up);
    // About 100 degrees across a 16:9 screen.
    c.focal = 0.5f * std::min(c.width, c.height) / (2 * std::tan(0.5f * kChaseHalfFovDeg * kDeg));
    return c;
}
}  // namespace

Camera makeCamera(const Scene& s, const View& view, int width, int height) {
    View v = view;
    clampView(v);
    Camera c;
    c.width = width;
    c.height = height;
    c.cx = width * 0.5f;
    c.cy = height * 0.5f + v.shiftY;
    if (v.mode == ViewMode::Chase && s.satValid) return chaseCamera(s, v, c);

    Vec3f base = s.satValid ? s.sat : (s.hasHome ? s.home * 3.0f : Vec3f{3, 0, 0});
    float r = length(base);
    if (!(r > 1.0005f)) {  // never inside or on the Earth
        base = r > 0 ? base * (1.0005f / r) : Vec3f{1.0005f, 0, 0};
        r = 1.0005f;
    }
    c.eye = base * v.zoom;
    const Vec3f f0 = normalize(c.eye * -1.0f);
    // North up; over a pole, the direction of travel up instead.
    const Vec3f north = {0, 0, 1};
    Vec3f u0 = north - f0 * dot(north, f0);
    if (length(u0) < 1e-3f) {
        const Vec3f alt = s.satValid ? s.satVel : Vec3f{1, 0, 0};
        u0 = alt - f0 * dot(alt, f0);
        if (length(u0) < 1e-3f) u0 = Vec3f{0, 1, 0} - f0 * f0.y;
    }
    u0 = normalize(u0);
    const Vec3f r0 = cross(f0, u0);
    // Yaw about the up axis, then pitch about the turned right axis.
    const float cy = std::cos(v.yawDeg * kDeg), sy = std::sin(v.yawDeg * kDeg);
    const Vec3f f1 = f0 * cy + r0 * sy;
    c.right = r0 * cy - f0 * sy;
    const float cp = std::cos(v.pitchDeg * kDeg), sp = std::sin(v.pitchDeg * kDeg);
    c.fwd = f1 * cp + u0 * sp;
    c.up = u0 * cp - f1 * sp;
    // The disc fills 88% of the shorter side at zoom 1 and shrinks towards 60% of that.
    const float alpha = std::asin(1.0f / (r * v.zoom));
    const float target = 0.44f * std::min(width, height) * (0.6f + 0.4f / v.zoom);
    c.focal = target / (2 * std::tan(0.5f * alpha));
    return c;
}

Camera frameCamera(const Scene& s, const View& v, const Frame& f) {
    if (f.turn != 1 && f.turn != 3) return makeCamera(s, v, f.width, f.height);
    // The screen's camera (the frame's sides swapped), then its axes turned with the frame:
    // turn 1, frame x = screen y (right = -up), frame up = screen right; turn 3 the other way.
    Camera c = makeCamera(s, v, f.height, f.width);
    const Vec3f r = c.right, u = c.up;
    if (f.turn == 1) {
        c.right = u * -1.0f;
        c.up = r;
    } else {
        c.right = u;
        c.up = r * -1.0f;
    }
    c.width = f.width;
    c.height = f.height;
    c.cx = f.width * 0.5f;
    c.cy = f.height * 0.5f;
    return c;
}

void frameToScreen(const Frame& f, float fx, float fy, float& sx, float& sy) {
    if (f.turn == 1) sx = f.height - fy, sy = fx;
    else if (f.turn == 3) sx = fy, sy = f.width - fx;
    else sx = fx, sy = fy;
}
void screenToFrame(const Frame& f, float sx, float sy, float& fx, float& fy) {
    if (f.turn == 1) fx = sy, fy = f.height - sx;
    else if (f.turn == 3) fx = f.width - sy, fy = sx;
    else fx = sx, fy = sy;
}

bool project(const Camera& c, Vec3f p, float& sx, float& sy) {
    const Vec3f v = p - c.eye;
    const float n = length(v);
    const float den = n + dot(v, c.fwd);  // stereographic: 2F tan(theta / 2) off the axis
    if (!(den > 1e-3f * n)) return false;
    const float k = 2 * c.focal / den;
    sx = c.cx + k * dot(v, c.right);
    sy = c.cy - k * dot(v, c.up);
    return true;
}

bool facesEye(const Camera& c, Vec3f surface) { return dot(surface, c.eye) - 1.0f >= -1e-5f; }

float earthAngularRadius(const Camera& c) { return std::asin(std::min(1.0f, 1.0f / length(c.eye))); }

float discRadiusPx(const Camera& c) { return 2 * c.focal * std::tan(0.5f * earthAngularRadius(c)); }

bool screenToGlobe(const Camera& c, float sx, float sy, Vec3f& surface) {
    const float u = (sx - c.cx) / (2 * c.focal), v = (c.cy - sy) / (2 * c.focal);
    const Vec3f d = c.fwd * (1 - u * u - v * v) + c.right * (2 * u) + c.up * (2 * v);
    const float e = dot(c.eye, d), dd = dot(d, d);
    const float D = e * e - dd * (dot(c.eye, c.eye) - 1.0f);
    if (D < 0 || e >= 0) return false;
    const float t = (-e - std::sqrt(D)) / dd;
    surface = normalize(c.eye + d * t);
    return true;
}

void panByDrag(View& v, const Camera& c, float dxPx, float dyPx) {
    if (v.mode == ViewMode::Chase) {
        // Turn the camera round the satellite: a drag across the screen's height is 180 degrees.
        const float k = 180.0f / std::max(1, c.height);
        v.yawDeg -= dxPx * k;
        v.pitchDeg += dyPx * k;
    } else {
        v.yawDeg -= 2 * std::atan(dxPx / (2 * c.focal)) / kDeg;
        v.pitchDeg += 2 * std::atan(dyPx / (2 * c.focal)) / kDeg;
    }
    clampView(v);
}

void zoomByPinch(View& v, float scale) {
    if (scale > 0 && std::isfinite(scale)) v.zoom /= scale;
    clampView(v);
}

float footprintRadius(const Scene& s) { return std::acos(std::min(1.0f, 1.0f / length(s.sat))); }

int coastlineCount() { return kCoastLineCount; }
int coastlinePointCount() { return kCoastPointCount; }
int landAt(Vec3f dir) { return kernels::landBit(dir); }

uint32_t renderEarth(const Scene& s, const View& view, const Frame& f, int rowBegin, int rowEnd, const Style* style,
                     EarthScratch* scratch) {
    if (!f.pixels || f.width <= 0 || f.height <= 0) return 0;
    const Camera cam = frameCamera(s, view, f);
    uint32_t samples = 0;
    drawSpaceAndEarth(s, cam, styleOr(style), canvasOf(f), f.memory, rowBegin, rowEnd, scratch, samples);
    return samples;
}

void prepareEarth(const Scene& s, const View& view, const Frame& f, const Style* style) {
    const Style& st = styleOr(style);
    if (!f.pixels || f.width <= 0 || f.height <= 0 || !st.earth || !st.clouds) return;
    const Camera cam = frameCamera(s, view, f);
    EarthPass ep(s, cam, st);
    const int S = blockSize(cam, st);
    int level;
    if (earthLevel(st.earth, raySpacing(cam, S), (float)S / cam.focal, st, ep.p.tex, level) && ep.p.tex.cloud)
        cloudLightFor(ep.p);
}

void render(const Scene& s, const View& view, const Frame& f, RenderInfo* info, const Style* style) {
    RenderInfo local;
    RenderInfo& out = info ? *info : local;
    const uint32_t t0 = nowUs();
    const uint32_t samples = renderEarth(s, view, f, 0, f.height, style);
    const uint32_t t1 = nowUs();
    renderOverlay(s, view, f, &out, style);
    out.usEarth = t1 - t0;
    out.usTotal += out.usEarth;
    out.earthSamples = samples;
}

namespace {
// The overlay's pieces, in the order they are drawn, into the emitter: drawn at once or listed.
void overlayInto(const Scene& s, const View& view, const Frame& f, Emitter& em, RenderInfo& out, const Style& st) {
    out = RenderInfo();
    const uint32_t t0 = nowUs();
    View v = view;
    clampView(v);
    const Camera cam = frameCamera(s, v, f);
    const bool chase = v.mode == ViewMode::Chase && s.satValid;
    const Canvas& cv = em.cv;
    out.focalPx = cam.focal;
    out.discRadiusPx = discRadiusPx(cam);
    out.blockSize = blockSize(cam, st);
    kernels::TexParams tex;
    int level = -1;
    const bool textured =
        earthLevel(st.earth, raySpacing(cam, out.blockSize), (float)out.blockSize / cam.focal, st, tex, level);
    out.earthLevel = textured ? level : -1;
    out.clouds = textured && tex.cloud != nullptr;
    const float invTw = 0.5f / std::max(std::sin(st.terminatorDeg * kDeg), 1e-4f);
    if (st.stars) drawStars(s, cam, st, em);
    const uint32_t t3 = nowUs();
    out.usStars = t3 - t0;

    uint32_t segs = 0;
    if (st.graticule) {
        const Graticule& g = graticule();
        SphereLiner L{cam, em, to565(st.grid), st.gridAlpha, 1.0f, &segs};
        if (textured && st.gridDayAlpha < 1) L.sun = &s.sun, L.dayShare = st.gridDayAlpha, L.invTw = invTw;
        for (auto& m : g.meridians)
            for (int i = 1; i < Graticule::kMeridianPts; ++i) L.piece(m[i - 1], m[i]);
        for (auto& p : g.parallels)
            for (int i = 1; i < Graticule::kParallelPts; ++i) L.piece(p[i - 1], p[i]);
    }

    {
        SphereLiner L{cam, em, to565(st.coast), st.coastAlpha, 1.1f, &segs};
        if (textured && st.coastDayAlpha < 1) L.sun = &s.sun, L.dayShare = st.coastDayAlpha, L.invTw = invTw;
        constexpr float q = 1.0f / 32767.0f;
        for (int l = 0; l < kCoastLineCount; ++l) {
            const int a = kCoastLineStart[l], b = kCoastLineStart[l + 1];
            Vec3f prev = {kCoastPoints[a][0] * q, kCoastPoints[a][1] * q, kCoastPoints[a][2] * q};
            for (int i = a + 1; i < b; ++i) {
                const Vec3f p = {kCoastPoints[i][0] * q, kCoastPoints[i][1] * q, kCoastPoints[i][2] * q};
                L.segment(prev, p);
                prev = p;
            }
        }
    }

    if (s.satValid) {
        const Vec3f c = normalize(s.sat);
        // The coverage footprint: the small circle at acos(1/|sat|) about the sub-point.
        static float cs[kFootprintPts + 1], sn[kFootprintPts + 1];
        static bool made = false;
        if (!made) {
            for (int i = 0; i <= kFootprintPts; ++i) {
                cs[i] = std::cos(2 * kPi * i / kFootprintPts);
                sn[i] = std::sin(2 * kPi * i / kFootprintPts);
            }
            made = true;
        }
        const float cl = 1.0f / length(s.sat), sl = std::sqrt(std::max(0.0f, 1 - cl * cl));
        Vec3f e1 = cross(c, std::fabs(c.z) < 0.9f ? Vec3f{0, 0, 1} : Vec3f{1, 0, 0});
        e1 = normalize(e1);
        const Vec3f e2 = cross(c, e1);
        SphereLiner L{cam, em, to565(st.footprint), st.footprintAlpha, 1.6f, &segs};
        if (textured && st.footprintNightAlpha < 1)
            L.sun = &s.sun, L.nightShare = std::max(0.0f, st.footprintNightAlpha), L.invTw = invTw;
        Vec3f prev = c * cl + e1 * sl;
        for (int i = 1; i <= kFootprintPts; ++i) {
            const Vec3f p = c * cl + (e1 * cs[i] + e2 * sn[i]) * sl;
            L.piece(prev, p);
            prev = p;
        }

        // The ground track: the past dim, the future bright, joined at the sub-point now.
        const uint16_t tc = to565(st.track);
        SphereLiner past{cam, em, tc, st.trackPastAlpha, 1.6f, &segs};
        SphereLiner future{cam, em, tc, st.trackFutureAlpha, 2.4f, &segs};
        const int now = std::max(0, std::min(s.trackNow, s.trackCount));
        for (int i = 1; i < now; ++i)
            if (s.track[i - 1].valid && s.track[i].valid) past.segment(s.track[i - 1].dir, s.track[i].dir);
        if (now > 0 && s.track[now - 1].valid) past.segment(s.track[now - 1].dir, c);
        if (now < s.trackCount && s.track[now].valid) future.segment(c, s.track[now].dir);
        for (int i = now + 1; i < s.trackCount; ++i)
            if (s.track[i - 1].valid && s.track[i].valid) future.segment(s.track[i - 1].dir, s.track[i].dir);
    }
    out.segments = segs;

    // Markers, reported only when on the screen.
    auto onScreen = [&](float px, float py) { return px >= 0 && py >= 0 && px < f.width && py < f.height; };
    float x, y;
    if (s.hasHome && facesEye(cam, s.home) && project(cam, s.home, x, y) && onScreen(x, y)) {
        out.home = {x, y, true};
        em.circle(x, y, 7.5f, to565(0x101418), 0.55f, true, 4.0f);
        em.circle(x, y, 7.5f, to565(st.home), 0.95f, true, 2.0f);
        em.circle(x, y, 2.8f, to565(st.homeDot), 1.0f);
    }
    if (s.satValid) {
        const Vec3f c = normalize(s.sat);
        float sx = 0, sy = 0;
        const bool subShown = facesEye(cam, c) && project(cam, c, sx, sy) && onScreen(sx, sy);
        const bool satShown = !behindEarth(cam, s.sat) && project(cam, s.sat, x, y) && onScreen(x, y);
        if (subShown) {
            out.subPoint = {sx, sy, true};
            em.circle(sx, sy, 5.5f, to565(0x101418), 0.6f, true, 2.0f);
            em.circle(sx, sy, 4.5f, to565(st.subPoint), 1.0f);
        }
        // The satellite itself: its model in the chase view; in the satellite's view, a
        // marker once the eye has pulled back off it.
        if (satShown && (chase || v.zoom > 1.02f)) {
            out.satellite = {x, y, true};
            if (chase)
                drawSatelliteModel(ModelPose{s.sat, s.satVel, s.sun, s.satSunlit, s.satModel}, cam, em);
            else
                drawSatelliteIcon(s, cam, em, st.satellite, x, y);
        }
    }
    (void)cv;
    const uint32_t t4 = nowUs();
    out.usLines = t4 - t3;
    out.usTotal = t4 - t0;  // render() adds the Earth's
}
}  // namespace

void renderOverlay(const Scene& s, const View& view, const Frame& f, RenderInfo* info, const Style* style) {
    RenderInfo local;
    RenderInfo& out = info ? *info : local;
    if (!f.pixels || f.width <= 0 || f.height <= 0) {
        out = RenderInfo();
        return;
    }
    const Canvas cv = canvasOf(f);
    Emitter em{cv, nullptr, memoryReady(f.memory, cv) ? f.memory : nullptr, to565(0xdfe8f2)};
    overlayInto(s, view, f, em, out, styleOr(style));
}

void drawModelAt(const Frame& f, uint8_t model, float x, float y, float spanPx, float headingRad, float tiltDeg,
                 bool sunlit) {
    if (!f.pixels || f.width <= 0 || f.height <= 0) return;
    // A small world of its own: the model at (0, 0, 2) (its "up" +z), flying along heading in the
    // x-y plane; the eye above it, tilted tiltDeg towards -y; the screen's right +x, its up +y
    // (headingRad 0 flies to the screen's right, pi/2 up it); lit from above and the upper left.
    const Vec3f sat{0, 0, 2};
    const Vec3f vel{std::cos(headingRad), std::sin(headingRad), 0};
    const Vec3f sun = normalize(Vec3f{-0.35f, 0.45f, 0.82f});
    const float t = tiltDeg * kDeg, dist = 1.0f;
    Camera c;
    c.eye = sat + Vec3f{0, -std::sin(t), std::cos(t)} * dist;
    c.fwd = Vec3f{0, std::sin(t), -std::cos(t)};
    c.right = Vec3f{1, 0, 0};
    c.up = Vec3f{0, std::cos(t), std::sin(t)};
    // The model is drawn b = 0.025 dist a unit; the ISS's truss 110 x 0.08 b (8.8 b) across, the
    // generic's wings 11.2 b, Tiangong's arrays about 5.8 b: the focal length fits spanPx.
    const float units = model == kModelIss ? 8.8f : model == kModelTiangong ? 5.8f : 11.2f;
    c.focal = spanPx / (units * 0.025f * dist);
    c.cx = x, c.cy = y;
    c.width = f.width, c.height = f.height;
    const Canvas cv = canvasOf(f);
    Emitter em{cv, nullptr, nullptr, to565(0xdfe8f2)};
    drawSatelliteModel(ModelPose{sat, vel, sun, sunlit, model}, c, em);
}

namespace {
// The list's bins: each item's (and star's) index under every bin of rows it may touch, in order
// (a count, then a place for each). Too many: no bins.
void binOverlay(OverlayList& L, int height, int bandRows) {
    L.binRows = L.bins = 0;
    if (bandRows <= 0) return;
    const int bins = (height + bandRows - 1) / bandRows;
    if (bins > OverlayList::kMaxBins) return;
    auto range = [&](int y0, int y1, int& b0, int& b1) {
        b0 = std::max(0, y0) / bandRows, b1 = std::min(height - 1, y1) / bandRows;
        return y1 >= 0 && y0 < height && b0 <= b1;
    };
    uint16_t* starts[2] = {L.binStart, L.dotStart};
    uint16_t* outs[2] = {L.binned, L.binnedDots};
    const int caps[2] = {OverlayList::kMaxBinned, 2 * OverlayList::kMaxDots};
    for (int k = 0; k < 2; ++k) {
        const int n = k ? L.dots : L.items;
        uint16_t* st = starts[k];
        int count[OverlayList::kMaxBins + 1] = {};
        for (int i = 0; i < n; ++i) {
            int b0, b1;
            const int y0 = k ? L.dot[i].y - 1 : L.item[i].y0, y1 = k ? L.dot[i].y + 1 : L.item[i].y1;
            if (range(y0, y1, b0, b1))
                for (int b = b0; b <= b1; ++b) ++count[b];
        }
        int total = 0;
        for (int b = 0; b < bins; ++b) st[b] = (uint16_t)total, total += count[b];
        if (total > caps[k]) return;
        st[bins] = (uint16_t)total;
        int at[OverlayList::kMaxBins];
        for (int b = 0; b < bins; ++b) at[b] = st[b];
        for (int i = 0; i < n; ++i) {
            int b0, b1;
            const int y0 = k ? L.dot[i].y - 1 : L.item[i].y0, y1 = k ? L.dot[i].y + 1 : L.item[i].y1;
            if (range(y0, y1, b0, b1))
                for (int b = b0; b <= b1; ++b) outs[k][at[b]++] = (uint16_t)i;
        }
    }
    L.binRows = bandRows, L.bins = bins;
}
}  // namespace

bool buildOverlay(const Scene& s, const View& view, const Frame& f, OverlayList& list, RenderInfo* info,
                  const Style* style, int bandRows) {
    list.dots = list.items = list.polys = 0;
    list.binRows = list.bins = 0;
    list.full = false;
    list.dotColour = to565(0xdfe8f2);
    if (!f.pixels || f.width <= 0 || f.height <= 0) {
        list.info = RenderInfo();
        if (info) *info = list.info;
        return true;
    }
    const Canvas cv = canvasOf(f);
    Emitter em{cv, &list, nullptr, list.dotColour};
    overlayInto(s, view, f, em, list.info, styleOr(style));
    if (info) *info = list.info;
    if (!list.full) binOverlay(list, f.height, bandRows);
    return !list.full;
}

void drawOverlay(const OverlayList& list, const Frame& f, int rowBegin, int rowEnd) {
    if (list.full || !f.pixels || f.width <= 0 || f.height <= 0) return;
    Canvas cv = canvasOf(f);
    cv.ylo = std::max(0, rowBegin), cv.yhi = std::min(f.height, rowEnd);
    if (cv.ylo >= cv.yhi) return;
    PageMemory* mem = memoryReady(f.memory, cv) ? f.memory : nullptr;
    const int B = list.binRows, bin = B > 0 ? cv.ylo / B : -1;
    if (B > 0 && cv.ylo % B == 0 && bin < list.bins && (cv.yhi == cv.ylo + B || (cv.yhi == f.height && cv.yhi < cv.ylo + B))) {
        for (int k = list.dotStart[bin]; k < list.dotStart[bin + 1]; ++k)
            drawDot(cv, list.dot[list.binnedDots[k]], list.dotColour, mem);
        for (int k = list.binStart[bin]; k < list.binStart[bin + 1]; ++k)
            drawItem(cv, list.item[list.binned[k]], list.poly, mem);
        return;
    }
    for (int i = 0; i < list.dots; ++i) drawDot(cv, list.dot[i], list.dotColour, mem);
    for (int i = 0; i < list.items; ++i) drawItem(cv, list.item[i], list.poly, mem);
}

void prepareMemory(PageMemory& m, const Frame& f, const Style* style) {
    const Canvas cv = canvasOf(f);
    const uint16_t bg = cv.enc(to565(styleOr(style).space));
    const bool fits = f.pixels && f.width > 0 && f.width <= PageMemory::kMaxWidth && f.height > 0 &&
                      f.height <= PageMemory::kMaxRows;
    if (!fits) {
        m.forget();
        return;
    }
    if (!(m.pixels == f.pixels && m.width == cv.w && m.height == cv.h && m.stride == cv.stride && m.bg == bg)) {
        m.pixels = f.pixels, m.width = cv.w, m.height = cv.h, m.stride = cv.stride, m.bg = bg;
        for (int y = 0; y < f.height; ++y) m.clean[y] = 0, m.coverAt[y] = 0, m.held[y] = 0;
        m.covers = 0;
    }
    m.ready = true;
}

void markDrawn(PageMemory& m, const Frame& f, int x, int y, int w, int h) {
    const Canvas cv = canvasOf(f);
    if (!memoryReady(&m, cv) || w <= 0 || h <= 0) return;
    memoryDrawn(m, cv, x, y, x + w - 1, y + h - 1, true);
}

// --- Covers -----------------------------------------------------------------------------------
namespace {
// M5GFX's fillRoundRect(x, y, w, h, r) (LGFXBase.inl, at the commit platformio.ini pins): the rows
// [y + r, y + h - r) whole, then the corners in spans from a midpoint circle - its loop, run here
// on the top left corner's offsets: col[k] the rows the corner leaves out at the top of column
// x + k, row[k] the columns it leaves out at the left of row y + k, k = 0 .. r. The other corners
// mirror it (the spans are symmetric about the middle both ways); further in, nothing is left out.
void roundInsets(int r0, uint8_t* col, uint8_t* row) {
    for (int k = 0; k <= r0; ++k) col[k] = (uint8_t)r0, row[k] = (uint8_t)(k < r0 ? 255 : 0);
    auto span = [&](int x, int y, int rows) {  // columns from x on, rows [y, y + rows)
        for (int k = x; k <= r0; ++k) col[k] = (uint8_t)std::min<int>(col[k], y);
        for (int j = std::max(0, y); j < std::min(r0, y + rows); ++j) row[j] = (uint8_t)std::min<int>(row[j], x);
    };
    int r = r0, f = 1 - r0, ddF_x = 1, ddF_y = -2 * r0, len = 0;
    for (int i = 0; i <= r; i++) {
        len++;
        if (f >= 0) {
            span(r0 - r, r0 - i, len);  // writeFillRect(x0 - r, y2 - i, (r << 1) + delta, len)
            if (i == r) break;
            len = 0;
            ddF_y += 2;
            f += ddF_y;
            span(r0 - i, r0 - r, 1);  // writeFastHLine(x0 - i, y2 - r, (i << 1) + delta)
            r--;
        }
        ddF_x += 2;
        f += ddF_x;
    }
}

bool coverValid(const Cover& c) {
    return c.w > 0 && c.h > 0 && c.r >= 0 && c.r <= PageMemory::kMaxRadius && 2 * c.r < c.w && 2 * c.r < c.h &&
           c.key != 0 && c.w < 16384 && c.h < 16384 && std::abs(c.x) < 16384 && std::abs(c.y) < 16384;
}

// Cover c in frame f's layout: turned, a screen column is a frame row (screen (X, Y) at frame
// (Y, Ws - 1 - X) or (Hs - 1 - Y, X), Ws the frame's height and Hs its width), so its rows' insets
// are the rectangle's columns'; not turned, its rows'.
PageMemory::CoverRows coverRows(const Cover& c, const Frame& f) {
    PageMemory::CoverRows k{};
    uint8_t col[PageMemory::kMaxRadius + 1], row[PageMemory::kMaxRadius + 1];
    roundInsets(c.r, col, row);
    const bool turned = f.turn == 1 || f.turn == 3;
    if (f.turn == 1)
        k.x0 = (int16_t)c.y, k.x1 = (int16_t)(c.y + c.h), k.y0 = (int16_t)(f.height - c.x - c.w),
        k.y1 = (int16_t)(f.height - c.x);
    else if (f.turn == 3)
        k.x0 = (int16_t)(f.width - c.y - c.h), k.x1 = (int16_t)(f.width - c.y), k.y0 = (int16_t)c.x,
        k.y1 = (int16_t)(c.x + c.w);
    else
        k.x0 = (int16_t)c.x, k.x1 = (int16_t)(c.x + c.w), k.y0 = (int16_t)c.y, k.y1 = (int16_t)(c.y + c.h);
    k.sx = (int16_t)c.x, k.sy = (int16_t)c.y, k.sw = (int16_t)c.w, k.sh = (int16_t)c.h;
    k.n = (uint8_t)(c.r + 1);
    for (int i = 0; i <= c.r; ++i) k.inset[i] = turned ? col[i] : row[i];
    k.key = c.key;
    return k;
}

bool sameRows(const PageMemory::CoverRows& a, const PageMemory::CoverRows& b) {
    if (a.x0 != b.x0 || a.x1 != b.x1 || a.y0 != b.y0 || a.y1 != b.y1 || a.n != b.n) return false;
    for (int i = 0; i < a.n; ++i)
        if (a.inset[i] != b.inset[i]) return false;
    return true;
}
}  // namespace

bool setCovers(PageMemory& m, const Frame& f, const Cover* covers, int n) {
    const Canvas cv = canvasOf(f);
    if (!memoryReady(&m, cv)) return false;
    PageMemory::CoverRows next[PageMemory::kMaxCovers];
    bool ok = n >= 0 && n <= PageMemory::kMaxCovers && (n == 0 || covers);
    int took = 0;
    for (int i = 0; ok && i < n; ++i) {
        ok = coverValid(covers[i]);
        if (!ok) break;
        next[took] = coverRows(covers[i], f);
        const PageMemory::CoverRows& c = next[took];
        for (int j = 0; ok && j < took; ++j)  // no frame row under two
            ok = std::max(std::max(0, (int)c.y0), (int)next[j].y0) >= std::min(std::min(cv.h, (int)c.y1), (int)next[j].y1);
        ++took;
    }
    if (!ok) took = 0;
    // A cover gone (or moved): its pixels are the frame's again - the pieces under it drawn afresh -
    // and the rows it took known to hold nothing of the owner's.
    for (int i = 0; i < m.covers; ++i) {
        const PageMemory::CoverRows& c = m.cover[i];
        bool kept = false;
        for (int j = 0; j < took && !kept; ++j) kept = sameRows(c, next[j]);
        if (kept) continue;
        for (int y = std::max(0, (int)c.y0); y < std::min(cv.h, (int)c.y1); ++y) {
            int lo, hi;
            if (coverOf(m, cv.w, y, lo, hi)) m.clean[y] &= ~piecesOf(lo, hi, rowPhase(cv.row(y)));
            m.coverAt[y] = 0, m.held[y] = 0;
        }
    }
    // A cover new (or moved): nothing of it painted yet.
    for (int j = 0; j < took; ++j) {
        const PageMemory::CoverRows& c = next[j];
        bool kept = false;
        for (int i = 0; i < m.covers && !kept; ++i) kept = sameRows(m.cover[i], c);
        for (int y = std::max(0, (int)c.y0); y < std::min(cv.h, (int)c.y1); ++y) {
            m.coverAt[y] = (uint8_t)(j + 1);
            if (!kept) m.held[y] = 0;
        }
    }
    m.covers = took;
    for (int j = 0; j < took; ++j) m.cover[j] = next[j];
    return ok;
}

bool coverToPaint(const PageMemory& m, const Frame& f, int i, int& next, int& x, int& y, int& w, int& h) {
    if (i < 0 || i >= m.covers || !memoryReady(&m, canvasOf(f))) return false;
    const PageMemory::CoverRows& c = m.cover[i];
    int a = std::max(next, std::max(0, (int)c.y0));
    const int end = std::min(f.height, (int)c.y1);
    while (a < end && m.held[a] == c.key) ++a;
    if (a >= end) {
        next = end;
        return false;
    }
    int b = a + 1;
    while (b < end && m.held[b] != c.key) ++b;
    next = b;
    // Frame rows [a, b) on the screen.
    if (f.turn == 1)
        x = f.height - b, w = b - a, y = c.sy, h = c.sh;
    else if (f.turn == 3)
        x = a, w = b - a, y = c.sy, h = c.sh;
    else
        x = c.sx, w = c.sw, y = a, h = b - a;
    return true;
}

void coverPainted(PageMemory& m, const Frame& f, int i) {
    if (i < 0 || i >= m.covers || !memoryReady(&m, canvasOf(f))) return;
    const PageMemory::CoverRows& c = m.cover[i];
    for (int y = std::max(0, (int)c.y0); y < std::min(f.height, (int)c.y1); ++y) m.held[y] = c.key;
}

bool coverColumn(const Cover& c, int x, int& top, int& bottom) {
    if (!coverValid(c) || x < c.x || x >= c.x + c.w) return false;
    uint8_t col[PageMemory::kMaxRadius + 1], row[PageMemory::kMaxRadius + 1];
    roundInsets(c.r, col, row);
    const int k = std::min(x - c.x, c.x + c.w - 1 - x);
    const int in = k <= c.r ? col[k] : 0;
    top = c.y + in, bottom = c.y + c.h - in;
    return true;
}

bool coverHolds(const Cover& c, int x, int y, int w, int h) {
    if (!coverValid(c) || w <= 0 || h <= 0 || x < c.x || x + w > c.x + c.w) return false;
    uint8_t col[PageMemory::kMaxRadius + 1], row[PageMemory::kMaxRadius + 1];
    roundInsets(c.r, col, row);
    for (int X = x; X < x + w; ++X) {
        const int k = std::min(X - c.x, c.x + c.w - 1 - X);
        const int in = k <= c.r ? col[k] : 0;
        if (y < c.y + in || y + h > c.y + c.h - in) return false;
    }
    return true;
}

}  // namespace globe
