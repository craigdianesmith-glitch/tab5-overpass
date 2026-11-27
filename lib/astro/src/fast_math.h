// Single-precision sine, cosine and arcsine for the pass search's hot path (fast_orbit.cpp).
// On the Tab5 the C library's sinf/cosf take about 1.1 us each (~400 cycles at 360 MHz), and a
// float SGP4 step calls them about 14 times.
//
// fastSinCos reduces the angle to [-pi/4, pi/4] by a multiple of pi/2 (Cody-Waite with fused
// multiply-adds, good to |x| of about 1e4) and uses the Cephes polynomials (sinf.c/cosf.c,
// Stephen L. Moshier, public domain: the coefficients are numbers): within 9.3e-8 of sin and
// cos (measured over |x| < 1000), about a float ulp. Both from one reduction. fastAsin is
// Cephes's asinf (its polynomial, public domain): within 1.7e-7 rad (2.4 ulp).
//
// Every multiply-add here is an explicit fused one (fmaF), and every other product feeds
// something that is not an addition, so no compiler can contract any of it differently: the
// result is the same bit for bit on the host, on the Tab5 whatever -ffp-contract says, and in
// lib/astro/src/fast_orbit_p4.S, the assembly twin of fast_orbit.cpp's hot path, which does
// exactly these operations (tools/astro_asm_check checks both).
#pragma once

#include <cstdint>

namespace astro {

// a * b + c, rounded once (one fmadd.s on the P4).
inline float fmaF(float a, float b, float c) { return __builtin_fmaf(a, b, c); }

// floor(x) as a float: the P4's fcvt.w.s with round-down, then back (exact for |x| < 2^31,
// which is all this sees; beyond that, and for NaN, it is what the P4's saturating
// conversion gives either way).
inline float floorF(float x) {
    const float t = static_cast<float>(static_cast<int32_t>(x));
    return t > x ? t - 1.0f : t;
}

// An angle wrapped into [0, 2 pi): x - 2 pi floor(x / 2 pi), the product subtracted in one
// rounding, so where the quotient is right the result is exact (as fmodf's is). Off by one
// turn at the very edge (the quotient rounded across a whole number), it lands a rounding
// outside [0, 2 pi), which doesn't matter to anything that takes it.
constexpr float kTwoPiF = 6.28318530717958647692f;
inline float wrapTwoPi(float x) {
    constexpr float kInvTwoPi = 0.159154943091895335769f;
    return fmaF(-floorF(x * kInvTwoPi), kTwoPiF, x);
}

inline void fastSinCos(float x, float& s, float& c) {
    // x = k (pi/2) + r, k to the nearest (lrintf: one fcvt.w.s on the P4). pi/2 in two parts,
    // each product taken off in one rounding, so r is good to about 1e-14 for |x| under 1e4.
    constexpr float kTwoOverPi = 0.636619772367581343f;
    constexpr float kPio2A = 0x1.921fb6p+0f;     // (float) pi/2
    constexpr float kPio2B = -0x1.777a5cp-25f;   // (float) (pi/2 - kPio2A)
    const int32_t k = static_cast<int32_t>(__builtin_lrintf(x * kTwoOverPi));
    const float kf = static_cast<float>(k);
    const float r = fmaF(-kf, kPio2B, fmaF(-kf, kPio2A, x));
    const float z = r * r;
    const float sp = fmaF(fmaF(-1.9515295891e-4f, z, 8.3321608736e-3f), z, -1.6666654611e-1f);
    const float sr = fmaF(sp, z * r, r);
    const float cp = fmaF(fmaF(2.443315711809948e-5f, z, -1.388731625493765e-3f), z, 4.166664568298827e-2f);
    const float cr = fmaF(cp, z * z, fmaF(-0.5f, z, 1.0f));
    switch (k & 3) {
        case 0: s = sr; c = cr; break;
        case 1: s = cr; c = -sr; break;
        case 2: s = -sr; c = -cr; break;
        default: s = -cr; c = sr; break;
    }
}

inline float fastSin(float x) {
    float s, c;
    fastSinCos(x, s, c);
    return s;
}

inline float fastCos(float x) {
    float s, c;
    fastSinCos(x, s, c);
    return c;
}

// asin(x) in radians, for x within [-1, 1] (a rounding beyond either end gives +-pi/2).
// Cephes asinf: above 0.5 by asin(a) = pi/2 - 2 asin(sqrt((1 - a) / 2)).
inline float fastAsin(float x) {
    constexpr float kPio2 = 1.57079632679489661923f;
    const float a = __builtin_fabsf(x);
    const bool big = a > 0.5f;
    float z, t;
    if (big) {
        z = __builtin_fmaxf(fmaF(-0.5f, a, 0.5f), 0.0f);
        t = __builtin_sqrtf(z);
    } else {
        z = a * a;
        t = a;
    }
    const float p = fmaF(fmaF(fmaF(fmaF(4.2163199048e-2f, z, 2.4181311049e-2f), z, 4.5470025998e-2f), z,
                              7.4953002686e-2f),
                         z, 1.6666752422e-1f);
    float y = fmaF(p, z * t, t);
    if (big) y = fmaF(-2.0f, y, kPio2);
    return __builtin_copysignf(y, x);
}

}  // namespace astro
