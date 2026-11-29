// Grey to cloudiness to cube (clouds.h): tools/clouds_fetch.py's opacity() and build_level() in
// single precision, a row at a time, with small buffers. Comments name the Python each part
// follows; test/test_clouds compares the two.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "clouds.h"
#include "clouds_inflate.h"

namespace clouds {
namespace {
#include "cloud_elev.inc"  // kCloudElev: 720 x 360, 25 m steps (tools/gen_cloud_elev.py)
namespace lm {
#include "landmask.inc"  // lib/globe's: kLandMask, kLandFaceN (read only)
}

void *defaultAlloc(size_t n) { return malloc(n); }
Mem g_mem{defaultAlloc, free};

inline void yieldNow() {
    if (yieldHook) yieldHook();
}

// clouds_fetch.py's constants (CLOUDS.md 4.3).
constexpr int kNoData = 254;  // grey at or above: no data
constexpr int kSub = 4;       // a block is the warmest of kSub x kSub sub-blocks
constexpr int kWin = 2;       // then the warmest within +-kWin blocks
constexpr float kMarginSea = 28.0f, kMarginLand = 60.0f;
constexpr float kD0 = 14.0f, kD1 = 60.0f, kCold0 = 150.0f, kCold1 = 205.0f, kCMax = 2.0f;
constexpr float kLapse = 8.0f;      // grey a km
constexpr float kFadeDeg = 3.5f;
constexpr double kE2 = (1.0 / 298.257223563) * (2.0 - 1.0 / 298.257223563);
constexpr float kPi = 3.14159265358979f;

// atan on [-1, 1], 3.4e-7 rad at worst in float (a least-squares fit, x P(x^2), degree 13).
inline float atanUnit(float x) {
    const float z = x * x;
    float p = 0.006811792496591806f;
    p = p * z - 0.0336042195558548f;
    p = p * z + 0.07962366938591003f;
    p = p * z - 0.1323334276676178f;
    p = p * z + 0.19807815551757812f;
    p = p * z - 0.3331736922264099f;
    p = p * z + 0.9999961256980896f;
    return x * p;
}
inline float atanAny(float x) {
    if (x > 1.0f) return 0.5f * kPi - atanUnit(1.0f / x);
    if (x < -1.0f) return -0.5f * kPi - atanUnit(1.0f / x);
    return atanUnit(x);
}
inline float atan2f_(float y, float x) {
    const float ax = std::fabs(x), ay = std::fabs(y);
    float r;
    if (ay <= ax) r = ax > 0 ? atanUnit(ay / ax) : 0.0f;
    else r = 0.5f * kPi - atanUnit(ax / ay);
    if (x < 0) r = kPi - r;
    return y < 0 ? -r : r;
}

inline float clampf(float v, float lo, float hi) { return __builtin_fminf(__builtin_fmaxf(v, lo), hi); }

struct Bits {
    uint32_t *w;
    int words;  // a row's
    inline bool get(int x, int y) const { return (w[y * words + (x >> 5)] >> (x & 31)) & 1u; }
};

// valid = erode(g < 254, r): every pixel within r (a square; edge rows repeated, longitude
// wrapped) has data. clouds_fetch.py's erode().
bool erodeValid(const uint8_t *img, int w, int h, int r, uint32_t *valid) {
    const int words = w / 32;
    uint32_t *raw = (uint32_t *)g_mem.alloc((size_t)words * h * 4);
    if (!raw) return false;
    for (int y = 0; y < h; ++y) {
        const uint8_t *g = img + (size_t)y * w;
        uint32_t *o = raw + (size_t)y * words;
        for (int k = 0; k < words; ++k) {
            uint32_t v = 0;
            for (int b = 0; b < 32; ++b) v |= (uint32_t)(g[32 * k + b] < kNoData) << b;
            o[k] = v;
        }
    }
    // Down the columns: the AND of rows y - r .. y + r (clamped: the edge rows repeated).
    for (int y = 0; y < h; ++y) {
        uint32_t *o = valid + (size_t)y * words;
        const int y0 = std::max(0, y - r), y1 = std::min(h - 1, y + r);
        memcpy(o, raw + (size_t)y0 * words, words * 4);
        for (int yy = y0 + 1; yy <= y1; ++yy) {
            const uint32_t *q = raw + (size_t)yy * words;
            for (int k = 0; k < words; ++k) o[k] &= q[k];
        }
    }
    // Along the rows, wrapped: the AND of the row turned by -r .. r bits (r < 32), from a copy
    // with a word of wrap at each end.
    uint32_t *ext = raw;  // reused: words + 2
    for (int y = 0; y < h; ++y) {
        uint32_t *o = valid + (size_t)y * words;
        memcpy(ext + 1, o, words * 4);
        ext[0] = o[words - 1];
        ext[words + 1] = o[0];
        for (int s = 1; s <= r; ++s)
            for (int k = 0; k < words; ++k) {
                // bit x of the row turned by +s is bit x + s (mod w); by -s, x - s.
                const uint32_t up = (ext[k + 1] >> s) | (ext[k + 2] << (32 - s));
                const uint32_t dn = (ext[k + 1] << s) | (ext[k] >> (32 - s));
                o[k] &= up & dn;
            }
    }
    g_mem.free(raw);
    return true;
}

// edge_fade(valid)'s box sums (2 r + 1 wide, twice, down then along; edges repeated, longitude
// wrapped), a row at a time: box blurs along and down commute, so the two along go first (per
// row, h), then the two down (v1, then S) from rings of rows, each row worked from the one
// before it when that is still in its ring, else summed afresh. S = (2r+1)^4 times the blur.
// The caller asks only for rows that have no-data pixels within 2r rows (elsewhere the fade is 1).
struct Fade {
    int w, h, r, ring;
    const uint32_t *valid;
    int words;
    uint16_t *hr;        // ring rows of h (0 .. (2r+1)^2)
    uint32_t *v1r;       // and of v1 (0 .. (2r+1)^3)
    int *hSlot, *vSlot;  // the row each ring slot holds, -1 none
    uint32_t *acc2;
    uint16_t *tmp;
    int accRow = -2;     // the row acc2 holds

