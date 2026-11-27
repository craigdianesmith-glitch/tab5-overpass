// The globe renderer (globe.h). Written for Overpass from scratch; single precision
// throughout, nothing allocated. The space-and-Earth pass writes every pixel of the frame
// (through the loops in globe_kernels.cpp); stars, lines, markers and the satellite's model
// are then blended over it.
#include "globe.h"

#include <algorithm>
#include <chrono>
#include <cstring>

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
    uint16_t enc(uint16_t c) const { return swap ? swap16(c) : c; }
    uint16_t* row(int y) const { return px + (size_t)y * stride; }
    void blend(int x, int y, uint16_t c, float alpha) const {
        if ((unsigned)x >= (unsigned)w || (unsigned)y >= (unsigned)h) return;
        const uint32_t a = (uint32_t)(alpha * 32.0f + 0.5f);
        if (a == 0) return;
        uint16_t& p = px[(size_t)y * stride + x];
        p = a >= 32 ? enc(c) : enc(blend565(enc(p), c, a));
    }
};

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

// A line of the given width with exact area coverage across it. Each pixel column (or row,
// for steep lines) whose centre lies in [start, end) is drawn, so a polyline's segments
// meet without doubling up at the joints.
void drawLine(const Canvas& cv, float x0, float y0, float x1, float y1, uint16_t c, float alpha, float width) {
    const float m = width + 2;
    if (!clipLine(x0, y0, x1, y1, -m, -m, cv.w + m, cv.h + m)) return;
    float dx = x1 - x0, dy = y1 - y0;
    const bool steep = std::fabs(dy) > std::fabs(dx);
    if (steep) {
        std::swap(x0, y0);
        std::swap(x1, y1);
        std::swap(dx, dy);
    }
    if (dx == 0) return;
    if (x1 < x0) {
        std::swap(x0, x1);
        std::swap(y0, y1);
        dx = -dx;
        dy = -dy;
    }
    const float slope = dy / dx;
    kernels::LineSpan l;
    l.px = cv.px, l.stride = cv.stride, l.w = cv.w, l.h = cv.h;
    l.i0 = (int)std::ceil(x0 - 0.5f), l.i1 = (int)std::ceil(x1 - 0.5f);
    l.y0 = y0, l.xoff = 0.5f - x0, l.slope = slope;
    l.hw = 0.5f * width * std::sqrt(1 + slope * slope);
    l.alpha32 = alpha * 32.0f;
    l.colour = c, l.swap = cv.swap, l.steep = steep;
    kernels::lineSpan(l);  // the pixels (in assembly on the P4)
}

// A filled circle (ring = false) or a ring of the given width, antialiased.
void drawCircle(const Canvas& cv, float cx, float cy, float r, uint16_t c, float alpha, bool ring = false,
                float width = 1) {
    const float outer = ring ? r + width * 0.5f : r;
    const int x0 = (int)std::floor(cx - outer - 1), x1 = (int)std::ceil(cx + outer + 1);
    const int y0 = (int)std::floor(cy - outer - 1), y1 = (int)std::ceil(cy + outer + 1);
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const float ddx = x + 0.5f - cx, ddy = y + 0.5f - cy;
            const float d = std::sqrt(ddx * ddx + ddy * ddy);
            const float cov = ring ? clamp01(width * 0.5f + 0.5f - std::fabs(d - r)) : clamp01(r + 0.5f - d);
            if (cov > 0) cv.blend(x, y, c, cov * alpha);
        }
    }
}

// A convex polygon filled at pixel centres, then its edges antialiased.
void fillConvex(const Canvas& cv, const float* xs, const float* ys, int n, uint16_t c) {
    float ymin = ys[0], ymax = ys[0];
    for (int i = 1; i < n; ++i) ymin = std::min(ymin, ys[i]), ymax = std::max(ymax, ys[i]);
    const int y0 = std::max(0, (int)std::ceil(ymin - 0.5f)), y1 = std::min(cv.h - 1, (int)std::floor(ymax - 0.5f));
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
        for (int x = a; x <= b; ++x) row[x] = v;
    }
    for (int i = 0; i < n; ++i) {
        const int j = (i + 1) % n;
        drawLine(cv, xs[i], ys[i], xs[j], ys[j], c, 0.85f, 1.0f);
    }
}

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

