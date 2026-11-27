// Single-precision sine and cosine for the pass search's hot path (fast_orbit.cpp). On the
// Tab5 the C library's sinf/cosf take about 1.1 us each (~400 cycles at 360 MHz), and a float
// SGP4 step calls them about 14 times. These reduce the angle to [-pi/4, pi/4] by a multiple of
// pi/2 (Cody-Waite, pi/2 split in three, good to |x| of about 1e4) and use the Cephes
// polynomials (sinf.c/cosf.c, Stephen L. Moshier, public domain: the coefficients are
// numbers), which are within about 1 ulp of float there. Both from one reduction.
#pragma once

#include <cstdint>

namespace astro {

inline void fastSinCos(float x, float& s, float& c) {
    // x = k (pi/2) + r
    constexpr float kTwoOverPi = 0.636619772367581343f;
    constexpr float kPio2A = 1.5703125f;               // pi/2 in three parts, the first two exact
    constexpr float kPio2B = 4.837512969970703125e-4f;
    constexpr float kPio2C = 7.54978995489188216e-8f;
    const float kf = static_cast<float>(static_cast<int32_t>(x * kTwoOverPi + (x >= 0 ? 0.5f : -0.5f)));
    const int32_t k = static_cast<int32_t>(kf);
    const float r = ((x - kf * kPio2A) - kf * kPio2B) - kf * kPio2C;
    const float z = r * r;
    const float sr = ((-1.9515295891e-4f * z + 8.3321608736e-3f) * z - 1.6666654611e-1f) * z * r + r;
    const float cr = ((2.443315711809948e-5f * z - 1.388731625493765e-3f) * z + 4.166664568298827e-2f) * z * z - 0.5f * z + 1.0f;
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

}  // namespace astro