    bool begin(int w_, int h_, int r_, const uint32_t *validBits) {
        w = w_, h = h_, r = r_;
        valid = validBits;
        words = w / 32;
        for (ring = 4; ring < 2 * r + 2;) ring *= 2;
        const size_t rows = (size_t)ring * w;
        hr = (uint16_t *)g_mem.alloc(rows * 6 + (size_t)ring * 8 + (size_t)w * 6);
        if (!hr) return false;
        v1r = (uint32_t *)(hr + rows);
        hSlot = (int *)(v1r + rows);
        vSlot = hSlot + ring;
        acc2 = (uint32_t *)(vSlot + ring);
        tmp = (uint16_t *)(acc2 + w);
        for (int i = 0; i < ring; ++i) hSlot[i] = vSlot[i] = -1;
        return true;
    }
    void end() { g_mem.free(hr); }
    int clampRow(int y) const { return y < 0 ? 0 : y >= h ? h - 1 : y; }

    // Running box of 2r + 1 along a row, wrapped.
    void boxAlong(const uint16_t *in, uint16_t *out) const {
        uint32_t s = 0;
        for (int d = -r; d <= r; ++d) s += in[(d + w) % w];
        int add = r + 1, sub = w - r;  // in[x + r + 1] comes in as x moves on, in[x - r] goes
        for (int x = 0; x < w; ++x) {
            out[x] = (uint16_t)s;
            s += in[add];
            s -= in[sub];
            if (++add == w) add = 0;
            if (++sub == w) sub = 0;
        }
    }
    const uint16_t *hAt(int y) {
        y = clampRow(y);
        const int slot = y & (ring - 1);
        uint16_t *o = hr + (size_t)slot * w;
        if (hSlot[slot] == y) return o;
        hSlot[slot] = y;
        const uint32_t *vb = valid + (size_t)y * words;
        uint32_t all = ~0u, any = 0;
        for (int k = 0; k < words; ++k) all &= vb[k], any |= vb[k];
        if (all == ~0u || any == 0) {  // a row all data, or none
            const uint16_t v = all == ~0u ? (uint16_t)((2 * r + 1) * (2 * r + 1)) : 0;
            for (int x = 0; x < w; ++x) o[x] = v;
            return o;
        }
        for (int k = 0; k < words; ++k) {
            const uint32_t v = vb[k];
            for (int b = 0; b < 32; ++b) o[32 * k + b] = (v >> b) & 1u;
        }
        boxAlong(o, tmp);
        boxAlong(tmp, o);
        return o;
    }
    const uint32_t *v1At(int y) {
        y = clampRow(y);
        const int slot = y & (ring - 1);
        uint32_t *o = v1r + (size_t)slot * w;
        if (vSlot[slot] == y) return o;
        const int ps = (y - 1) & (ring - 1);
        if (y > 0 && vSlot[ps] == y - 1) {
            const uint32_t *p = v1r + (size_t)ps * w;
            const uint16_t *add = hAt(y + r), *sub = hAt(y - r - 1);
            for (int x = 0; x < w; ++x) o[x] = p[x] + add[x] - sub[x];
        } else {
            for (int x = 0; x < w; ++x) o[x] = 0;
            for (int d = -r; d <= r; ++d) {
                const uint16_t *q = hAt(y + d);
                for (int x = 0; x < w; ++x) o[x] += q[x];
            }
        }
        vSlot[slot] = y;
        return o;
    }
    // S for row y.
    const uint32_t *rowAt(int y) {
        if (accRow == y - 1 && y > 0) {
            const uint32_t *add = v1At(y + r), *sub = v1At(y - r - 1);
            for (int x = 0; x < w; ++x) acc2[x] += add[x] - sub[x];
        } else {
            for (int x = 0; x < w; ++x) acc2[x] = 0;
            for (int d = -r; d <= r; ++d) {
                const uint32_t *q = v1At(y + d);
                for (int x = 0; x < w; ++x) acc2[x] += q[x];
            }
        }
        accRow = y;
        return acc2;
    }
};

// The elevation grid bilinear at the image's pixel centres (clouds_fetch.py's elev_km_at, down
// the grid's columns first for a whole row, then along), as the grey to take off: kLapse x km.
struct Elev {
    int w, h;
    float sc, off;
    float *er;  // the row down the columns, er[i + 1] for column i, wrapped one each side
    bool begin(int w_, int h_) {
        w = w_, h = h_;
        er = (float *)g_mem.alloc((kElevW + 2) * 4);
        sc = (float)kElevW / w;
        off = 0.5f * sc - 0.5f;
        return er != nullptr;
    }
    void end() { g_mem.free(er); }
    void row(int y) {
        const float fy = (y + 0.5f) * ((float)kElevH / h) - 0.5f;
        const int y0 = std::min(kElevH - 2, std::max(0, (int)std::floor(fy)));
        const float ty = clampf(fy - y0, 0.0f, 1.0f);
        const uint8_t *r0 = kCloudElev + (size_t)y0 * kElevW, *r1 = r0 + kElevW;
        const float k = kLapse * kElevStepM / 1000.0f;
        for (int i = 0; i < kElevW; ++i) er[i + 1] = k * (r0[i] * (1 - ty) + r1[i] * ty);
        er[0] = er[kElevW];
        er[kElevW + 1] = er[1];
    }
    inline float lapse(int x) const {
        const float fx = x * sc + off;  // >= -0.5
        const int i = (int)(fx + 1.0f);  // floor(fx) + 1
        const float t = fx + 1.0f - i;
        return er[i] * (1 - t) + er[i + 1] * t;
    }
};

// np.percentile(v, 10), linear.
float percentile10(float *v, int n) {
    std::sort(v, v + n);
    const double pos = 0.1 * (n - 1);
    const int lo = (int)std::floor(pos);
    const double t = pos - lo;
    if (lo + 1 >= n) return v[n - 1];
    return (float)(v[lo] + (v[lo + 1] - v[lo]) * t);
}

}  // namespace

Mem &mem() { return g_mem; }
void (*yieldHook)() = nullptr;

const char *sourceName(uint16_t s) { return s == kNoaa ? "NOAA GMGSI" : s == kEumetsat ? "EUMETSAT" : "none"; }

// --- Land ---------------------------------------------------------------------------------------
bool makeLand(uint32_t *bits, int w, int h) {
    using namespace lm;
    const int N = kLandFaceN;
    const int words = w / 32;
    float *cl = (float *)g_mem.alloc((size_t)w * 8);
    if (!cl) return false;
    float *sl = cl + w;
    for (int x = 0; x < w; ++x) {
        const double lon = (-180.0 + (x + 0.5) * 360.0 / w) * M_PI / 180.0;
        cl[x] = (float)std::cos(lon);
        sl[x] = (float)std::sin(lon);
    }
    const float half = 0.5f * N, off = 0.5f * N - 0.5f, hi = N - 1.001f;
    for (int y = 0; y < h; ++y) {
        const double lat = (90.0 - (y + 0.5) * 180.0 / h) * M_PI / 180.0;
        const double geoc = std::atan((1.0 - kE2) * std::tan(lat));
        const float cg = (float)std::cos(geoc), sg = (float)std::sin(geoc);
        uint32_t *o = bits + (size_t)y * words;
        memset(o, 0, words * 4);
        for (int x = 0; x < w; ++x) {
            // preview_earth.py's land_coverage: the face, then the mask bilinear between cells.
            const float P[3] = {cg * cl[x], cg * sl[x], sg};
            const float ax = std::fabs(P[0]), ay = std::fabs(P[1]), az = std::fabs(P[2]);
            const int major = (ax >= ay && ax >= az) ? 0 : (ay >= az ? 1 : 2);
            const float m = major == 0 ? ax : major == 1 ? ay : az;
            const int face = major * 2 + (P[major] < 0);
            const float a = P[major == 0 ? 1 : 0], b = P[major == 2 ? 1 : 2];
            const float fu = clampf(a / m * half + off, 0.0f, hi);
            const float fv = clampf(b / m * half + off, 0.0f, hi);
            const int i0 = (int)fu, j0 = (int)fv;
            const uint32_t *r0 = kLandMask + (face * N + j0) * (N / 32), *r1 = r0 + N / 32;
            const int sh = i0 & 31;
            uint32_t w0, w1;  // the two cells of each row in bits 0 and 1 (i0 + 1 is on the face)
            if (sh != 31) {
                w0 = r0[i0 >> 5] >> sh;
                w1 = r1[i0 >> 5] >> sh;
            } else {
                w0 = (r0[i0 >> 5] >> 31) | (r0[(i0 >> 5) + 1] << 1);
                w1 = (r1[i0 >> 5] >> 31) | (r1[(i0 >> 5) + 1] << 1);
            }
            const uint32_t q = (w0 & 3) | ((w1 & 3) << 2);
            if (q == 0) continue;  // all sea
            bool landHere = q == 15;
            if (!landHere) {
                const float tx = fu - i0, ty = fv - j0;
                const float top = (float)(q & 1) * (1 - tx) + (float)((q >> 1) & 1) * tx;
                const float bot = (float)((q >> 2) & 1) * (1 - tx) + (float)((q >> 3) & 1) * tx;
                landHere = top * (1 - ty) + bot * ty > 0.5f;
            }
            if (landHere) o[x >> 5] |= 1u << (x & 31);
        }
        if ((y & 31) == 31) yieldNow();
    }
    g_mem.free(cl);
    return true;
}

// --- Cloudiness ---------------------------------------------------------------------------------
const char *cloudiness(uint8_t *img, int w, int h, const uint32_t *land, uint16_t src) {
    if ((w != 1024 && w != 2048 && w != 4096) || h * 2 != w) return "the image isn't 1024, 2048 or 4096 by half that";
    const int block = w / 128, s = block / kSub, bw = w / block, bh = h / block;
    const int sShift = s == 2 ? 1 : s == 4 ? 2 : 3;
    const int words = w / 32;
    const int erodeR = std::max(1, w / 256);
    const int fadeR = (int)std::lround(kFadeDeg * w / 360.0) / 2;

    // The grey on NOAA's scale (EUMETView's: g 1.255 - 24, clouds_fetch.py's SOURCES), as floats.
    float gtab[256];
    for (int g = 0; g < 256; ++g) {
        float v = (float)g;
        if (src == kEumetsat && g < kNoData) v = std::min(std::max(g * 1.255f - 24.0f, 0.0f), (float)(kNoData - 1));
        gtab[g] = v;
    }

    uint32_t *valid = (uint32_t *)g_mem.alloc((size_t)words * h * 4 + (size_t)h);
    if (!valid) return "no room for the valid mask";
    if (!erodeValid(img, w, h, erodeR, valid)) {
        g_mem.free(valid);
        return "no room for the erosion";
    }
    // Rows whose fade is 1 throughout: every row within 2 fadeR (the two box blurs) all data.
    uint8_t *fadeOne = (uint8_t *)(valid + (size_t)words * h);
    {
        for (int y = 0; y < h; ++y) {
            uint32_t all = ~0u;
            for (int k = 0; k < words; ++k) all &= valid[(size_t)y * words + k];
            fadeOne[y] = all == ~0u;
        }
        // fadeOne[y] = every row in [y - 2r, y + 2r] (clamped) is whole: a running count.
        const int R2 = 2 * fadeR;
        uint8_t *whole = (uint8_t *)g_mem.alloc((size_t)h);
        if (!whole) {
            g_mem.free(valid);
            return "no room for the fade's rows";
        }
        memcpy(whole, fadeOne, h);
        for (int y = 0; y < h; ++y) {
            bool ok = true;
            for (int yy = std::max(0, y - R2); yy <= std::min(h - 1, y + R2) && ok; ++yy) ok = whole[yy];
            fadeOne[y] = ok;
        }
        g_mem.free(whole);
    }
    yieldNow();

    Elev elev;
    // Block grids for sea (0) and land (1): the warmest sub-block mean, then the steps below.
    const size_t nb = (size_t)bw * bh;
    const int sw = w / s;
    float *grid = (float *)g_mem.alloc(nb * 4 * 4 + (size_t)kSub * sw * 2 * 8);
    if (!grid || !elev.begin(w, h)) {
        g_mem.free(grid);
        g_mem.free(valid);
        return "no room for the surface estimate";
    }
    float *blk[2] = {grid, grid + nb};
    float *base[2] = {grid + 2 * nb, grid + 3 * nb};
    float *sums = grid + 4 * nb;  // [kind][sub-row][sub-column]
    uint32_t *cnts = (uint32_t *)(sums + 2 * kSub * sw);
    const uint32_t need = (uint32_t)(s * s / 4);
    const uint32_t groupMask = (1u << s) - 1;

    // 1. block_reduce_min, one block row at a time; the grey taken to sea level on land. A
    // sub-block's s pixels of a row at once when they are all one kind.
    for (int by = 0; by < bh; ++by) {
        std::fill(sums, sums + 2 * kSub * sw, 0.0f);
        std::fill(cnts, cnts + 2 * kSub * sw, 0u);
        for (int yy = 0; yy < block; ++yy) {
            const int y = by * block + yy, sr = yy >> sShift;
            elev.row(y);
            const uint8_t *g = img + (size_t)y * w;
            const uint32_t *vrow = valid + (size_t)y * words, *lrow = land + (size_t)y * words;
            float *sumS = sums + (size_t)sr * sw, *sumL = sums + ((size_t)kSub + sr) * sw;
            uint32_t *cntS = cnts + (size_t)sr * sw, *cntL = cnts + ((size_t)kSub + sr) * sw;
            for (int k = 0; k < words; ++k) {
                const uint32_t v = vrow[k];
                if (!v) continue;
                const uint32_t l = lrow[k];
                for (int b = 0; b < 32; b += s) {
                    const uint32_t gv = (v >> b) & groupMask, gl = (l >> b) & groupMask;
                    if (!gv) continue;
                    const int x0 = 32 * k + b, sc = x0 >> sShift;
                    if (gv == groupMask && gl == 0) {
                        float t = 0;
                        for (int i = 0; i < s; ++i) t += gtab[g[x0 + i]];
                        sumS[sc] += t;
                        cntS[sc] += s;
                    } else if (gv == groupMask && gl == groupMask) {
                        float t = 0;
                        for (int i = 0; i < s; ++i) t += gtab[g[x0 + i]] - elev.lapse(x0 + i);
                        sumL[sc] += t;
                        cntL[sc] += s;
                    } else {
                        for (int i = 0; i < s; ++i) {
                            if (!((gv >> i) & 1)) continue;
                            if ((gl >> i) & 1) {
                                sumL[sc] += gtab[g[x0 + i]] - elev.lapse(x0 + i);
                                cntL[sc] += 1;
                            } else {
                                sumS[sc] += gtab[g[x0 + i]];
                                cntS[sc] += 1;
                            }
                        }
                    }
                }
            }
        }
        for (int k = 0; k < 2; ++k)
            for (int bx = 0; bx < bw; ++bx) {
                float m = INFINITY;
                for (int sr = 0; sr < kSub; ++sr)
                    for (int sc = 0; sc < kSub; ++sc) {
                        const size_t i = ((size_t)k * kSub + sr) * sw + bx * kSub + sc;
                        if (cnts[i] >= need) m = std::min(m, sums[i] / (float)cnts[i]);
                    }
                blk[k][by * bw + bx] = m;
            }
        yieldNow();
    }

    // 2-4. window_min, zonal, the cap: base = min(window, zonal + margin).
    {
        float *row = (float *)g_mem.alloc((size_t)(bw + bh * 2) * 4);
        if (!row) {
            elev.end();
            g_mem.free(grid);
            g_mem.free(valid);
            return "no room for the zonal step";
        }
        float *zon = row + bw, *zs = zon + bh;
        for (int k = 0; k < 2; ++k) {
            const float *b = blk[k];
            for (int y = 0; y < bh; ++y) {
                int n = 0;
                for (int x = 0; x < bw; ++x)
                    if (std::isfinite(b[y * bw + x])) row[n++] = b[y * bw + x];
                zon[y] = n >= 4 ? percentile10(row, n) : INFINITY;
            }
            for (int y = 0; y < bh; ++y) {
                double sum = 0;
                int n = 0;
                for (int yy = std::max(0, y - 2); yy <= std::min(bh - 1, y + 2); ++yy)
                    if (std::isfinite(zon[yy])) sum += zon[yy], ++n;
                zs[y] = n ? (float)(sum / n) : INFINITY;
            }
            const float margin = k ? kMarginLand : kMarginSea;
            for (int y = 0; y < bh; ++y)
                for (int x = 0; x < bw; ++x) {
                    float m = INFINITY;
                    for (int dy = -kWin; dy <= kWin; ++dy) {
                        const int yy = std::min(bh - 1, std::max(0, y + dy));
                        for (int dx = -kWin; dx <= kWin; ++dx) m = std::min(m, b[yy * bw + (x + dx + bw) % bw]);
                    }
                    base[k][y * bw + x] = std::min(m, zs[y] + margin);
                }
        }
        g_mem.free(row);
    }
    // Where a kind has none near, the other's; none at all: 255. Then the 3 x 3 box (edges
    // repeated, longitude wrapped), back into blk.
    for (size_t i = 0; i < nb; ++i) {
        float &sea = base[0][i], &lnd = base[1][i];
        if (!std::isfinite(sea)) sea = lnd;
        if (!std::isfinite(lnd)) lnd = sea;
        if (!std::isfinite(sea)) sea = 255.0f;
        if (!std::isfinite(lnd)) lnd = 255.0f;
    }
    for (int k = 0; k < 2; ++k)
        for (int y = 0; y < bh; ++y)
            for (int x = 0; x < bw; ++x) {
                float sum = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    const int yy = std::min(bh - 1, std::max(0, y + dy));
                    for (int dx = -1; dx <= 1; ++dx) sum += base[k][yy * bw + (x + dx + bw) % bw];
                }
                blk[k][y * bw + x] = sum / 9.0f;
            }