// --- Space and the shaded Earth -----------------------------------------------------------
// The frame's shading constants, and each row's (kernels::ShadeParams), with the glow's
// outline for the spans.
struct EarthPass {
    kernels::ShadeParams p;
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
void earthBlocks(EarthPass& ep, const Canvas& cv, uint16_t bg, int S, int rowBegin, int rowEnd, uint32_t& samples) {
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
        for (int r = 0; r < rows; ++r) {
            uint16_t* row = cv.row(y0 + r);
            kernels::fill565(row, pa, bg);
            kernels::fill565(row + pb, W - pb, bg);
        }
        const uint8_t* th = kBayer[(y0 / S) & 3];
        for (int c0 = bxa; c0 < bxb; c0 += kChunk) {
            const int n = std::min(kChunk, bxb - c0);
            kernels::shadeSpan(ep.p, ep.u(c0 * S + halfS), S * ep.inv2F, n, cr, cg, cb);
            for (int i = 0; i < n; ++i) {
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
        samples += (uint32_t)(bxb - bxa);
    }
}

// The grid: rays every S pixels (S = 2 or 4) at the corners of S x S blocks, each pixel then
// the bilinear blend of its block's corners, dithered. Corners off the Earth and its glow
// are space, so the limb and the glow's edge come out antialiased.
void earthGrid(EarthPass& ep, const Canvas& cv, uint16_t bg, int S, int rowBegin, int rowEnd, EarthScratch& scratch,
               uint32_t& samples) {
    const int W = cv.w, H = std::min(cv.h, rowEnd);
    const int shift = S == 2 ? 1 : 2;
    const int cols = W / S + 2;  // corners 0 .. ceil(W / S)
    const int blocks = (W + S - 1) / S;
    const int16_t spR = (int16_t)(ep.p.space.r * 64), spG = (int16_t)(ep.p.space.g * 64),
                  spB = (int16_t)(ep.p.space.b * 64);
    using Row = EarthScratch::Row;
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
        if (n > 0) kernels::shadeSpan(ep.p, ep.u((float)(gr.lo * S)), S * ep.inv2F, n, gr.r + gr.lo, gr.g + gr.lo, gr.b + gr.lo);
        samples += (uint32_t)n;
    };
    auto pad = [&](Row& gr, int lo, int hi) {  // space at [lo, hi) outside the row's own rays
        for (int gx = lo; gx < hi; ++gx)
            if (gx < gr.lo || gx >= gr.hi) gr.r[gx] = spR, gr.g[gx] = spG, gr.b[gx] = spB;
    };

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
        for (int r = 0; r < rows; ++r) {
            uint16_t* row = cv.row(y0 + r);
            kernels::fill565(row, pa, bg);
            kernels::fill565(row + pb, W - pb, bg);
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
            kernels::expandRow565(scratch.r, scratch.g, scratch.b, S, bxa, bxb, W, th, cv.swap, row);
        }
        std::swap(top, bot);
    }
}

