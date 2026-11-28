// The C versions of the globe's per-pixel loops (globe_kernels.h).
#include "globe_kernels.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

// The shading's sums are spelt out operation by operation, with fused multiply-adds only where
// fma_() says so: then the assembly twin (globe_kernels_fpu.S) can repeat them exactly, and
// the host (whose compiler would otherwise fuse nothing, or something else) gets the same
// bits as the P4. Integer code is unaffected.
#pragma GCC optimize("fp-contract=off")

namespace globe {
namespace kernels {

namespace {
#include "landmask.inc"

// fmadd.s on the P4 (always_inline: the pragma above stops GCC inlining it on its own).
__attribute__((always_inline)) inline float fma_(float a, float b, float c) { return __builtin_fmaf(a, b, c); }

constexpr int N = kLandFaceN;
constexpr float kLandK = 0.5f * N * 256;             // the face coordinate, 8 bits of fraction
constexpr float kLandOff = (0.5f * N - 0.5f) * 256;  // cell centres at .5
constexpr float kLandHi = (N - 1.001f) * 256;        // so that i0 + 1 stays on the face

// The cube face and the position on it (in cells, 8 bits of fraction, cell centres at .5)
// under a direction.
inline void cubeCell(Vec3f n, int& face, float& fu, float& fv) {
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
    int face;
    float fu, fv;
    cubeCell(n, face, fu, fv);
    const int i = std::min(N - 1, std::max(0, (int)fu)), j = std::min(N - 1, std::max(0, (int)fv));
    return (int)((kLandMask[(face * N + j) * (N / 32) + (i >> 5)] >> (i & 31)) & 1u);
}

// Integer bilinear between cell centres; the two cells of a row read from one word (the
// face's last column is never i0, so i0 + 1 is in the same row). m is the largest of the
// three magnitudes whichever face it picks.
int landCoverage(Vec3f n) {
    const float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
    const float m = std::fmax(std::fmax(ax, ay), az);
    float a, b;
    int face;
    if (ax >= ay && ax >= az) {
        face = n.x >= 0 ? 0 : 1, a = n.y, b = n.z;
    } else if (ay >= az) {
        face = n.y >= 0 ? 2 : 3, a = n.x, b = n.z;
    } else {
        face = n.z >= 0 ? 4 : 5, a = n.x, b = n.y;
    }
    const float k = kLandK / m;
    const int iu = (int)std::fmin(std::fmax(fma_(a, k, kLandOff), 0.0f), kLandHi);
    const int iv = (int)std::fmin(std::fmax(fma_(b, k, kLandOff), 0.0f), kLandHi);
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

// --- Shading --------------------------------------------------------------------------------
// Everything a span's rays need, in the order globe_kernels_fpu.S reads it (the K_ offsets
// there; checked below). Colours are RGB565 steps * 64 throughout: scaling every colour term by
// 64 scales each sum's exact value by 64, which rounding keeps, so the * 64 at the end is
// folded in for nothing.
struct ShadeK {
    float u0, du, eA, eR, eF, lv, K1, one;      // 0
    float A[3], R[3], F[3], E[3];               // 8: row, right * 2, fwd, the eye
    float sun[3], sat[3], cosFoot;              // 20
    float landK, landOff, landHi, landScale;    // 27
    float invTw, twO, three, mtwo;              // 31: the terminator, and 3 - 2t
    float c02, c08, s2, o2, c078, c022, c03;    // 35: brightness, the limb's light
    float half, c107, maxRB, maxG;              // 42
    float nO[3], dN[3], dO[3], dD[3];           // 46: night ocean, night land - ocean, day...
    float atm[3], foot[3], space[3];            // 58
    float invGlow, c075, c082, c018;            // 67
    float tab0[6], tab1[6];                     // 71: nO, dO and the same at L = 1 (land)
    int32_t spaceOut[3];                        // 83: space's output
    const uint32_t* mask;                       // 86
};
static_assert(offsetof(ShadeK, A) == 8 * 4 && offsetof(ShadeK, sun) == 20 * 4 && offsetof(ShadeK, landK) == 27 * 4 &&
                  offsetof(ShadeK, invTw) == 31 * 4 && offsetof(ShadeK, c02) == 35 * 4 &&
                  offsetof(ShadeK, half) == 42 * 4 && offsetof(ShadeK, nO) == 46 * 4 &&
                  offsetof(ShadeK, atm) == 58 * 4 && offsetof(ShadeK, invGlow) == 67 * 4 &&
                  offsetof(ShadeK, tab0) == 71 * 4 && offsetof(ShadeK, spaceOut) == 83 * 4 &&
                  offsetof(ShadeK, mask) == 86 * 4,
              "ShadeK as globe_kernels_fpu.S reads it");

namespace {
inline int16_t out16(float c, float hi) { return (int16_t)(int)std::fmin(c, hi); }

void makeK(const ShadeParams& p, float u0, float du, ShadeK& K) {
    K.u0 = u0, K.du = du, K.eA = p.eA, K.eR = p.eR, K.eF = p.eF;
    K.lv = 1.0f + p.v2;
    K.K1 = p.K1, K.one = 1.0f;
    const Vec3f* v[6] = {&p.A, &p.right2, &p.fwd, &p.E, &p.sun, &p.satDir};
    float* dst[6] = {K.A, K.R, K.F, K.E, K.sun, K.sat};
    for (int k = 0; k < 6; ++k) dst[k][0] = v[k]->x, dst[k][1] = v[k]->y, dst[k][2] = v[k]->z;
    K.cosFoot = p.cosFoot;
    K.landK = kLandK, K.landOff = kLandOff, K.landHi = kLandHi, K.landScale = p.landScale;
    K.invTw = p.invTw, K.twO = p.tw * p.invTw, K.three = 3.0f, K.mtwo = -2.0f;
    K.c02 = 0.2f, K.c08 = 0.8f, K.s2 = 1 / 0.45f, K.o2 = 0.3f * K.s2, K.c078 = 0.78f, K.c022 = 0.22f, K.c03 = 0.3f;
    K.half = 0.5f, K.c107 = 1.07f, K.maxRB = 31.0f * 64, K.maxG = 63.0f * 64;
    const Steps* st[7] = {&p.nO, &p.dN, &p.dO, &p.dD, &p.atm, &p.footAdd, &p.space};
    float* sd[7] = {K.nO, K.dN, K.dO, K.dD, K.atm, K.foot, K.space};
    for (int k = 0; k < 7; ++k) sd[k][0] = st[k]->r * 64, sd[k][1] = st[k]->g * 64, sd[k][2] = st[k]->b * 64;
    K.invGlow = p.invGlow, K.c075 = 0.75f, K.c082 = 0.82f, K.c018 = 0.18f;
    // The night and day colours at no land and at all land, as the shading's fma(dN, L, nO)
    // makes them (L = 0 or 65536 / 65536).
    const float L1 = 65536.0f * p.landScale;
    for (int c = 0; c < 3; ++c) {
        K.tab0[c] = fma_(K.dN[c], 0.0f, K.nO[c]), K.tab0[3 + c] = fma_(K.dD[c], 0.0f, K.dO[c]);
        K.tab1[c] = fma_(K.dN[c], L1, K.nO[c]), K.tab1[3 + c] = fma_(K.dD[c], L1, K.dO[c]);
    }
    K.spaceOut[0] = out16(K.space[0], K.maxRB), K.spaceOut[1] = out16(K.space[1], K.maxG);
    K.spaceOut[2] = out16(K.space[2], K.maxRB);
    K.mask = kLandMask;
}

inline float clamp01f(float v) { return std::fmin(std::fmax(v, 0.0f), 1.0f); }
// Hermite smoothstep of x * s + o.
inline float smooth(float x, float s, float o, const ShadeK& K) {
    const float t = clamp01f(fma_(x, s, o));
    return (t * t) * fma_(K.mtwo, t, K.three);
}

// The C: ray i of the span starting at fi0. With K's colours * 64.
void shadeK(const ShadeK& K, float fi0, int n, int16_t* outR, int16_t* outG, int16_t* outB) {
    float fi = fi0;
    for (int i = 0; i < n; ++i, fi += 1.0f) {
        const float u = fma_(K.du, fi, K.u0), u2 = u * u;
        const float e = fma_(-u2, K.eF, fma_(u, K.eR, K.eA));  // E.d
        const float len = u2 + K.lv;                             // |d|
        const float dd = len * len;
        const float D1 = fma_(e, e, -(K.K1 * dd));  // the discriminant, * |d|^2
        const float inv = K.one / dd;
        float d[3];
        for (int c = 0; c < 3; ++c) d[c] = fma_(-K.F[c], u2, fma_(K.R[c], u, K.A[c]));
        float col[3];
        if (D1 >= 0 && e < 0) {
            // On the Earth: the surface point is also its normal.
            const float tn = (e + std::sqrt(D1)) * inv;  // minus the distance along d
            const Vec3f P = {fma_(-d[0], tn, K.E[0]), fma_(-d[1], tn, K.E[1]), fma_(-d[2], tn, K.E[2])};
            const float sd = fma_(P.z, K.sun[2], fma_(P.y, K.sun[1], P.x * K.sun[0]));
            const float L = K.landScale != 0 ? (float)landCoverage(P) * K.landScale : 0.0f;
            const float k = smooth(sd, K.invTw, K.twO, K);  // night 0 .. day 1
            const float bright = fma_(K.c02, std::fmax(sd, 0.0f), K.c08);
            // Towards the limb: a little darker, then into the atmosphere's colour.
            const float edge = fma_(-D1, inv, K.one);  // sin^2 of the angle of view to the surface
            const float e2 = edge * edge, w = (e2 * edge) * K.half;
            const float lit = fma_(K.c078, smooth(sd, K.s2, K.o2, K), K.c022) * w;
            const float keep = fma_(-K.c03, e2, K.one) * (K.one - w);
            const bool foot = fma_(P.z, K.sat[2], fma_(P.y, K.sat[1], P.x * K.sat[0])) > K.cosFoot;
            for (int c = 0; c < 3; ++c) {
                // night(L) + (day(L) bright - night(L)) k
                const float nc = fma_(K.dN[c], L, K.nO[c]), dc = fma_(K.dD[c], L, K.dO[c]);
                float v = fma_(fma_(dc, bright, -nc), k, nc);
                v = fma_(K.atm[c], lit, v * keep);
                if (foot) v = fma_(v, K.c107, K.foot[c]);
                col[c] = v;
            }
        } else {
            // The atmosphere's glow beyond the limb, by the ray's closest height (1 - gl0 = 0
            // at the surface, 1 at the glow's top), or space.
            col[0] = K.space[0], col[1] = K.space[1], col[2] = K.space[2];
            if (e < 0) {
                const float gl0 = fma_(D1 * inv, K.invGlow, K.one);
                if (gl0 > 0) {
                    const float gl = std::fmin(gl0, K.one);
                    const float G = (K.c075 * gl) * (gl * gl);
                    const float s = e * inv;  // the closest point is at -s along d
                    const Vec3f Pc = {fma_(-d[0], s, K.E[0]), fma_(-d[1], s, K.E[1]), fma_(-d[2], s, K.E[2])};
                    const float sd = fma_(Pc.z, K.sun[2], fma_(Pc.y, K.sun[1], Pc.x * K.sun[0]));
                    const float lit = fma_(K.c082, smooth(sd, K.s2, K.o2, K), K.c018) * G;
                    const float keep = K.one - G;
                    for (int c = 0; c < 3; ++c) col[c] = fma_(K.atm[c], lit, K.space[c] * keep);
                }
            }
        }
        outR[i] = out16(col[0], K.maxRB);
        outG[i] = out16(col[1], K.maxG);
        outB[i] = out16(col[2], K.maxRB);
    }
}
}  // namespace

// --- Shading with the Earth texture (docs/EARTH_TEXTURE.md 4-6) ----------------------------------
// ShadeK, then what the texture adds, as globe_kernels_fpu.S's globe_shade_tex_fpu reads it (the
// T_ offsets there; checked below). Colours are RGB565 steps * 64 as above; the texture's own
// colour comes out of the fetch in 32nds of a step, and its land fraction in 32nds.
struct ShadeTexK {
    ShadeK k;                       // 0
    const uint8_t* face[6];         // 87: each face's first stored texel at the frame's level
    int32_t rowBytes;               // 93
    const float* relief;            // 94: 256 x (alpha, beta, land, 0)
    int32_t flags;                  // 95: kTexRelief | kTexLights | kTexGlint
    float kw0, kw1, koff;           // 96: the warp and the texel centres, in 32nds of a texel
    float gs, darkest, two, c32;    // 99: relief gain / 32, its floor, 2, 1/32
    float dN32[3], nm[3];           // 103: night land - ocean per 32nd of land; night share * 2
    float lc[3], lcm[3];            // 109: the lights' colour, and times full scale
    float qs, gain, glintMin, gFs;  // 115: 1 / (255 * 32), the lights' gain, the glint's threshold, F.sun
    float gc[3];                    // 119: the glint's colour times full scale
    float gAs, gRs;                 // 122: A.sun, R.sun (d.sun = A.sun + R.sun u - F.sun u^2)
    float haze, limbDark, m32, c255;  // 124: the limb (TexParams'); TexRay::m's scale and top
    // The clouds (kTexClouds; docs/CLOUDS.md 6): the cloud level matching the texture's, and level 1
    // for the far rays (the texture on level 0, tn^2 > cfar (1 - edge); cfar infinite for none).
    const uint8_t* cface[6];        // 128: each face's first stored texel
    int32_t cdelta[6];              // 134: (32-bit addresses) a texel's cloud = its texture texel / 4 + cdelta[f]
    const uint8_t* cface1[6];       // 140: level 1's faces, for the far rays
    int32_t cstride, cstride1;      // 146: their rows' bytes
    const float* ctab;              // 148: 256 x (opacity, brightness)
    float cfar, ckcO, clift, cdiff;   // 149: the far rays' K; kc = smooth(sd invTw + ckcO); sd + lift; 1 / 0.45
    float cdiffA, cdiffB, cwarm, cgain;  // 153: max - min, min (0.48, 0.52); the tint's slope; the opacity's gain
    float cthru;                    // 157: the lights lost under an opaque cloud (0.65)
    float cday[3], ctint[3], cnight[3];  // 158: the colours times full scale; the tint as day (sunset - 1)
    float cH, cM, cshadow, cemb, clo, chi;  // 167: the shadows (kTexShadows) and the relief's factor's range
    float csdHi, cAB;               // 173: from this sd up the Sun is high on the clouds; cdiffA + cdiffB
    // The night (EARTH_TEXTURE.md 6.3): the lights' curve ql (lin + lin1 ql).
    float lin, lin1;                // 175
    // The clouds' light (CloudLight): its place sd clsc + cloff, at or below 0 the night, at or past
    // clN (its N) the Sun high, between them entry (int) place.
    const float* clight;            // 177
    float clsc, cloff, clN;         // 178
    float cpad;                     // 181
};
static_assert(sizeof(void*) != 4 ||
                  (offsetof(ShadeTexK, face) == 87 * 4 && offsetof(ShadeTexK, rowBytes) == 93 * 4 &&
                   offsetof(ShadeTexK, flags) == 95 * 4 && offsetof(ShadeTexK, kw0) == 96 * 4 &&
                   offsetof(ShadeTexK, gs) == 99 * 4 && offsetof(ShadeTexK, dN32) == 103 * 4 &&
                   offsetof(ShadeTexK, lc) == 109 * 4 && offsetof(ShadeTexK, qs) == 115 * 4 &&
                   offsetof(ShadeTexK, gc) == 119 * 4 && offsetof(ShadeTexK, gAs) == 122 * 4 &&
                   offsetof(ShadeTexK, haze) == 124 * 4 && offsetof(ShadeTexK, cface) == 128 * 4 &&
                   offsetof(ShadeTexK, cdelta) == 134 * 4 && offsetof(ShadeTexK, cface1) == 140 * 4 &&
                   offsetof(ShadeTexK, cstride) == 146 * 4 && offsetof(ShadeTexK, ctab) == 148 * 4 &&
                   offsetof(ShadeTexK, cfar) == 149 * 4 && offsetof(ShadeTexK, cdiffA) == 153 * 4 &&
                   offsetof(ShadeTexK, cthru) == 157 * 4 && offsetof(ShadeTexK, cday) == 158 * 4 &&
                   offsetof(ShadeTexK, ctint) == 161 * 4 && offsetof(ShadeTexK, cnight) == 164 * 4 &&
                   offsetof(ShadeTexK, cH) == 167 * 4 && offsetof(ShadeTexK, csdHi) == 173 * 4 &&
                   offsetof(ShadeTexK, lin) == 175 * 4 && offsetof(ShadeTexK, clight) == 177 * 4 &&
                   offsetof(ShadeTexK, clsc) == 178 * 4 && sizeof(ShadeTexK) == 182 * 4),
              "ShadeTexK as globe_kernels_fpu.S reads it");
static_assert(sizeof(TexRay) == 8 && offsetof(TexRay, iv) == 2 && offsetof(TexRay, g) == 4 && offsetof(TexRay, m) == 6 &&
                  offsetof(TexRay, face) == 7,
              "TexRay as globe_kernels_fpu.S writes it");

namespace {
void cloudConsts(const ShadeParams& p, ShadeTexK& T);

void makeTexK(const ShadeParams& p, float u0, float du, ShadeTexK& T) {
    makeK(p, u0, du, T.k);
    const TexParams& x = p.tex;
    for (int f = 0; f < 6; ++f) T.face[f] = x.level + (size_t)f * x.faceBytes;
    T.rowBytes = x.rowBytes;
    T.relief = x.relief;
    T.flags = (int32_t)x.flags;
    // iu = (int)(x (kw0 + kw1 x^2) + koff): s (N/2) + N/2 + 0.5 texels, in 32nds.
    const float h = 16.0f * (float)x.n;
    T.kw0 = h * x.warpC0, T.kw1 = h * x.warpC1, T.koff = h + 16.0f;
    T.gs = x.reliefGain * (1.0f / 32), T.darkest = x.darkest, T.two = 2.0f, T.c32 = 1.0f / 32;
    const float full[3] = {31.0f * 64, 63.0f * 64, 31.0f * 64};
    const float nm[3] = {x.nightMul.r, x.nightMul.g, x.nightMul.b};
    const float lc[3] = {x.lightColour.r, x.lightColour.g, x.lightColour.b};
    const float gc[3] = {x.glintColour.r, x.glintColour.g, x.glintColour.b};
    const float no[3] = {x.nightOcean.r, x.nightOcean.g, x.nightOcean.b};
    const float nl[3] = {x.nightLand.r, x.nightLand.g, x.nightLand.b};
    // The night (EARTH_TEXTURE.md 6.3): the texture's own night colours in place of the flat ones;
    // the atmosphere's light at the rim and past it fainter at night (the day's sum kept at 1); the
    // footprint's lift a share of the flat colours' (by day its x1.07 marks it).
    const float footLift = std::fmin(std::fmax(x.footLift, 0.0f), 1.0f);
    for (int c = 0; c < 3; ++c) {
        T.k.nO[c] = no[c] * full[c];
        T.k.dN[c] = nl[c] * full[c] - T.k.nO[c];
        T.dN32[c] = T.k.dN[c] * (1.0f / 32);
        T.nm[c] = nm[c] * 2.0f;  // the colour's 32nds of a step to 64ths
        T.lc[c] = lc[c], T.lcm[c] = lc[c] * full[c];
        T.gc[c] = gc[c] * full[c];
        T.k.foot[c] = T.k.foot[c] * footLift;
    }
    T.k.c022 = x.rimNight, T.k.c078 = 1.0f - x.rimNight;
    T.k.c018 = x.glowNight, T.k.c082 = 1.0f - x.glowNight;
    T.lin = x.lightsLin, T.lin1 = 1.0f - x.lightsLin;
    T.qs = 1.0f / (255.0f * 32.0f), T.gain = x.lightGain, T.glintMin = x.glintMin;
    // The ray's d.sun, for the glint, from the row's: d = A + R u - F u^2.
    T.gAs = fma_(p.A.z, p.sun.z, fma_(p.A.y, p.sun.y, p.A.x * p.sun.x));
    T.gRs = fma_(p.right2.z, p.sun.z, fma_(p.right2.y, p.sun.y, p.right2.x * p.sun.x));
    T.gFs = fma_(p.fwd.z, p.sun.z, fma_(p.fwd.y, p.sun.y, p.fwd.x * p.sun.x));
    T.haze = x.haze, T.limbDark = x.limbDark, T.m32 = 32.0f, T.c255 = 255.0f;
    T.clight = nullptr, T.clsc = T.cloff = T.clN = 0, T.cpad = 0;
    // The clouds: no map or no light table, no clouds (and no shadows without them).
    if (!x.cloud || !x.cloudTab || !x.cloudLight) T.flags &= ~(int32_t)(kTexClouds | kTexShadows);
    if (!(T.flags & kTexClouds)) {
        T.flags &= ~(int32_t)kTexShadows;
        return;
    }
    const uint8_t* far = x.cloudFar ? x.cloudFar : x.cloud;
    for (int f = 0; f < 6; ++f) {
        T.cface[f] = x.cloud + (size_t)f * x.cloudFaceBytes;
        T.cface1[f] = x.cloudFar ? far + (size_t)f * x.cloudFarFaceBytes : T.cface[f];
        // The assembly's way to a texel's cloud from its texture texel (4 bytes a texel to 1, the
        // same rows): (address >> 2) + cdelta[f], in 32-bit addresses.
        T.cdelta[f] = (int32_t)((uint32_t)(uintptr_t)T.cface[f] - ((uint32_t)(uintptr_t)T.face[f] >> 2));
    }
    T.cstride = x.cloudRowBytes;
    T.cstride1 = x.cloudFar ? x.cloudFarRowBytes : x.cloudRowBytes;
    T.ctab = x.cloudTab;
    T.cfar = x.cloudFar ? x.cloudFarK : INFINITY;
    cloudConsts(p, T);
    T.clight = x.cloudLight->e, T.clsc = x.cloudLight->scale, T.cloff = x.cloudLight->off;
    T.clN = (float)kCloudLightN;
}

// The clouds' look in ShadeTexK (CLOUDS.md 11.1) from p's: T's terminator (T.k.twO) already made.
void cloudConsts(const ShadeParams& p, ShadeTexK& T) {
    const TexParams& x = p.tex;
    const float full[3] = {31.0f * 64, 63.0f * 64, 31.0f * 64};
    T.ckcO = fma_(x.cloudLift, p.invTw, T.k.twO);
    T.clift = x.cloudLift;
    T.cdiff = 1.0f / x.cloudDiffuseSd;
    T.cdiffA = x.cloudDiffuseMax - x.cloudDiffuseMin, T.cdiffB = x.cloudDiffuseMin;
    T.cwarm = x.cloudSunsetW, T.cgain = x.cloudGain;
    T.cthru = 1.0f - x.cloudLightsThrough;
    const float day[3] = {x.cloudDay.r, x.cloudDay.g, x.cloudDay.b};
    const float sun[3] = {x.cloudSunset.r, x.cloudSunset.g, x.cloudSunset.b};
    const float night[3] = {x.cloudNight.r, x.cloudNight.g, x.cloudNight.b};
    for (int c = 0; c < 3; ++c) {
        T.cday[c] = day[c] * full[c];
        T.ctint[c] = (day[c] * (sun[c] - 1.0f)) * full[c];
        T.cnight[c] = night[c] * full[c];
    }
    T.cH = x.cloudHeight, T.cM = x.cloudShadowMax, T.cshadow = x.cloudShadow;
    T.cemb = x.cloudEmboss * (1.0f / (32.0f * 255.0f));
    T.clo = 0.55f, T.chi = 1.15f;
    // Where the clouds' light stops changing with the Sun's height: kc 1 (its smoothstep's t past 1),
    // the brightness's ramp at its top, no sunset warmth - each with a margin of 0.01 in sd, far past
    // any rounding, so that the shading's shortcut above it is the formula's own value. 3 (never) if
    // a look never gets there.
    float hi = -1.0f;
    const float lims[3][2] = {{p.invTw, (1.0f - T.ckcO) / p.invTw}, {T.cdiff, 1.0f / T.cdiff - T.clift},
                              {T.cwarm, 1.0f / T.cwarm - T.clift}};
    for (const auto& l : lims) hi = l[0] > 0.0f ? std::fmax(hi, l[1]) : 3.0f;
    T.csdHi = std::fmin(hi + 0.01f, 3.0f);
    T.cAB = fma_(T.cdiffA, 1.0f, T.cdiffB);
}

// A cloud level's value at (iu, iv) (32nds of a texel, as the texture fetch's), bilinear one axis
// after the other: 32 times the stored value (0 .. 8160), rounded down.
inline int32_t cloudBilinear(const uint8_t* face, int32_t stride, int32_t iu, int32_t iv) {
    const int32_t fu = iu & 31, fv = iv & 31;
    const uint8_t* c0 = face + (iv >> 5) * stride + (iu >> 5);
    const uint8_t* c1 = c0 + stride;
    const int32_t top = ((int32_t)c0[0] << 5) + ((int32_t)c0[1] - c0[0]) * fu;
    const int32_t bot = ((int32_t)c1[0] << 5) + ((int32_t)c1[1] - c1[0]) * fu;
    return ((top << 5) + (bot - top) * fv) >> 5;
}

inline uint32_t rd16(const uint8_t* q) { return (uint32_t)q[0] | ((uint32_t)q[1] << 8); }
// An RGB565 colour spread for a blend of all three channels at once: G at bit 21, R at 11, B at 0.
inline uint32_t spread565(uint32_t c) { return (c | (c << 16)) & 0x07E0F81Fu; }

// The C: shadeK with the texture's surface (EARTH_TEXTURE.md 6). The geometry, the terminator and the
// glow are shadeK's, operation for operation; the limb thinner (TexParams::haze). rays: each ray's
// TexRay too, when not null.
void shadeTexK(const ShadeTexK& T, float fi0, int n, int16_t* outR, int16_t* outG, int16_t* outB,
               TexRay* rays) {
    const ShadeK& K = T.k;
    float fi = fi0;
    for (int i = 0; i < n; ++i, fi += 1.0f) {
        const float u = fma_(K.du, fi, K.u0), u2 = u * u;
        const float e = fma_(-u2, K.eF, fma_(u, K.eR, K.eA));  // E.d
        const float len = u2 + K.lv;                             // |d|
        const float dd = len * len;
        const float D1 = fma_(e, e, -(K.K1 * dd));
        const float inv = K.one / dd;
        float d[3];
        for (int c = 0; c < 3; ++c) d[c] = fma_(-K.F[c], u2, fma_(K.R[c], u, K.A[c]));
        float col[3];
        if (D1 >= 0 && e < 0) {
            const float sq = std::sqrt(D1);
            const float tn = (e + sq) * inv;
            const Vec3f P = {fma_(-d[0], tn, K.E[0]), fma_(-d[1], tn, K.E[1]), fma_(-d[2], tn, K.E[2])};
            const float sd = fma_(P.z, K.sun[2], fma_(P.y, K.sun[1], P.x * K.sun[0]));
            const float k = smooth(sd, K.invTw, K.twO, K);  // night 0 .. day 1
            const float sdp = std::fmax(sd, 0.0f);
            const float bright = fma_(K.c02, sdp, K.c08);
            // The limb: the haze edge^12 (only near the rim), the darkening edge^4.
            const float edge = fma_(-D1, inv, K.one);
            const float e2 = edge * edge, e4 = e2 * e2, w = ((e4 * e4) * e4) * T.haze;
            const float lit = fma_(K.c078, smooth(sd, K.s2, K.o2, K), K.c022) * w;
            const float keep = fma_(-T.limbDark, e4, K.one) * (K.one - w);
            const bool foot = fma_(P.z, K.sat[2], fma_(P.y, K.sat[1], P.x * K.sat[0])) > K.cosFoot;
            // The Sun's glint: the ray mirrored in the surface, its cosine to the Sun
            // (d.sun + 2 sqrt(D1) sd) / |d| (-(d.n) |d| = sqrt(D1)), to the 16th, by the Sun's height.
            float gpre = 0;
            if (T.flags & kTexGlint) {
                const float ilen = len * inv;  // 1 / |d|
                const float dsi = fma_(-T.gFs, u2, fma_(T.gRs, u, T.gAs)) * ilen;
                const float sqi = (sq + sq) * ilen;
                const float rs = fma_(sqi, sd, dsi);
                if (rs > T.glintMin) {
                    float g = rs * rs;
                    g = g * g, g = g * g, g = g * g;
                    gpre = g * sdp;
                }
            }
            // The face, the position on it, and the Sun's slope term's axes (EARTH_TEXTURE.md 4.1, 6).
            const float ax = std::fabs(P.x), ay = std::fabs(P.y), az = std::fabs(P.z);
            const float r = K.one / std::fmax(std::fmax(ax, ay), az);
            int f;
            float a, b, Sa, Sb;
            if (ax >= ay && ax >= az) {
                f = P.x >= 0 ? 0 : 1, a = P.y, b = P.z, Sa = K.sun[1], Sb = K.sun[2];
            } else if (ay >= az) {
                f = P.y >= 0 ? 2 : 3, a = P.x, b = P.z, Sa = K.sun[0], Sb = K.sun[2];
            } else {
                f = P.z >= 0 ? 4 : 5, a = P.x, b = P.y, Sa = K.sun[0], Sb = K.sun[1];
            }
            const float TA = fma_(-a, sd, Sa), TB = fma_(-b, sd, Sb);
            const float xa = a * r, xb = b * r;
            const int iu = (int)fma_(xa, fma_(T.kw1, xa * xa, T.kw0), T.koff);
            const int iv = (int)fma_(xb, fma_(T.kw1, xb * xb, T.kw0), T.koff);
            // The four texels: (i0, j0) and the next along each axis, 5 bits of fraction.
            const int fu = iu & 31, fv = iv & 31;
            const uint8_t* t0 = T.face[f] + (iv >> 5) * T.rowBytes + 4 * (iu >> 5);
            const uint8_t* t1 = t0 + T.rowBytes;
            const int w11 = (fu * fv) >> 5, w01 = fu - w11, w10 = fv - w11, w00 = 32 - fu - fv + w11;
            const uint32_t s = spread565(rd16(t0)) * (uint32_t)w00 + spread565(rd16(t0 + 4)) * (uint32_t)w01 +
                               spread565(rd16(t1)) * (uint32_t)w10 + spread565(rd16(t1 + 4)) * (uint32_t)w11;
            const float C[3] = {(float)(int)((s >> 11) & 1023), (float)(int)(s >> 21), (float)(int)(s & 1023)};
            const int c00 = t0[2], c01 = t0[6], c10 = t1[2], c11 = t1[6];
            const bool allWater = (c00 & c01 & c10 & c11) == 255;
            const bool day = k >= K.one, night = !(k > 0.0f);
            const bool glint = gpre > 0.0f && !night;
            // The clouds (CLOUDS.md 6): the cloudiness under the ray with the texture's place and weights
            // (the far rays from level 1, one axis after the other), and with the shadows one more sample
            // towards the Sun at the cloud's height, for the clouds whose tops the Sun lights (kc > 0).
            const bool clouds = (T.flags & kTexClouds) != 0, shadows = (T.flags & kTexShadows) != 0;
            int32_t v32 = 0, vs32 = 0;
            float A = 0, cbr = 0, omA = K.one, As = 0, thru = K.one;
            // The cloud's place in its light table (CloudLight): above 0 its top is lit (CLOUDS.md 11.7).
            const float ct = fma_(sd, T.clsc, T.cloff);
            if (clouds) {
                const bool far = T.cfar * (K.one - edge) < tn * tn;
                if (shadows && ct > 0.0f) {
                    // P + (sun - P sd) min(H / sd, M): the offset H tan z, or M sin z with the Sun low.
                    const float off = T.cH <= T.cM * sd ? T.cH / sd : T.cM;
                    const float qx = fma_(fma_(-P.x, sd, K.sun[0]), off, P.x);
                    const float qy = fma_(fma_(-P.y, sd, K.sun[1]), off, P.y);
                    const float qz = fma_(fma_(-P.z, sd, K.sun[2]), off, P.z);
                    const float bx = std::fabs(qx), by = std::fabs(qy), bz = std::fabs(qz);
                    const float qr = K.one / std::fmax(std::fmax(bx, by), bz);
                    int g;
                    float qa, qb;
                    if (bx >= by && bx >= bz) {
                        g = qx >= 0 ? 0 : 1, qa = qy, qb = qz;
                    } else if (by >= bz) {
                        g = qy >= 0 ? 2 : 3, qa = qx, qb = qz;
                    } else {
                        g = qz >= 0 ? 4 : 5, qa = qx, qb = qy;
                    }
                    const float ya = qa * qr, yb = qb * qr;
                    const int su = (int)fma_(ya, fma_(T.kw1, ya * ya, T.kw0), T.koff);
                    const int sv = (int)fma_(yb, fma_(T.kw1, yb * yb, T.kw0), T.koff);
                    vs32 = far ? cloudBilinear(T.cface1[g], T.cstride1, (su + 48) >> 2, (sv + 48) >> 2)
                               : cloudBilinear(T.cface[g], T.cstride, su, sv);
                    if (vs32 >= kCloudMin32) As = T.ctab[2 * (vs32 >> 5)] * T.cgain;
                }
                if (!far) {
                    const uint8_t* q0 = T.cface[f] + (iv >> 5) * T.cstride + (iu >> 5);
                    const uint8_t* q1 = q0 + T.cstride;
                    v32 = q0[0] * w00 + q0[1] * w01 + q1[0] * w10 + q1[1] * w11;
                } else {
                    v32 = cloudBilinear(T.cface1[f], T.cstride1, (iu + 48) >> 2, (iv + 48) >> 2);
                }
                if (v32 >= kCloudMin32) {
                    A = T.ctab[2 * (v32 >> 5)] * T.cgain, cbr = T.ctab[2 * (v32 >> 5) + 1];
                    omA = K.one - A;
                }
            }
            float br = bright, L = 0;
            if (!allWater && (((T.flags & kTexRelief) && !night) || !day || glint)) {
                const float W00 = (float)w00, W01 = (float)w01, W10 = (float)w10, W11 = (float)w11;
                const float *e00 = T.relief + 4 * c00, *e01 = T.relief + 4 * c01, *e10 = T.relief + 4 * c10,
                            *e11 = T.relief + 4 * c11;
                if ((T.flags & kTexRelief) && !night) {
                    const float al = fma_(W11, e11[0], fma_(W10, e10[0], fma_(W01, e01[0], W00 * e00[0])));
                    const float be = fma_(W11, e11[1], fma_(W10, e10[1], fma_(W01, e01[1], W00 * e00[1])));
                    const float rel = fma_(be, TB, al * TA);  // 32 (sun . t)
                    br = std::fmax(fma_(-rel, T.gs, bright), T.darkest);
                }
                if (!day || glint) L = fma_(W11, e11[2], fma_(W10, e10[2], fma_(W01, e01[2], W00 * e00[2])));
            }
            // The ground in a cloud's shadow (the less, the more of it the ray's own cloud hides).
            if (shadows) br = br * fma_(-(T.cshadow * As), omA, K.one);
            const float br2 = br * T.two;
            for (int c = 0; c < 3; ++c) {
                if (day) {
                    col[c] = C[c] * br2;
                } else {
                    const float nc = fma_(C[c], T.nm[c], fma_(T.dN32[c], L, K.nO[c]));
                    col[c] = night ? nc : fma_(fma_(C[c], br2, -nc), k, nc);
                }
            }
            if (glint) {
                const float g = (gpre * fma_(-L, T.c32, K.one)) * k;
                for (int c = 0; c < 3; ++c) col[c] = fma_(T.gc[c], g, col[c]);
            }
            float mf = br2 * k;  // TexRay's share of the texture in the colour, so far
            // The cloud's light by its place in the light table: past its top the Sun is high on the
            // cloud, at or below its foot the cloud's top is in the night, between them its entry
            // (int) place.
            if (v32 >= kCloudMin32 && ct >= T.clN) {
                // The cloud with the Sun high on it: the formula's values there (kc 1, the brightness at
                // its top, no warmth), in fewer steps.
                float cb = T.cAB * cbr;
                if (shadows) cb = cb * std::fmin(std::fmax(fma_(-(float)(vs32 - v32), T.cemb, K.one), T.clo), T.chi);
                for (int c = 0; c < 3; ++c) col[c] = fma_(fma_(cb, T.cday[c], -col[c]), A, col[c]);
                mf = mf * omA;
                thru = fma_(-T.cthru, A, K.one);
            } else if (v32 >= kCloudMin32 && !(ct > 0.0f)) {
                // The cloud by night (kc 0 at and below the table's foot): faint and cool.
                for (int c = 0; c < 3; ++c) col[c] = fma_(T.cnight[c] - col[c], A, col[c]);
                mf = mf * omA;
                thru = fma_(-T.cthru, A, K.one);
            } else if (v32 >= kCloudMin32) {
                // The cloud over the ground (and the glint) in the twilight band: lit by the Sun past the
                // ground's terminator (kc), dimmer with the Sun low, warm as it sets on it, faint by night -
                // all of it by sd alone, from the look's table (CloudLight): cc = cb P + N.
                const float* e = T.clight + 8 * (int)ct;
                float cb = cbr;
                if (shadows)  // the relief: a side away from the Sun (its cloudiness rising that way) darker
                    cb = cb * std::fmin(std::fmax(fma_(-(float)(vs32 - v32), T.cemb, K.one), T.clo), T.chi);
                for (int c = 0; c < 3; ++c) col[c] = fma_(fma_(cb, e[c], e[4 + c]) - col[c], A, col[c]);
                mf = mf * omA;
                thru = fma_(-T.cthru, A, K.one);
            }
            if ((T.flags & kTexLights) && !day) {
                const int q = t0[3] * w00 + t0[7] * w01 + t1[3] * w10 + t1[7] * w11;
                if (q != 0) {
                    const float ql = (float)q * T.qs;
                    float lg = (ql * fma_(ql, T.lin1, T.lin)) * fma_(-T.gain, k, T.gain);
                    if (clouds) lg = lg * thru;  // the towns' light through the clouds
                    // Screen: col + l (full - col), so that bright towns roll off and never clip.
                    for (int c = 0; c < 3; ++c) col[c] = fma_(lg, fma_(-T.lc[c], col[c], T.lcm[c]), col[c]);
                }
            }
            for (int c = 0; c < 3; ++c) {
                float v = fma_(K.atm[c], lit, col[c] * keep);
                if (foot) v = fma_(v, K.c107, K.foot[c]);
                col[c] = v;
            }
            if (rays) {
                // For the per-pixel detail: the texture colour's share in the day colour, through the
                // limb and the footprint (a 32nd of a step of texture to a 64th of output: 2 br), and
                // what of it a cloud leaves.
                mf = mf * keep;
                if (foot) mf = mf * K.c107;
                mf = mf * T.m32;
                TexRay& q = rays[i];
                q.iu = (uint16_t)iu, q.iv = (uint16_t)iv, q.g = (uint16_t)(s >> 21);
                q.m = (uint8_t)(int)std::fmin(std::fmax(mf, 0.0f), T.c255), q.face = (uint8_t)(4 * f);
            }
        } else {
            if (rays) rays[i] = TexRay{0, 0, 0, 0, kNoFace};
            col[0] = K.space[0], col[1] = K.space[1], col[2] = K.space[2];
            if (e < 0) {
                const float gl0 = fma_(D1 * inv, K.invGlow, K.one);
                if (gl0 > 0) {
                    const float gl = std::fmin(gl0, K.one);
                    const float G = (K.c075 * gl) * (gl * gl);
                    const float s = e * inv;
                    const Vec3f Pc = {fma_(-d[0], s, K.E[0]), fma_(-d[1], s, K.E[1]), fma_(-d[2], s, K.E[2])};
                    const float sd = fma_(Pc.z, K.sun[2], fma_(Pc.y, K.sun[1], Pc.x * K.sun[0]));
                    const float lit = fma_(K.c082, smooth(sd, K.s2, K.o2, K), K.c018) * G;
                    const float keep = K.one - G;
                    for (int c = 0; c < 3; ++c) col[c] = fma_(K.atm[c], lit, K.space[c] * keep);
                }
            }
        }
        outR[i] = out16(col[0], K.maxRB);
        outG[i] = out16(col[1], K.maxG);
        outB[i] = out16(col[2], K.maxRB);
    }
}
}  // namespace

bool texLevel(const uint8_t* file, int level, TexParams& tp, float* texel0, int* levelsOut) {
    if (!file || level < 0 || level > 1) return false;
    uint32_t magic, total;
    uint16_t version, headerBytes;
    std::memcpy(&magic, file, 4);
    std::memcpy(&version, file + 4, 2);
    std::memcpy(&headerBytes, file + 6, 2);
    std::memcpy(&total, file + 28, 4);
    const int texelBytes = file[8], levels = file[9];
    // The relief table at 128 and the lights' at 4224 inside the header; 16-byte aligned where the
    // file is.
    if (magic != 0x4550564fu || version != 1 || texelBytes != 4 || levels < 1 || headerBytes < 5248 ||
        ((uintptr_t)file & 3) != 0 || level >= levels)
        return false;
    auto levelAt = [&](int l, uint16_t& n, uint32_t& faceBytes, uint32_t& offset) {
        uint16_t stride;
        std::memcpy(&n, file + 32 + 16 * l, 2);
        std::memcpy(&stride, file + 34 + 16 * l, 2);
        std::memcpy(&faceBytes, file + 36 + 16 * l, 4);
        std::memcpy(&offset, file + 40 + 16 * l, 4);
        return n >= 2 && stride == n + 2 && faceBytes == 4u * stride * stride && offset >= headerBytes &&
               (offset & 3) == 0 && offset + 6ull * faceBytes <= total;
    };
    uint16_t n0, n;
    uint32_t fb0, off0, faceBytes, offset;
    if (!levelAt(0, n0, fb0, off0) || !levelAt(level, n, faceBytes, offset)) return false;
    float c0, c1;
    std::memcpy(&c0, file + 12, 4);
    std::memcpy(&c1, file + 16, 4);
    // The warp must take a face's edge (x = 1) to its edge (C0 + C1 = 1), or the fetch's indices
    // leave the 1-texel border: a damaged or foreign file is refused, not read past its end.
    if (!std::isfinite(c0) || !std::isfinite(c1) || std::fabs(c0 + c1 - 1.0f) > 1e-4f) return false;
    tp.warpC0 = c0, tp.warpC1 = c1;
    tp.level = file + offset;
    tp.n = n;
    tp.faceBytes = (int32_t)faceBytes;
    tp.rowBytes = 4 * (n + 2);
    tp.relief = reinterpret_cast<const float*>(file + 128);
    // Level 0's texel at a face's centre (the warp makes it about 1.06 times the plain cube's).
    if (texel0) *texel0 = 0.5f * 3.14159265f / n0 * 1.06f;
    if (levelsOut) *levelsOut = levels;
    return true;
}

bool cloudLevel(const uint8_t* map, int level, const uint8_t*& base, int& n, int32_t& faceBytes) {
    if (!map || level < 0 || level > 1) return false;
    uint32_t magic, total, fb, offset;
    uint16_t version, headerBytes, nn, stride;
    std::memcpy(&magic, map, 4);
    std::memcpy(&version, map + 4, 2);
    std::memcpy(&headerBytes, map + 6, 2);
    std::memcpy(&total, map + 48, 4);
    const int texelBytes = map[8], levels = map[9];
    if (magic != 0x4350564fu || version != 1 || headerBytes < 64 || texelBytes != 1 || level >= levels) return false;
    std::memcpy(&nn, map + 16 + 12 * level, 2);
    std::memcpy(&stride, map + 18 + 12 * level, 2);
    std::memcpy(&fb, map + 20 + 12 * level, 4);
    std::memcpy(&offset, map + 24 + 12 * level, 4);
    if (nn < 2 || stride != nn + 2 || fb != (uint32_t)stride * stride || offset < headerBytes ||
        offset + 6ull * fb > total)
        return false;
    base = map + offset, n = nn, faceBytes = (int32_t)fb;
    return true;
}

namespace {
struct CloudTable {
    float t[512];
    CloudTable() {
        for (int v = 0; v < 256; ++v) {
            const float c = (float)v * (1.0f / 127.5f);
            const float s = std::fmin(c, 1.0f);
            const float op = v < kCloudMinV ? 0.0f : 0.97f * ((s * s) * (3.0f - 2.0f * s));
            t[2 * v] = op;
            t[2 * v + 1] = 0.76f + 0.24f * std::fmin(std::fmax(c - 1.0f, 0.0f), 1.0f);
        }
    }
};
const CloudTable g_cloudTable;  // made before main(), before any core draws
}  // namespace

const float* cloudTable() { return g_cloudTable.t; }

void cloudLight(const ShadeParams& p, CloudLight& out) {
    ShadeTexK T;
    T.k.twO = p.tw * p.invTw;  // as makeK()
    T.k.one = 1.0f, T.k.three = 3.0f, T.k.mtwo = -2.0f;
    cloudConsts(p, T);
    const float key[18] = {p.invTw,  T.ckcO,     T.clift,    T.cdiff,     T.cdiffA,    T.cdiffB,
                           T.cwarm,  T.cday[0],  T.cday[1],  T.cday[2],   T.ctint[0],  T.ctint[1],
                           T.ctint[2], T.cnight[0], T.cnight[1], T.cnight[2], T.csdHi, 1.0f};
    uint32_t bits[18];
    std::memcpy(bits, key, sizeof bits);
    if (!std::memcmp(bits, out.key, sizeof bits)) return;
    // The band: from where kc's t is 0 (sd = -ckcO / invTw: the night below) to csdHi (the Sun high
    // above), within [-1, 1] (and all of it for a look whose terminator runs the other way). The
    // shading takes the night's colour at or below place 0, the high Sun's at or past N.
    float lo = -1.0f, hi = std::fmin(T.csdHi, 1.0f);
    if (p.invTw > 0.0f) lo = std::fmax(-T.ckcO / p.invTw, -1.0f);
    if (!(hi - lo > 1e-3f)) lo = -1.0f, hi = 1.0f;
    out.scale = (float)kCloudLightN / (hi - lo);
    out.off = -lo * out.scale;
    for (int i = 0; i < kCloudLightN; ++i) {
        // The formula (shadeTexK's before the table) at the step's middle.
        const float sd = lo + ((float)i + 0.5f) / out.scale;
        const float sdl = std::fmax(sd + T.clift, 0.0f);
        const float kc = smooth(sd, p.invTw, T.ckcO, T.k);
        const float D = fma_(T.cdiffA, std::fmin(sdl * T.cdiff, 1.0f), T.cdiffB);
        const float warm = std::fmax(fma_(-T.cwarm, sdl, 1.0f), 0.0f);
        float* e = out.e + 8 * i;
        for (int c = 0; c < 3; ++c) {
            float X = T.cday[c];
            if (warm > 0.0f) X = fma_(warm, T.ctint[c], X);
            e[c] = (kc * D) * X;
            e[4 + c] = fma_(-kc, T.cnight[c], T.cnight[c]);
        }
        e[3] = e[7] = 0.0f;
    }
    std::memcpy(out.key, bits, sizeof bits);
}

static_assert(sizeof(ShadeTexK) <= sizeof(ShadePrep::k) && sizeof(ShadeK) <= sizeof(ShadePrep::k) &&
                  alignof(ShadeTexK) <= 8 && alignof(ShadeK) <= 8,
              "ShadePrep holds the kernels' constants");

void prepareShade(const ShadeParams& p, ShadePrep& out) {
    out.tex = p.tex.level != nullptr;
    if (out.tex)
        makeTexK(p, 0.0f, 0.0f, *reinterpret_cast<ShadeTexK*>(out.k));
    else
        makeK(p, 0.0f, 0.0f, *reinterpret_cast<ShadeK*>(out.k));
}

namespace {
// The row's and the span's fields of ShadeK (and ShadeTexK's gAs), as makeK() and makeTexK() make them.
ShadeK& rowK(ShadePrep& prep, const ShadeParams& p, float u0, float du) {
    ShadeK& K = prep.tex ? reinterpret_cast<ShadeTexK*>(prep.k)->k : *reinterpret_cast<ShadeK*>(prep.k);
    K.u0 = u0, K.du = du, K.eA = p.eA;
    K.lv = 1.0f + p.v2;
    K.A[0] = p.A.x, K.A[1] = p.A.y, K.A[2] = p.A.z;
    if (prep.tex)
        reinterpret_cast<ShadeTexK*>(prep.k)->gAs = fma_(p.A.z, p.sun.z, fma_(p.A.y, p.sun.y, p.A.x * p.sun.x));
    return K;
}
}  // namespace

void shadeSpanC(const ShadeParams& p, float u0, float du, int n, int16_t* r, int16_t* g, int16_t* b, TexRay* rays) {
    if (p.tex.level) {
        ShadeTexK T;
        makeTexK(p, u0, du, T);
        shadeTexK(T, 0.0f, n, r, g, b, rays);
        return;
    }
    ShadeK K;
    makeK(p, u0, du, K);
    shadeK(K, 0.0f, n, r, g, b);
}

void lineSpanC(const LineSpan& l) {
    auto enc = [&l](uint16_t v) { return l.swap ? (uint16_t)((v >> 8) | (v << 8)) : v; };
    for (int i = l.i0; i < l.i1; ++i) {
        const float yc = fma_(l.slope, (float)i + l.xoff, l.y0);
        const float top = yc - l.hw, bot = yc + l.hw;
        const int j0 = (int)std::floor(top), j1 = (int)std::floor(bot);
        for (int j = j0; j <= j1; ++j) {
            const float cov = std::fmin(bot, (float)(j + 1)) - std::fmax(top, (float)j);
            if (!(cov > 0)) continue;
            const uint32_t a = (uint32_t)fma_(cov, l.alpha32, 0.5f);
            if (a == 0) continue;
            const int x = l.steep ? j : i, y = l.steep ? i : j;
            if ((unsigned)x >= (unsigned)l.w || y < l.ylo || y >= l.yhi) continue;
            uint16_t& p = l.px[(size_t)y * l.stride + x];
            p = a >= 32 ? enc(l.colour) : enc(blend565(enc(p), l.colour, a));
        }
    }
}

// The texture's per-pixel detail (globe_kernels.h): for each block and each of its rows drawn, the
// blend as expandRow565C makes it, plus the texture's green at the pixel (bilinear from the four
// texels round it: rows of the face, 5 bits of fraction) less the rays' (y), times m, into green
// and half into red and blue, each channel clamped to its range.
void detailBlocksC(const DetailArgs& a) {
    constexpr int32_t kTopRB = (32 << 14) - 1, kTopG = (64 << 14) - 1;
    for (int bi = 0; bi < a.n; ++bi) {
        const DetailBlock& d = a.blocks[bi];
        for (int r = a.r0; r < a.r0 + a.rows; ++r) {
            const int32_t* c = a.cols + (size_t)r * a.rowStride + d.col;
            int32_t V[3], st[3];
            for (int ch = 0; ch < 3; ++ch) {
                const int32_t c0 = c[(size_t)ch * a.chanStride], c1 = c[(size_t)ch * a.chanStride + 1];
                st[ch] = (c1 - c0) >> 2;
                V[ch] = c0 + (st[ch] >> 1);  // the pixel's centre, as expandRow565C
            }
            int32_t iu = d.iu + r * d.iuR, iuK = d.iuK + r * d.iuKR;
            int32_t iv = d.iv + r * d.ivR, ivK = d.ivK + r * d.ivKR;
            int32_t y = d.y + r * d.yR, yK = d.yK + r * d.yKR;
            uint16_t* o = d.px + (size_t)r * a.stride;
            for (int k = 0; k < 4; ++k) {
                const uint8_t* t0 = d.face + (iv >> 5) * a.rowBytes + 4 * (iu >> 5);
                const uint8_t* t1 = t0 + a.rowBytes;
                const int32_t fu = iu & 31, fv = iv & 31;
                const int32_t g00 = (int32_t)(rd16(t0) & 0x7E0u), g01 = (int32_t)(rd16(t0 + 4) & 0x7E0u);
                const int32_t g10 = (int32_t)(rd16(t1) & 0x7E0u), g11 = (int32_t)(rd16(t1 + 4) & 0x7E0u);
                const int32_t top = (g00 << 5) + (g01 - g00) * fu, bot = (g10 << 5) + (g11 - g10) * fu;
                const int32_t g = (top << 5) + (bot - top) * fv;  // green, 2^-15 of a step
                const int32_t dg = ((g - y) * d.m) >> 7, dh = dg >> 1;
                const int32_t t = a.th[r][k];
                const int32_t vr = std::min<int32_t>(kTopRB, std::max<int32_t>(0, V[0] + dh + t));
                const int32_t vg = std::min<int32_t>(kTopG, std::max<int32_t>(0, V[1] + dg + t));
                const int32_t vb = std::min<int32_t>(kTopRB, std::max<int32_t>(0, V[2] + dh + t));
                const uint32_t v = ((uint32_t)(vr >> 3) & 0xF800u) | ((uint32_t)(vg >> 9) & 0x07E0u) | (uint32_t)(vb >> 14);
                o[k] = a.swap ? (uint16_t)((v >> 8) | ((v & 0xff) << 8)) : (uint16_t)v;
                iu += iuK, iv += ivK, y += yK;
                for (int ch = 0; ch < 3; ++ch) V[ch] += st[ch];
            }
        }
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

// lerpColumnsC then expandRow565C, row by row. The columns of row r are kept as the assembly keeps
// them (rows4Cols), from column bxa, and the blocks counted from bxa: with S = 4 the dither of a
// pixel depends on its x only through x & 3, which a whole number of blocks leaves as it is.
void blockRow4C(const int16_t* top, const int16_t* bot, int chan, int bxa, int bxb, int width, int rows,
                const int32_t th[4][8], bool swap, uint16_t* out, int stride, int32_t* work) {
    const int n = bxb + 1 - bxa;
    if (n <= 1) return;
    int32_t* const cols = rows4Cols(work);
    for (int r = 0; r < rows; ++r) {
        const int fy = 32 + 64 * r;
        int32_t* w[3];
        for (int c = 0; c < 3; ++c) {
            w[c] = cols + (4 * c + r) * kWorkCols4;
            lerpColumnsC(top + c * chan + bxa, bot + c * chan + bxa, fy, n, w[c]);
        }
        expandRow565C(w[0], w[1], w[2], 4, 0, bxb - bxa, width - 4 * bxa, th[r], swap, out + (size_t)r * stride + 4 * bxa);
    }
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
void globe_fill8_pie(uint16_t* dst, int octs, uint32_t vv);
struct GlobeRows4K {
    const int16_t* top;  // column bxa of the top grid row's r
    const int16_t* bot;
    int chanBytes;       // between a grid row's r, g and b
    int32_t* work;       // 16-byte aligned: [3][4][kWorkCols4] columns from bxa, then the tabs
    int octs;            // the columns, eight at a time
    uint16_t* out;       // row 0's pixel at block b0, 16-byte aligned
    int strideBytes;     // a multiple of 16
    int rows;            // 1..4
    int quads;           // > 0
    int q0;              // block b0's column in work, in bytes
    int swap;
};
void globe_rows4_pie(const GlobeRows4K* k);
// globe_kernels_fpu.S
void globe_shade_fpu(const globe::kernels::ShadeK* K, int pairs, int16_t* r, int16_t* g, int16_t* b, float fi0);
void globe_shade_tex_fpu(const globe::kernels::ShadeTexK* T, int pairs, int16_t* r, int16_t* g, int16_t* b, float fi0,
                         globe::kernels::TexRay* rays);
// The same with the clouds (kTexClouds), and with their shadows and relief too (kTexShadows).
void globe_shade_texc_fpu(const globe::kernels::ShadeTexK* T, int pairs, int16_t* r, int16_t* g, int16_t* b, float fi0,
                          globe::kernels::TexRay* rays);
void globe_shade_texs_fpu(const globe::kernels::ShadeTexK* T, int pairs, int16_t* r, int16_t* g, int16_t* b, float fi0,
                          globe::kernels::TexRay* rays);
void globe_line_fpu(const globe::kernels::LineSpan* l);
// globe_kernels_detail.S
void globe_detail_asm(const globe::kernels::DetailArgs* a);
}
namespace globe {
namespace kernels {

// The assembly shades rays two at a time; an odd span's last ray is shaded as the second of
// the pair before it (or, alone, the first of a pair) into a scratch pair. Every ray's
// colour depends on its own index only, so this is the C's span exactly.
namespace {
void runTex(const ShadeTexK& T, int n, int16_t* r, int16_t* g, int16_t* b, TexRay* rays) {
    if (!usePie) {
        shadeTexK(T, 0.0f, n, r, g, b, rays);
        return;
    }
    auto* const kernel = (T.flags & kTexShadows) ? globe_shade_texs_fpu
                         : (T.flags & kTexClouds) ? globe_shade_texc_fpu
                                                  : globe_shade_tex_fpu;
    if (n >= 2) kernel(&T, n >> 1, r, g, b, 0.0f, rays);
    if (n & 1) {
        int16_t tr[2], tg[2], tb[2];
        TexRay tx[2];
        const int j = n >= 2 ? 1 : 0;
        kernel(&T, 1, tr, tg, tb, (float)(n - 1 - j), rays ? tx : nullptr);
        r[n - 1] = tr[j], g[n - 1] = tg[j], b[n - 1] = tb[j];
        if (rays) rays[n - 1] = tx[j];
    }
}

void runFlat(const ShadeK& K, int n, int16_t* r, int16_t* g, int16_t* b) {
    if (!usePie) {
        shadeK(K, 0.0f, n, r, g, b);
        return;
    }
    if (n >= 2) globe_shade_fpu(&K, n >> 1, r, g, b, 0.0f);
    if (n & 1) {
        int16_t tr[2], tg[2], tb[2];
        const int j = n >= 2 ? 1 : 0;
        globe_shade_fpu(&K, 1, tr, tg, tb, (float)(n - 1 - j));
        r[n - 1] = tr[j], g[n - 1] = tg[j], b[n - 1] = tb[j];
    }
}
}  // namespace

void shadeSpan(const ShadeParams& p, float u0, float du, int n, int16_t* r, int16_t* g, int16_t* b, TexRay* rays) {
    if (n <= 0) return;
    if (p.tex.level) {
        ShadeTexK T;
        makeTexK(p, u0, du, T);
        runTex(T, n, r, g, b, rays);
        return;
    }
    ShadeK K;
    makeK(p, u0, du, K);
    runFlat(K, n, r, g, b);
}

void shadeRow(ShadePrep& prep, const ShadeParams& row, float u0, float du, int n, int16_t* r, int16_t* g, int16_t* b,
              TexRay* rays) {
    if (n <= 0) return;
    const ShadeK& K = rowK(prep, row, u0, du);
    if (prep.tex)
        runTex(*reinterpret_cast<const ShadeTexK*>(prep.k), n, r, g, b, rays);
    else
        runFlat(K, n, r, g, b);
}

// LineSpan as globe_line_fpu reads it.
static_assert(sizeof(void*) != 4 || (offsetof(LineSpan, stride) == 4 && offsetof(LineSpan, ylo) == 12 &&
                                     offsetof(LineSpan, i0) == 20 && offsetof(LineSpan, y0) == 28 &&
                                     offsetof(LineSpan, alpha32) == 44 && offsetof(LineSpan, colour) == 48 &&
                                     offsetof(LineSpan, swap) == 50 && offsetof(LineSpan, steep) == 51),
              "LineSpan as globe_kernels_fpu.S reads it");

void lineSpan(const LineSpan& l) {
    if (usePie)
        globe_line_fpu(&l);
    else
        lineSpanC(l);
}

static_assert(sizeof(void*) != 4 || (offsetof(DetailBlock, m) == 12 && offsetof(DetailBlock, iu) == 16 &&
                                     offsetof(DetailBlock, iv) == 32 && offsetof(DetailBlock, y) == 48 &&
                                     sizeof(DetailBlock) == 64 && offsetof(DetailArgs, cols) == 8 &&
                                     offsetof(DetailArgs, rowBytes) == 20 && offsetof(DetailArgs, r0) == 28 &&
                                     offsetof(DetailArgs, swap) == 36 && offsetof(DetailArgs, th) == 40),
              "DetailBlock and DetailArgs as globe_kernels_detail.S reads them");

void detailBlocks(const DetailArgs& a) {
    if (a.n <= 0 || a.rows <= 0) return;
    if (usePie)
        globe_detail_asm(&a);
    else
        detailBlocksC(a);
}

// Sixteen-byte stores from the first aligned pixel; the C either side.
void fill565(uint16_t* p, int n, uint16_t v) {
    if (usePie && n >= 16 && ((uintptr_t)p & 1) == 0) {
        const int head = (int)(((16 - ((uintptr_t)p & 15)) & 15) >> 1);
        const int octs = (n - head) >> 3;
        fill565C(p, head, v);
        globe_fill8_pie(p + head, octs, v | ((uint32_t)v << 16));
        const int done = head + 8 * octs;
        fill565C(p + done, n - done, v);
        return;
    }
    fill565C(p, n, v);
}

static_assert(sizeof(void*) != 4 || (offsetof(GlobeRows4K, octs) == 16 && offsetof(GlobeRows4K, q0) == 36 &&
                                     offsetof(GlobeRows4K, swap) == 40),
              "GlobeRows4K as globe_kernels_pie.S reads it");

// The assembly works out the columns of all the rows (every column from bxa, eight at a time)
// and does four whole blocks a turn from the first block whose pixels start 16-byte aligned (in
// every row: the stride a multiple of 16 bytes); the C the blocks before it, after the last
// four, and the one cut by the frame's edge, from the same columns. Blocks are independent, so
// this is blockRow4C's rows exactly.
void blockRow4(const int16_t* top, const int16_t* bot, int chan, int bxa, int bxb, int width, int rows,
               const int32_t th[4][8], bool swap, uint16_t* out, int stride, int32_t* work) {
    const int n = bxb + 1 - bxa;
    if (n <= 1 || rows <= 0) return;
    uint16_t* first = out + 4 * bxa;
    const unsigned mis = (unsigned)((uintptr_t)first & 15);
    const int b0 = bxa + (mis == 8 ? 1 : 0);
    const int whole = std::min(bxb, width / 4);
    const int quads = (whole - b0) >> 2;
    if (!usePie || width > kMaxWidth4 || rows > 4 || ((stride * 2) & 15) != 0 || (mis != 0 && mis != 8) ||
        quads <= 0) {
        blockRow4C(top, bot, chan, bxa, bxb, width, rows, th, swap, out, stride, work);
        return;
    }
    int32_t* w = rows4Cols(work);
    // Each row's dither and the masks, as globe_kernels_pie.S lays them out (QUAD4's tab).
    int32_t* tab = w + 3 * 4 * kWorkCols4;
    for (int r = 0; r < rows; ++r) {
        int32_t* t = tab + 28 * r;
        for (int k = 0; k < 4; ++k) t[4 * k] = t[4 * k + 1] = t[4 * k + 2] = t[4 * k + 3] = th[r][k];
        for (int j = 0; j < 4; ++j) t[16 + j] = 0xF800, t[20 + j] = 0x07E0, t[24 + j] = 0x00030003;
    }
    GlobeRows4K k;
    k.top = top + bxa, k.bot = bot + bxa, k.chanBytes = 2 * chan, k.work = w, k.octs = (n + 7) >> 3;
    k.out = out + 4 * b0, k.strideBytes = 2 * stride, k.rows = rows, k.quads = quads, k.q0 = 4 * (b0 - bxa);
    k.swap = swap ? 1 : 0;
    globe_rows4_pie(&k);
    const int b1 = b0 + 4 * quads;
    for (int r = 0; r < rows; ++r) {
        // The rows' columns as the assembly left them: channel c of row r at work + (4c + r) cols.
        const int32_t* wr = w + r * kWorkCols4;
        const int32_t *cr = wr, *cg = wr + 4 * kWorkCols4, *cb = wr + 8 * kWorkCols4;
        uint16_t* row = out + (size_t)r * stride + 4 * bxa;
        expandRow565C(cr, cg, cb, 4, 0, b0 - bxa, width - 4 * bxa, th[r], swap, row);
        expandRow565C(cr, cg, cb, 4, b1 - bxa, bxb - bxa, width - 4 * bxa, th[r], swap, row);
    }
}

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
void shadeSpan(const ShadeParams& p, float u0, float du, int n, int16_t* r, int16_t* g, int16_t* b, TexRay* rays) {
    shadeSpanC(p, u0, du, n, r, g, b, rays);
}
void shadeRow(ShadePrep& prep, const ShadeParams& row, float u0, float du, int n, int16_t* r, int16_t* g, int16_t* b,
              TexRay* rays) {
    if (n <= 0) return;
    const ShadeK& K = rowK(prep, row, u0, du);
    if (prep.tex)
        shadeTexK(*reinterpret_cast<const ShadeTexK*>(prep.k), 0.0f, n, r, g, b, rays);
    else
        shadeK(K, 0.0f, n, r, g, b);
}
void detailBlocks(const DetailArgs& a) { detailBlocksC(a); }
void fill565(uint16_t* p, int n, uint16_t v) { fill565C(p, n, v); }
void lineSpan(const LineSpan& l) { lineSpanC(l); }
void blockRow4(const int16_t* top, const int16_t* bot, int chan, int bxa, int bxb, int width, int rows,
               const int32_t th[4][8], bool swap, uint16_t* out, int stride, int32_t* work) {
    blockRow4C(top, bot, chan, bxa, bxb, width, rows, th, swap, out, stride, work);
}
void lerpColumns(const int16_t* top, const int16_t* bot, int fy, int n, int32_t* out) {
    lerpColumnsC(top, bot, fy, n, out);
}
void expandRow565(const int32_t* r, const int32_t* g, const int32_t* b, int S, int bxa, int bxb, int width,
                  const int32_t th[8], bool swap, uint16_t* row) {
    expandRow565C(r, g, b, S, bxa, bxb, width, th, swap, row);
}
#endif

void fill565C(uint16_t* p, int n, uint16_t v) {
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