    // 5-7. Per pixel: the surface bilinear from the boxed grid (a pixel in the left half of its
    // block between the block before and its own, in the right half between its own and the
    // next: clouds_fetch.py's upsample), the cloudiness, the fade.
    Fade fade;
    float *up = (float *)g_mem.alloc((size_t)(2 * (bw + 2) + block) * 4);
    if (!up || !fade.begin(w, h, fadeR, valid)) {
        g_mem.free(up);
        elev.end();
        g_mem.free(grid);
        g_mem.free(valid);
        return "no room for the cloudiness pass";
    }
    float *upRow[2] = {up, up + bw + 2};  // upRow[k][bx + 1], wrapped one each side
    float *wt = up + 2 * (bw + 2);
    const int bShift = block == 8 ? 3 : block == 16 ? 4 : 5, half = block / 2;
    for (int p = 0; p < block; ++p) {
        const float fx = (p + 0.5f) / block - 0.5f;
        wt[p] = p < half ? fx + 1.0f : fx;
    }
    const float fadeK = (float)(2.0 / std::pow((double)(2 * fadeR + 1), 4.0));
    const float kInvD = 1.0f / (kD1 - kD0), kInvCold = 1.0f / (kCold1 - kCold0);
    const float kOut = 255.0f / kCMax;
    for (int y = 0; y < h; ++y) {
        uint8_t *g = img + (size_t)y * w;
        const uint32_t *vrow = valid + (size_t)y * words, *lrow = land + (size_t)y * words;
        uint32_t any = 0;
        for (int k = 0; k < words; ++k) any |= vrow[k];
        if (!any) {  // no data on the row (the polar caps)
            memset(g, 0, w);
            continue;
        }
        const uint32_t *S = fadeOne[y] ? nullptr : fade.rowAt(y);
        const float fy = (y + 0.5f) / block - 0.5f;
        const int y0 = std::min(bh - 2, std::max(0, (int)std::floor(fy)));
        const float ty = clampf(fy - y0, 0.0f, 1.0f);
        for (int k = 0; k < 2; ++k) {
            float *u = upRow[k];
            for (int x = 0; x < bw; ++x) u[x + 1] = blk[k][y0 * bw + x] * (1 - ty) + blk[k][(y0 + 1) * bw + x] * ty;
            u[0] = u[bw];
            u[bw + 1] = u[1];
        }
        elev.row(y);
        for (int k = 0; k < words; ++k) {
            const uint32_t v = vrow[k], l = lrow[k];
            uint8_t *gk = g + 32 * k;
            if (!v) {
                memset(gk, 0, 32);
                continue;
            }
            for (int b = 0; b < 32; ++b) {
                const int x = 32 * k + b;
                if (!((v >> b) & 1)) {
                    gk[b] = 0;
                    continue;
                }
                const int kind = (l >> b) & 1;
                const float gv = gtab[gk[b]] - (kind ? elev.lapse(x) : 0.0f);
                const int p = x & (block - 1);
                const float *u = upRow[kind] + (x >> bShift) + (p >= half);
                const float t = wt[p];
                const float surf = u[0] * (1 - t) + u[1] * t;
                float c = __builtin_fmaxf((gv - surf - kD0) * kInvD, (gv - kCold0) * kInvCold);
                c = clampf(c, 0.0f, kCMax);
                if (S) c *= clampf((float)S[x] * fadeK - 1.0f, 0.0f, 1.0f);
                gk[b] = (uint8_t)std::lrint(c * kOut);
            }
        }
        if ((y & 15) == 15) yieldNow();
    }
    fade.end();
    g_mem.free(up);
    elev.end();
    g_mem.free(grid);
    g_mem.free(valid);
    return nullptr;
}