void drawSpaceAndEarth(const Scene& s, const Camera& cam, const Style& st, const Canvas& cv, int rowBegin, int rowEnd,
                       EarthScratch* scratch, uint32_t& samples) {
    EarthPass ep(s, cam, st);
    const uint16_t bg = cv.enc(to565(st.space));
    const int S = blockSize(cam, st);
    if (st.blend && (S == 2 || S == 4) && cv.w / S + 2 <= EarthScratch::kCols) {
        static EarthScratch shared;
        earthGrid(ep, cv, bg, S, rowBegin, rowEnd, scratch ? *scratch : shared, samples);
    } else {
        earthBlocks(ep, cv, bg, S, rowBegin, rowEnd, samples);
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

void drawStars(const Scene& s, const Camera& cam, const Style& st, const Canvas& cv) {
    const Star* stars = starField();
    const float cg = std::cos(s.gmstRad), sg = std::sin(s.gmstRad);
    const Vec3f E = cam.eye;
    const float rg = glowRadius(cam, st);
    const float Kg = dot(E, E) - rg * rg;
    const uint16_t c = to565(0xdfe8f2);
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
        const int x = (int)sx, y = (int)sy;
        const float a = stars[i].level * 0.8f;
        cv.blend(x, y, c, a);
        if (a > 0.5f) {
            cv.blend(x + 1, y, c, a * 0.3f);
            cv.blend(x - 1, y, c, a * 0.3f);
            cv.blend(x, y + 1, c, a * 0.3f);
            cv.blend(x, y - 1, c, a * 0.3f);
        }
    }
}

// --- Lines on the sphere --------------------------------------------------------------------
struct SphereLiner {
    const Camera& cam;
    const Canvas& cv;
    uint16_t color;
    float alpha, width;
    uint32_t* segments;

    float height(Vec3f p) const { return dot(p, cam.eye) - 1.0f; }  // > 0: faces the eye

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
        drawLine(cv, xp, yp, xq, yq, color, alpha, width);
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
void satAxes(const Scene& s, Vec3f& along, Vec3f& across, Vec3f& up) {
    up = normalize(s.sat);
    along = s.satVel - up * dot(s.satVel, up);
    if (length(along) < 1e-4f) along = cross(Vec3f{0, 0, 1}, up);
    if (length(along) < 1e-4f) along = Vec3f{1, 0, 0};
    along = normalize(along);
    across = cross(along, up);
}

// A small flat-shaded model: a body box and two solar wings on a truss across the track,
// the wings turned to face the Sun. Drawn far side first. Its size is a symbol's (a fixed
// share of the distance from the eye), not the satellite's own.
void drawSatelliteModel(const Scene& s, const Camera& cam, const Canvas& cv) {
    Vec3f al, ac, up;
    satAxes(s, al, ac, up);
    const Vec3f C = s.sat;
    const float b = 0.025f * length(C - cam.eye);
    const Vec3f sun = s.sun;
    const float ambient = 0.22f;
    auto shade = [&](Vec3f n) {  // n faces the eye
        return s.satSunlit ? ambient + (1 - ambient) * std::max(0.0f, dot(n, sun)) : ambient * 0.8f;
    };

    struct Face {
        Vec3f v[4];
        Vec3f n;
        Rgb colour;
        bool panel;
        float depth;
    };
    Face faces[8];
    int nf = 0;
    const Rgb body = rgb(0xdfe3e8), panel = rgb(0x3d6fb3);
    // The body: +-1.3 along, +-0.8 across and up.
    const Vec3f ax[3] = {al * (1.3f * b), ac * (0.8f * b), up * (0.8f * b)};
    for (int k = 0; k < 3; ++k) {
        for (int sgn = -1; sgn <= 1; sgn += 2) {
            const Vec3f n = normalize(ax[k]) * (float)sgn;
            const Vec3f fc = C + ax[k] * (float)sgn;
            if (dot(n, cam.eye - fc) <= 0) continue;  // facing away
            const Vec3f a = ax[(k + 1) % 3], c = ax[(k + 2) % 3];
            Face& f = faces[nf++];
            f.v[0] = fc - a - c, f.v[1] = fc + a - c, f.v[2] = fc + a + c, f.v[3] = fc - a + c;
            f.n = n, f.colour = body, f.panel = false;
        }
    }
    // The wings: across the track 1.6 .. 5.6 either side, 1.1 wide, facing the Sun.
    Vec3f pn = sun - ac * dot(sun, ac);
    pn = length(pn) > 1e-3f ? normalize(pn) : up;
    const Vec3f w = cross(pn, ac) * (1.1f * b);
    for (int sgn = -1; sgn <= 1; sgn += 2) {
        const Vec3f i0 = C + ac * (1.6f * b * sgn), i1 = C + ac * (5.6f * b * sgn);
        Face& f = faces[nf++];
        f.v[0] = i0 - w, f.v[1] = i1 - w, f.v[2] = i1 + w, f.v[3] = i0 + w;
        f.n = dot(pn, cam.eye - (i0 + i1) * 0.5f) >= 0 ? pn : pn * -1.0f;
        f.colour = panel, f.panel = true;
    }
    for (int i = 0; i < nf; ++i) {
        const Vec3f c = (faces[i].v[0] + faces[i].v[2]) * 0.5f;
        faces[i].depth = length(c - cam.eye);
    }
    for (int i = 1; i < nf; ++i)  // farthest first
        for (int j = i; j > 0 && faces[j - 1].depth < faces[j].depth; --j) std::swap(faces[j - 1], faces[j]);

    // The truss first, under everything.
    float x0, y0, x1, y1;
    if (project(cam, C - ac * (5.6f * b), x0, y0) && project(cam, C + ac * (5.6f * b), x1, y1))
        drawLine(cv, x0, y0, x1, y1, to565(0x8a96a3), 1.0f, 2.0f);
    for (int i = 0; i < nf; ++i) {
        const Face& f = faces[i];
        float xs[4], ys[4];
        bool ok = true;
        for (int k = 0; k < 4 && ok; ++k) ok = project(cam, f.v[k], xs[k], ys[k]);
        if (!ok) continue;
        const float l = shade(f.n);
        const Rgb c = {f.colour.r * l, f.colour.g * l, f.colour.b * l};
        fillConvex(cv, xs, ys, 4, to565(c));
        if (f.panel) {
            // A frame and a centre line, lighter, as the cells' edges catch the light.
            const uint16_t edge = to565(Rgb{c.r * 1.5f + 30, c.g * 1.5f + 30, c.b * 1.5f + 30});
            for (int k = 0; k < 4; ++k) drawLine(cv, xs[k], ys[k], xs[(k + 1) % 4], ys[(k + 1) % 4], edge, 0.9f, 1.0f);
            drawLine(cv, (xs[0] + xs[3]) * 0.5f, (ys[0] + ys[3]) * 0.5f, (xs[1] + xs[2]) * 0.5f, (ys[1] + ys[2]) * 0.5f,
                     edge, 0.6f, 1.0f);
        }
    }
}

// The pulled-back marker in the satellite's view: a dot with wings across its track.
void drawSatelliteIcon(const Scene& s, const Camera& cam, const Canvas& cv, uint32_t colour, float x, float y) {
    float tx = 1, ty = 0, ax, ay;
    if (project(cam, s.sat + s.satVel * 0.02f, ax, ay)) {
        const float l = std::sqrt((ax - x) * (ax - x) + (ay - y) * (ay - y));
        if (l > 1e-4f) tx = (ax - x) / l, ty = (ay - y) / l;
    }
    const float px = -ty, py = tx;  // the panels lie across the track
    const uint16_t panel = to565(0x9ecbff);
    drawLine(cv, x - px * 12, y - py * 12, x + px * 12, y + py * 12, to565(0x101418), 0.6f, 6.0f);
    drawLine(cv, x - px * 11, y - py * 11, x - px * 4, y - py * 4, panel, 1.0f, 3.5f);
    drawLine(cv, x + px * 4, y + py * 4, x + px * 11, y + py * 11, panel, 1.0f, 3.5f);
    drawCircle(cv, x, y, 3.2f, to565(colour), 1.0f);
}

const Style& styleOr(const Style* style) {
    static const Style kDefault;
    return style ? *style : kDefault;
}
Canvas canvasOf(const Frame& f) {
    return Canvas{f.pixels, f.width, f.height, f.stride > 0 ? f.stride : f.width, f.swapBytes};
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
    c.cy = height * 0.5f;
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
    drawSpaceAndEarth(s, cam, styleOr(style), canvasOf(f), rowBegin, rowEnd, scratch, samples);
    return samples;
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

void renderOverlay(const Scene& s, const View& view, const Frame& f, RenderInfo* info, const Style* style) {
    const Style& st = styleOr(style);
    RenderInfo local;
    RenderInfo& out = info ? *info : local;
    out = RenderInfo();
    if (!f.pixels || f.width <= 0 || f.height <= 0) return;
    const uint32_t t0 = nowUs();
    View v = view;
    clampView(v);
    const Camera cam = frameCamera(s, v, f);
    const bool chase = v.mode == ViewMode::Chase && s.satValid;
    const Canvas cv = canvasOf(f);
    out.focalPx = cam.focal;
    out.discRadiusPx = discRadiusPx(cam);
    out.blockSize = blockSize(cam, st);
    if (st.stars) drawStars(s, cam, st, cv);
    const uint32_t t3 = nowUs();
    out.usStars = t3 - t0;

    uint32_t segs = 0;
    if (st.graticule) {
        const Graticule& g = graticule();
        SphereLiner L{cam, cv, to565(st.grid), st.gridAlpha, 1.0f, &segs};
        for (auto& m : g.meridians)
            for (int i = 1; i < Graticule::kMeridianPts; ++i) L.piece(m[i - 1], m[i]);
        for (auto& p : g.parallels)
            for (int i = 1; i < Graticule::kParallelPts; ++i) L.piece(p[i - 1], p[i]);
    }

    {
        SphereLiner L{cam, cv, to565(st.coast), st.coastAlpha, 1.1f, &segs};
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
        SphereLiner L{cam, cv, to565(st.footprint), st.footprintAlpha, 1.6f, &segs};
        Vec3f prev = c * cl + e1 * sl;
        for (int i = 1; i <= kFootprintPts; ++i) {
            const Vec3f p = c * cl + (e1 * cs[i] + e2 * sn[i]) * sl;
            L.piece(prev, p);
            prev = p;
        }

        // The ground track: the past dim, the future bright, joined at the sub-point now.
        const uint16_t tc = to565(st.track);
        SphereLiner past{cam, cv, tc, st.trackPastAlpha, 1.6f, &segs};
        SphereLiner future{cam, cv, tc, st.trackFutureAlpha, 2.4f, &segs};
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
        drawCircle(cv, x, y, 7.5f, to565(0x101418), 0.55f, true, 4.0f);
        drawCircle(cv, x, y, 7.5f, to565(st.home), 0.95f, true, 2.0f);
        drawCircle(cv, x, y, 2.8f, to565(st.homeDot), 1.0f);
    }
    if (s.satValid) {
        const Vec3f c = normalize(s.sat);
        float sx = 0, sy = 0;
        const bool subShown = facesEye(cam, c) && project(cam, c, sx, sy) && onScreen(sx, sy);
        const bool satShown = !behindEarth(cam, s.sat) && project(cam, s.sat, x, y) && onScreen(x, y);
        if (subShown) {
            out.subPoint = {sx, sy, true};
            drawCircle(cv, sx, sy, 5.5f, to565(0x101418), 0.6f, true, 2.0f);
            drawCircle(cv, sx, sy, 4.5f, to565(st.subPoint), 1.0f);
        }
        // The satellite itself: its model in the chase view; in the satellite's view, a
        // marker once the eye has pulled back off it.
        if (satShown && (chase || v.zoom > 1.02f)) {
            out.satellite = {x, y, true};
            if (chase)
                drawSatelliteModel(s, cam, cv);
            else
                drawSatelliteIcon(s, cam, cv, st.satellite, x, y);
        }
    }
    const uint32_t t4 = nowUs();
    out.usLines = t4 - t3;
    out.usTotal = t4 - t0;  // render() adds the Earth's
}

}  // namespace globe
