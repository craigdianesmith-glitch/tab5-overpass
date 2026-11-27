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

// --- For the brightness (passes.cpp): newlib's acosf, log10f and powf took most of the
// search's time on the Tab5 (its powf and logf work in double, which the P4 does in software).

// acos(x) in radians, for x within [-1, 1]: Cephes acosf (public domain), on fastAsin's
// polynomial. Each end by its own half-angle form, so acos(x) near pi (x near -1) and near 0
// keep their relative precision: within 3e-7 rad.
inline float fastAcos(float x) {
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kPio2 = 1.57079632679489661923f;
    const bool big = __builtin_fabsf(x) > 0.5f;
    float z, t;
    if (big) {
        // z = (1 - |x|) / 2, t = sqrt(z): asin(t) is acos(|x|) / 2.
        z = __builtin_fmaxf(fmaF(-0.5f, __builtin_fabsf(x), 0.5f), 0.0f);
        t = __builtin_sqrtf(z);
    } else {
        z = x * x;
        t = x;
    }
    const float p = fmaF(fmaF(fmaF(fmaF(4.2163199048e-2f, z, 2.4181311049e-2f), z, 4.5470025998e-2f), z,
                              7.4953002686e-2f),
                         z, 1.6666752422e-1f);
    const float y = fmaF(p, z * t, t);
    if (!big) return kPio2 - y;
    return x > 0 ? y + y : fmaF(-2.0f, y, kPi);
}

// atan2(y, x) in radians, (-pi, pi]: Cephes atanf (public domain) on the smaller of |x| and
// |y| over the larger, above tan(pi/8) by atan(t) = pi/4 + atan((t - 1) / (t + 1)). Within
// 3e-7 rad. (newlib's atan2f took most of a look's time on the Tab5.)
inline float fastAtan2(float y, float x) {
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kPio2 = 1.57079632679489661923f;
    constexpr float kPio4 = 0.785398163397448309616f;
    const float ax = __builtin_fabsf(x), ay = __builtin_fabsf(y);
    const bool steep = ay > ax;
    const float num = steep ? ax : ay, den = steep ? ay : ax;
    float t = den > 0 ? num / den : 0.0f;  // in [0, 1]
    const bool mid = t > 0.414213562373095049f;
    if (mid) t = (t - 1.0f) / (t + 1.0f);
    const float z = t * t;
    const float p = fmaF(fmaF(fmaF(8.05374449538e-2f, z, -1.38776856032e-1f), z, 1.99777106478e-1f), z, -3.33329491539e-1f);
    float a = fmaF(p, z * t, t);
    if (mid) a = a + kPio4;
    if (steep) a = kPio2 - a;
    if (x < 0) a = kPi - a;
    return __builtin_copysignf(a, y);
}

// The natural logarithm of a positive, normal x (what the brightness gives it): Cephes logf
// (public domain): x = 2^e m with m in [sqrt(1/2), sqrt(2)), its polynomial in m - 1, ln 2 in
// two parts. Within 1.2e-7 of ln x, relative (a float ulp or so).
inline float fastLn(float x) {
    uint32_t u = __builtin_bit_cast(uint32_t, x);
    // m from x's mantissa, in [1, 2), halved (exactly) when above sqrt(2).
    int32_t e = static_cast<int32_t>(u >> 23) - 127;
    u = (u & 0x007fffffu) | 0x3f800000u;
    if (u > 0x3fb504f3u) {  // m > sqrt(2)
        u -= 0x00800000u;
        e += 1;
    }
    const float f = __builtin_bit_cast(float, u) - 1.0f;  // exact
    const float fe = static_cast<float>(e);
    const float z = f * f;
    float p = fmaF(7.0376836292e-2f, f, -1.1514610310e-1f);
    p = fmaF(p, f, 1.1676998740e-1f);
    p = fmaF(p, f, -1.2420140846e-1f);
    p = fmaF(p, f, 1.4249322787e-1f);
    p = fmaF(p, f, -1.6668057665e-1f);
    p = fmaF(p, f, 2.0000714765e-1f);
    p = fmaF(p, f, -2.4999993993e-1f);
    p = fmaF(p, f, 3.3333331174e-1f);
    float y = (p * f) * z;
    y = fmaF(fe, -2.12194440e-4f, y);
    y = fmaF(-0.5f, z, y);
    return fmaF(fe, 0.693359375f, f + y);
}

// e^x for x within about [-87, 88]: Cephes expf (public domain): x = n ln 2 + r, |r| <= ln 2 / 2,
// a polynomial for e^r, 2^n put into the exponent. Within 1.5e-7, relative.
inline float fastExp(float x) {
    const float n = floorF(fmaF(x, 1.44269504088896341f, 0.5f));
    float r = fmaF(-n, 0.693359375f, x);
    r = fmaF(-n, -2.12194440e-4f, r);
    const float z = r * r;
    float p = fmaF(1.9875691500e-4f, r, 1.3981999507e-3f);
    p = fmaF(p, r, 8.3334519073e-3f);
    p = fmaF(p, r, 4.1665795894e-2f);
    p = fmaF(p, r, 1.6666665459e-1f);
    p = fmaF(p, r, 5.0000001201e-1f);
    const float y = fmaF(p, z, r) + 1.0f;
    // Times 2^n: n is added to the exponent (y is in [0.7, 1.5], n well within range).
    const int32_t ni = static_cast<int32_t>(n);
    return __builtin_bit_cast(float, __builtin_bit_cast(uint32_t, y) + (static_cast<uint32_t>(ni) << 23));
}

}  // namespace astro