// --- The cube -----------------------------------------------------------------------------------
namespace {
inline void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
inline void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
inline uint16_t get16(const uint8_t *p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}
inline uint32_t get32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

void writeHeader(uint8_t *map, uint32_t frameUnix, uint16_t src) {
    memset(map, 0, kHeaderBytes);
    put32(map, kMagic);
    put16(map + 4, kVersion);
    put16(map + 6, kHeaderBytes);
    map[8] = 1;
    map[9] = 2;
    put16(map + kHdrSource, src);
    put32(map + kHdrFrame, frameUnix);
    put16(map + 16, kN0);
    put16(map + 18, kStride0);
    put32(map + 20, (uint32_t)kFace0);
    put32(map + 24, (uint32_t)kOffset0);
    put16(map + 28, kN1);
    put16(map + 30, kStride1);
    put32(map + 32, (uint32_t)kFace1);
    put32(map + 36, (uint32_t)kOffset1);
    const float c0 = kWarpC0, c1 = kWarpC1;
    memcpy(map + 40, &c0, 4);
    memcpy(map + 44, &c1, 4);
    put32(map + kHdrTotal, (uint32_t)kMapBytes);
}

// The shared sample grid: s_m = (2m + 1) / (2 kN0) - 1, m = -8 .. 2 kN0 + 7 (at 512: / 1024, to 1031),
// unwarped (EARTH_TEXTURE.md
// 4.2's inverse, Newton as clouds_fetch.py's unwarp). Level 0's 2 x 2 samples of texel i are
// m = 2i - 2, 2i - 1; level 1's 8 x 8, m = 8i - 8 .. 8i - 1.
// Two samples a level-0 texel and a border's worth past each edge, in whole 16-sample tiles: so
// kN0 a multiple of 8 (at 512, 1024 and 1040; at 640, 1280 and 1296). Until 29 Nov fixed at 512's,
// which left most of a 640 map unwritten.
static_assert(kN0 % 8 == 0 && kN1 * 4 == kN0, "the cube's grid needs kN0 a multiple of 8 and kN1 a quarter");
constexpr int kLat = 2 * kN0, kLatLo = -8, kLatN = 2 * kN0 + 16;

// Positions in fixed point, 11 bits of fraction: (index << 11) + fraction.
constexpr int kQ = 11;
// A row position fy (>= -0.5), clamped as clouds_fetch.py's sample(): y0 in [0, h - 2], the
// fraction in [0, 1] (2048 at the bottom edge).
inline int32_t rowQ(float fy, int h) {
    int32_t q = (int32_t)((fy + 1.0f) * (float)(1 << kQ)) - (1 << kQ);
    const int32_t hi = (int32_t)(h - 1) << kQ;
    return q < 0 ? 0 : q > hi ? hi : q;
}
// A column position fx (>= -0.5), wrapped: (x0 << 11) + fraction, x0 in [0, w).
inline int32_t colQ(float fx, int w) {
    int32_t q = (int32_t)((fx + 1.0f) * (float)(1 << kQ)) - (1 << kQ);
    if (q < 0) q += w << kQ;
    if (q >= (w << kQ)) q -= w << kQ;
    return q;
}
// The bilinear sample (clouds_fetch.py's sample()) in fixed point: the value times 2^22.
inline uint32_t bilinearQ(const uint8_t *cloud, int w, int h, int32_t yq, int32_t xq) {
    int y0 = yq >> kQ, ty = yq & ((1 << kQ) - 1);
    if (y0 >= h - 1) y0 = h - 2, ty = 1 << kQ;  // rowQ's top: row h - 2 with fraction 1
    const int x0 = xq >> kQ, tx = xq & ((1 << kQ) - 1);
    const int x1 = (x0 + 1) & (w - 1);
    const uint8_t *r0 = cloud + (size_t)y0 * w, *r1 = r0 + w;
    const int32_t a = r0[x0], b = r0[x1], cc = r1[x0], d = r1[x1];
    const int32_t top = (a << kQ) + (b - a) * tx, bot = (cc << kQ) + (d - cc) * tx;
    return (uint32_t)((top << kQ) + (bot - top) * ty);
}
}  // namespace

