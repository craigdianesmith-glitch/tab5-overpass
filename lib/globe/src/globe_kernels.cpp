// The C versions of the globe's per-pixel loops (globe_kernels.h).
#include "globe_kernels.h"

#include <algorithm>
#include <cmath>

namespace globe {
namespace kernels {

namespace {
#include "landmask.inc"

inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
inline float smooth(float a, float invWidth, float x) {  // Hermite smoothstep from a
    const float t = clamp01((x - a) * invWidth);
    return t * t * (3 - 2 * t);
}

// The cube face and the position on it (in cells, 8 bits of fraction, cell centres at .5)
// under a direction.
inline void cubeCell(Vec3f n, int& face, float& fu, float& fv) {
    constexpr int N = kLandFaceN;
    const float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
    float a, b, m;
    if (ax >= ay && ax >= az) {
        face = n.x >= 0 ? 0 : 1, a = n.y, b = n.z, m = ax;
    } else if (ay >= az) {
        face = n.y >= 0 ? 2 : 3, a = n.x, b = n.z, m = ay;
    } else {
        face = n.z >= 0 ? 4 : 5, a = n.x, b = n.y, m = az;
    }
    const float k = (0.5f * N) / m;
    fu = a * k + 0.5f * N;
    fv = b * k + 0.5f * N;
}
}  // namespace

int landBit(Vec3f n) {
    constexpr int N = kLandFaceN;
    int face;
    float fu, fv;
    cubeCell(n, face, fu, fv);
    const int i = std::min(N - 1, std::max(0, (int)fu)), j = std::min(N - 1, std::max(0, (int)fv));
    return (int)((kLandMask[(face * N + j) * (N / 32) + (i >> 5)] >> (i & 31)) & 1u);
}

// Integer bilinear between cell centres; the two cells of a row read from one word (the
// face's last column is never i0, so i0 + 1 is in the same row).
int landCoverage(Vec3f n) {
    constexpr int N = kLandFaceN;
    const float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
    float a, b, m;
    int face;
    if (ax >= ay && ax >= az) {
        face = n.x >= 0 ? 0 : 1, a = n.y, b = n.z, m = ax;
    } else if (ay >= az) {
        face = n.y >= 0 ? 2 : 3, a = n.x, b = n.z, m = ay;
    } else {
        face = n.z >= 0 ? 4 : 5, a = n.x, b = n.y, m = az;
    }
    const float k = (0.5f * N * 256) / m;  // 8 bits of fraction
    constexpr float off = (0.5f * N - 0.5f) * 256, hi = (N - 1.001f) * 256;
    const int iu = (int)std::fmin(std::fmax(a * k + off, 0.0f), hi);
    const int iv = (int)std::fmin(std::fmax(b * k + off, 0.0f), hi);
    const int i0 = iu >> 8, tx = iu & 255, j0 = iv >> 8, ty = iv & 255;
    const uint32_t* r0 = &kLandMask[(face * N + j0) * (N / 32) + (i0 >> 5)];
    const uint32_t* r1 = r0 + N / 32;
    const int sh = i0 & 31;
    uint32_t w0, w1;
    if (sh != 31) {
        w0 = r0[0] >> sh;
        w1 = r1[0] >> sh;
    } else {
        w0 = (r0[0] >> 31) | (r0[1] << 1);
        w1 = (r1[0] >> 31) | (r1[1] << 1);
    }
    if (((w0 | w1) & 3) == 0) return 0;
    const int b00 = (int)(w0 & 1), b01 = (int)((w0 >> 1) & 1), b10 = (int)(w1 & 1), b11 = (int)((w1 >> 1) & 1);
    const int top = (b00 << 8) + (b01 - b00) * tx, bot = (b10 << 8) + (b11 - b10) * tx;
    return (top << 8) + (bot - top) * ty;
}

void shadeSpan(const ShadeParams& p, float u0, float du, int n, int16_t* outR, int16_t* outG, int16_t* outB) {
    for (int i = 0; i < n; ++i) {
        const float u = u0 + du * i, u2 = u * u;
        const float e = p.eA + u * p.eR - u2 * p.eF;
        const float len = 1.0f + u2 + p.v2;
        const float dd = len * len;
        const float D1 = e * e - p.K1 * dd;
        const Vec3f d = p.A + p.right2 * u - p.fwd * u2;
        const float inv = 1.0f / dd;
        float r, g, b;
        if (D1 >= 0 && e < 0) {
            // On the Earth: the surface point is also its normal.
            const float t = (-e - std::sqrt(D1)) * inv;
            const Vec3f P = p.E + d * t;
            const float sd = dot(P, p.sun);
            const float L = p.landScale != 0 ? landCoverage(P) * p.landScale : 0.0f;
            const float k = smooth(-p.tw, p.invTw, sd);
            const float bright = 0.8f + 0.2f * std::fmax(sd, 0.0f);
            // night(L) + (day(L) bright - night(L)) k
            const float nr = p.nO.r + p.dN.r * L, ng = p.nO.g + p.dN.g * L, nb = p.nO.b + p.dN.b * L;
            r = nr + ((p.dO.r + p.dD.r * L) * bright - nr) * k;
            g = ng + ((p.dO.g + p.dD.g * L) * bright - ng) * k;
            b = nb + ((p.dO.b + p.dD.b * L) * bright - nb) * k;
            // Towards the limb: a little darker, then into the atmosphere's colour.
            const float edge = 1.0f - D1 * inv;  // sin^2 of the angle of view to the surface
            const float e2 = edge * edge, w = 0.5f * e2 * edge;
            const float lit = (0.22f + 0.78f * smooth(-0.3f, 1 / 0.45f, sd)) * w;
            const float keep = (1.0f - 0.3f * e2) * (1.0f - w);
            r = r * keep + p.atm.r * lit;
            g = g * keep + p.atm.g * lit;
            b = b * keep + p.atm.b * lit;
            if (dot(P, p.satDir) > p.cosFoot) {
                r = r * 1.07f + p.footAdd.r;
                g = g * 1.07f + p.footAdd.g;
                b = b * 1.07f + p.footAdd.b;
            }
        } else {
            // The atmosphere's glow beyond the limb, by the ray's closest height.
            const float h = -D1 * inv * p.invGlow;  // 0 at the surface, 1 at the glow's top
            float gl = e < 0 ? clamp01(1.0f - h) : 0.0f;
            gl = 0.75f * gl * gl * gl;
            const Vec3f Pc = p.E + d * (-e * inv);
            const float lit = (0.18f + 0.82f * smooth(-0.3f, 1 / 0.45f, dot(Pc, p.sun))) * gl;
            const float keep = 1.0f - gl;
            r = p.space.r * keep + p.atm.r * lit;
            g = p.space.g * keep + p.atm.g * lit;
            b = p.space.b * keep + p.atm.b * lit;
        }
        outR[i] = (int16_t)(std::fmin(r, 31.0f) * 64);
        outG[i] = (int16_t)(std::fmin(g, 63.0f) * 64);
        outB[i] = (int16_t)(std::fmin(b, 31.0f) * 64);
    }
}

void lerpColumnsC(const int16_t* top, const int16_t* bot, int fy, int n, int32_t* out) {
    for (int i = 0; i < n; ++i) out[i] = ((int32_t)top[i] << 8) + (bot[i] - top[i]) * fy;
}

namespace {
template <int S, bool Swap>
void expand(const int32_t* cr, const int32_t* cg, const int32_t* cb, int bxa, int bxb, int W, const int32_t th[8],
            uint16_t* out) {
    constexpr int shift = S == 2 ? 1 : 2;
    auto put = [](uint16_t* o, int32_t r, int32_t g, int32_t b, int32_t t) {
        // 14 bits of fraction: each channel's top bits straight into place.
        const uint32_t v = (((uint32_t)(r + t) >> 3) & 0xF800u) | (((uint32_t)(g + t) >> 9) & 0x07E0u) |
                           ((uint32_t)(b + t) >> 14);
        *o = Swap ? (uint16_t)((v >> 8) | ((v & 0xff) << 8)) : (uint16_t)v;
    };
    for (int bx = bxa; bx < bxb; ++bx) {
        const int32_t sr = (cr[bx + 1] - cr[bx]) >> shift, sg = (cg[bx + 1] - cg[bx]) >> shift,
                      sb = (cb[bx + 1] - cb[bx]) >> shift;
        int32_t r = cr[bx] + (sr >> 1), g = cg[bx] + (sg >> 1), b = cb[bx] + (sb >> 1);  // pixel centres
        const int x0 = bx * S;
        uint16_t* o = out + x0;
        if (x0 + S <= W) {
            const int32_t* t = th + (x0 & 3);
#pragma GCC unroll 4
            for (int k = 0; k < S; ++k) {
                put(o + k, r, g, b, t[k]);
                r += sr, g += sg, b += sb;
            }
        } else {
            for (int k = 0; x0 + k < W; ++k) {
                put(o + k, r, g, b, th[(x0 + k) & 3]);
                r += sr, g += sg, b += sb;
            }
        }
    }
}
}  // namespace

void expandRow565C(const int32_t* r, const int32_t* g, const int32_t* b, int S, int bxa, int bxb, int width,
                   const int32_t th[8], bool swap, uint16_t* row) {
    if (S == 2)
        swap ? expand<2, true>(r, g, b, bxa, bxb, width, th, row) : expand<2, false>(r, g, b, bxa, bxb, width, th, row);
    else
        swap ? expand<4, true>(r, g, b, bxa, bxb, width, th, row) : expand<4, false>(r, g, b, bxa, bxb, width, th, row);
}

bool usePie = true;

#if defined(GLOBE_PIE)
}  // namespace kernels
}  // namespace globe
// globe_kernels_pie.S
extern "C" {
void globe_expand4_pie(const int32_t* r, const int32_t* g, const int32_t* b, int quads, const int32_t* tab,
                       uint16_t* out, int swap);
void globe_expand2_pie(const int32_t* r, const int32_t* g, const int32_t* b, int quads, const int32_t* tab,
                       uint16_t* out, int swap);
void globe_lerp8_pie(const int16_t* top, const int16_t* bot, int fy, int octs, int32_t* out);
}
namespace globe {
namespace kernels {

// The assembly takes the columns from 16-byte aligned stores onward, eight at a time; the C
// does the few either side. The columns are independent, so the split changes nothing.
void lerpColumns(const int16_t* top, const int16_t* bot, int fy, int n, int32_t* out) {
    if (usePie && fy >= 0 && fy <= 256 && ((uintptr_t)out & 3) == 0 && n >= 11) {
        const int head = (int)(((16 - ((uintptr_t)out & 15)) & 15) >> 2);
        const int octs = (n - head) >> 3;
        lerpColumnsC(top, bot, fy, head, out);
        globe_lerp8_pie(top + head, bot + head, fy, octs, out + head);
        const int done = head + 8 * octs;
        lerpColumnsC(top + done, bot + done, fy, n - done, out + done);
        return;
    }
    lerpColumnsC(top, bot, fy, n, out);
}

// The assembly does four whole blocks a turn from the first block whose pixels start 16-byte
// aligned; the C the blocks before it, after the last four, and the one cut by the frame's
// edge. Blocks are independent, so this is the C's row exactly.
void expandRow565(const int32_t* r, const int32_t* g, const int32_t* b, int S, int bxa, int bxb, int width,
                  const int32_t th[8], bool swap, uint16_t* row) {
    if (usePie && (S == 4 || S == 2) && ((uintptr_t)r & 3) == 0 && ((uintptr_t)g & 3) == 0 &&
        ((uintptr_t)b & 3) == 0) {
        const int whole = std::min(bxb, width / S);  // blocks wholly inside the row
        const unsigned mis = (unsigned)((uintptr_t)(row + bxa * S) & 15), bytes = 2u * S;  // per block
        if (whole - bxa >= 4 && mis % bytes == 0) {
            const int b0 = bxa + (int)(((16 - mis) & 15) / bytes);
            const int quads = (whole - b0) >> 2;
            if (quads > 0) {
                // The dither and the masks, as globe_kernels_pie.S lays them out.
                alignas(16) int32_t tab[28];
                int nt;
                if (S == 4) {
                    for (int k = 0; k < 4; ++k)
                        for (int j = 0; j < 4; ++j) tab[4 * k + j] = th[k];  // x & 3 = k
                    nt = 16;
                } else {
                    for (int k = 0; k < 2; ++k)
                        for (int j = 0; j < 4; ++j) tab[4 * k + j] = th[(2 * ((b0 + j) & 1) + k) & 3];
                    nt = 8;
                }
                for (int j = 0; j < 4; ++j) {
                    tab[nt + j] = 0xF800;
                    tab[nt + 4 + j] = 0x07E0;
                    tab[nt + 8 + j] = 0x00030003;
                }
                const int b1 = b0 + 4 * quads;
                expandRow565C(r, g, b, S, bxa, b0, width, th, swap, row);
                (S == 4 ? globe_expand4_pie : globe_expand2_pie)(r + b0, g + b0, b + b0, quads, tab, row + b0 * S,
                                                                  swap ? 1 : 0);
                expandRow565C(r, g, b, S, b1, bxb, width, th, swap, row);
                return;
            }
        }
    }
    expandRow565C(r, g, b, S, bxa, bxb, width, th, swap, row);
}
#else
void lerpColumns(const int16_t* top, const int16_t* bot, int fy, int n, int32_t* out) {
    lerpColumnsC(top, bot, fy, n, out);
}
void expandRow565(const int32_t* r, const int32_t* g, const int32_t* b, int S, int bxa, int bxb, int width,
                  const int32_t th[8], bool swap, uint16_t* row) {
    expandRow565C(r, g, b, S, bxa, bxb, width, th, swap, row);
}
#endif

void fill565(uint16_t* p, int n, uint16_t v) {
    if (n <= 0) return;
    if (((uintptr_t)p & 2) != 0) {
        *p++ = v;
        --n;
    }
    uint32_t* q = reinterpret_cast<uint32_t*>(p);
    const uint32_t vv = v | ((uint32_t)v << 16);
    for (int i = 0; i < (n >> 1); ++i) q[i] = vv;
    if (n & 1) p[n - 1] = v;
}

}  // namespace kernels
}  // namespace globe