const char *buildCube(const uint8_t *cloud, int w, int h, uint8_t *map, uint32_t frameUnix, uint16_t src) {
    if (w & (w - 1)) return "the image's width isn't a power of two";
    // The sample grid is worked in tiles of 16 x 16 (whole texels of both levels: level 1's 2 x 2,
    // level 0's 8 x 8), so that each tile reads a small patch of the image. The four side faces
    // (+-X, +-Y) share each sample's latitude, atan(Y / (c |(1, X)|)), and differ in longitude,
    // which is the column's alone; the two polar faces share the longitude and mirror the latitude.
    constexpr int kT = 16, kTiles = kLatN / kT;  // 65 at 512, 81 at 640
    static_assert(kTiles * kT == kLatN, "the tiles cover the grid");
    struct Tables {
        int32_t sx0[4][kLatN];   // side faces: each column's longitude: x0 and its fraction
        int32_t stx[4][kLatN];
        float sinv[kLatN], xl[kLatN];
        int32_t yoff[kT * kT], yty[kT * kT];  // side faces: y0 w and the fraction a sample
        int32_t pyq[2][kT * kT], pxq[kT * kT];
        uint32_t v[kT * kT];
    };
    Tables *T = (Tables *)g_mem.alloc(sizeof(Tables));
    if (!T) return "no room for the cube's tables";
    writeHeader(map, frameUnix, src);
    float *xl = T->xl;
    for (int i = 0; i < kLatN; ++i) {
        const double s = (2.0 * (i + kLatLo) + 1.0) / kLat - 1.0;
        double x = s;
        for (int it = 0; it < 8; ++it) x -= (x * (kWarpC0 + kWarpC1 * x * x) - s) / (kWarpC0 + 3 * kWarpC1 * x * x);
        xl[i] = (float)x;
    }
    const float c = (float)(1.0 - kE2);
    const float kx = w / (2 * kPi), ky = h / kPi;  // pixels a radian
    const float fy0 = 0.5f * h - 0.5f;             // fy = (90 - lat) h / 180 - 0.5
    const float hm1 = (float)(h - 1);              // the fy of -lat: h - 1 - fy
    for (int i = 0; i < kLatN; ++i) {
        const float X = xl[i];
        T->sinv[i] = 1.0f / (c * std::sqrt(1.0f + X * X));
        for (int f = 0; f < 4; ++f) {
            const float vx = f == 0 ? 1.0f : f == 1 ? -1.0f : X, vy = f < 2 ? X : (f == 2 ? 1.0f : -1.0f);
            const int32_t q = colQ((atan2f_(vy, vx) + kPi) * kx - 0.5f, w);
            T->sx0[f][i] = q >> kQ;
            T->stx[f][i] = q & ((1 << kQ) - 1);
        }
    }
    // Level 0's texel i takes grid indices 2i + 6, 2i + 7; level 1's, 8i .. 8i + 7.
    constexpr int kL0 = 6;
    for (int tyi = 0; tyi < kTiles; ++tyi) {
        const int my0 = tyi * kT;
        for (int txi = 0; txi < kTiles; ++txi) {
            const int mx0 = txi * kT;
            for (int r = 0; r < kT; ++r) {
                const float Y = xl[my0 + r];
                for (int q = 0; q < kT; ++q) {
                    const int mx = mx0 + q, i = r * kT + q;
                    // Side faces: lat = atan(Y / (c |(1, X)|)).
                    int32_t yq = rowQ(fy0 - atanAny(Y * T->sinv[mx]) * ky, h);
                    int y0 = yq >> kQ, yt = yq & ((1 << kQ) - 1);
                    if (y0 >= h - 1) y0 = h - 2, yt = 1 << kQ;
                    T->yoff[i] = y0 * w;
                    T->yty[i] = yt;
                    // Polar faces (+Z; -Z mirrored): lat = atan2(1, c |(X, Y)|), lon = atan2(Y, X).
                    const float X = xl[mx];
                    const float fy = fy0 - (0.5f * kPi - atanAny(c * std::sqrt(X * X + Y * Y))) * ky;
                    T->pyq[0][i] = rowQ(fy, h);
                    T->pyq[1][i] = rowQ(hm1 - fy, h);
                    T->pxq[i] = colQ((atan2f_(Y, X) + kPi) * kx - 0.5f, w);
                }
            }
            for (int f = 0; f < 6; ++f) {
                uint32_t *v = T->v;
                if (f < 4) {
                    const int32_t *sx = T->sx0[f] + mx0, *st = T->stx[f] + mx0;
                    const int wm = w - 1;
                    for (int r = 0; r < kT; ++r)
                        for (int q = 0; q < kT; ++q) {
                            const int i = r * kT + q;
                            const uint8_t *r0 = cloud + T->yoff[i], *r1 = r0 + w;
                            const int x0 = sx[q], x1 = (x0 + 1) & wm, tx = st[q];
                            const int32_t a = r0[x0], b = r0[x1], cc = r1[x0], d = r1[x1];
                            const int32_t top = (a << kQ) + (b - a) * tx, bot = (cc << kQ) + (d - cc) * tx;
                            v[i] = (uint32_t)((top << kQ) + (bot - top) * T->yty[i]);
                        }
                } else {
                    const int32_t *py = T->pyq[f - 4];
                    for (int i = 0; i < kT * kT; ++i) v[i] = bilinearQ(cloud, w, h, py[i], T->pxq[i]);
                }
                // Level 1: the tile's 2 x 2 texels, each the mean of 8 x 8 samples.
                uint8_t *l1 = map + kOffset1 + f * kFace1;
                for (int J = 0; J < 2; ++J)
                    for (int I = 0; I < 2; ++I) {
                        uint32_t sum = 0;
                        for (int r = 0; r < 8; ++r)
                            for (int q = 0; q < 8; ++q) sum += v[(8 * J + r) * kT + 8 * I + q] >> 6;
                        l1[(size_t)(2 * tyi + J) * kStride1 + 2 * txi + I] = (uint8_t)((sum + (1u << 21)) >> 22);
                    }
                // Level 0: the tile's 8 x 8 texels (those on the level), each the mean of 2 x 2.
                uint8_t *l0 = map + kOffset0 + f * kFace0;
                for (int k = 0; k < 8; ++k) {
                    const int j = (my0 + 2 * k - kL0) >> 1;
                    if (j < 0 || j >= kStride0) continue;
                    const uint32_t *a = v + 2 * k * kT, *b = a + kT;
                    uint8_t *o = l0 + (size_t)j * kStride0;
                    for (int l = 0; l < 8; ++l) {
                        const int i = (mx0 + 2 * l - kL0) >> 1;
                        if (i < 0 || i >= kStride0) continue;
                        const uint32_t sum = a[2 * l] + a[2 * l + 1] + b[2 * l] + b[2 * l + 1];
                        o[i] = (uint8_t)((sum + (1u << 23)) >> 24);
                    }
                }
            }
        }
        yieldNow();
    }
    g_mem.free(T);
    return nullptr;
}

// --- The header ---------------------------------------------------------------------------------
uint32_t mapFrame(const uint8_t *map) { return get32(map + kHdrFrame); }
uint16_t mapSource(const uint8_t *map) { return get16(map + kHdrSource); }

uint32_t mapCrc(const uint8_t *map) { return crc32(0, map + kHeaderBytes, kMapBytes - kHeaderBytes); }
void setMapCrc(uint8_t *map) { put32(map + kHdrCrc, mapCrc(map)); }

bool mapLooksRight(const uint8_t *map, size_t n) {
    if (n < (size_t)kHeaderBytes) return false;
    if (get32(map) != kMagic || get16(map + 4) != kVersion || get16(map + 6) != kHeaderBytes) return false;
    if (map[8] != 1 || map[9] != 2) return false;
    if (get16(map + 16) != kN0 || get16(map + 18) != kStride0 || get32(map + 24) != kOffset0) return false;
    if (get16(map + 28) != kN1 || get16(map + 30) != kStride1 || get32(map + 36) != kOffset1) return false;
    if (get32(map + kHdrTotal) != kMapBytes || n < kMapBytes) return false;
    const uint32_t crc = get32(map + kHdrCrc);
    return crc == 0 || crc == mapCrc(map);
}

// --- Time ---------------------------------------------------------------------------------------
int64_t unixTime(int y, int mo, int d, int h, int mi, int s) {
    // Days from 1970-01-01 (H. Hinnant's days_from_civil).
    y -= mo <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const int64_t days = era * 146097 + doe - 719468;
    return days * 86400 + h * 3600 + mi * 60 + s;
}

uint32_t frameFromWarning(const char *warning) {
    if (!warning) return 0;
    const char *p = strstr(warning, "time=");
    if (!p) return 0;
    p += 5;
    int v[6];
    const int len[6] = {4, 2, 2, 2, 2, 2};
    const char sep[6] = {'-', '-', 'T', ':', ':', 0};
    for (int i = 0; i < 6; ++i) {
        v[i] = 0;
        for (int k = 0; k < len[i]; ++k, ++p) {
            if (*p < '0' || *p > '9') return 0;
            v[i] = v[i] * 10 + (*p - '0');
        }
        if (sep[i] && *p++ != sep[i]) return 0;
    }
    if (v[0] < 2000 || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 31 || v[3] > 23 || v[4] > 59 || v[5] > 60) return 0;
    const int64_t t = unixTime(v[0], v[1], v[2], v[3], v[4], v[5]);
    return t > 0 && t < 0xffffffffLL ? (uint32_t)t : 0;
}

}  // namespace clouds
