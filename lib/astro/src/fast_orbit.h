// SGP4's near-Earth model in single precision, for the pass search on the Tab5, whose ESP32-P4
// has hardware for float but not double: measured there, one double SGP4 step takes 407 us,
// a double sin() 19.5 us and sinf() 1.1 us (docs/DECISIONS.md). It is a copy of
// lib/sgp4's FindPositionSGP4 and CalculateFinalPositionVelocity (dnwrnr/sgp4, Apache-2.0)
// with the arithmetic in float, except the angles that build up over time (the mean anomaly,
// argument of perigee and node, and the mean longitude), which are summed in double and
// wrapped before they become float. Initialised from the double model's own constants, so it
// starts where SGP4 does. Deep-space orbits (225 minutes or more) aren't covered: they keep
// the double model.
//
// On the Tab5 (-DASTRO_ASM) positionFrom() and FastSky::elevation() run as RV32 assembly
// (fast_orbit_p4.S) that does the C's operations exactly, so its results are the C's bit for
// bit (tools/astro_asm_check); astro::useAsm = false switches to the C at run time.
#pragma once

#include <cstdint>

#include "astro.h"

namespace astro {

struct Vec3f {
    float x = 0, y = 0, z = 0;
};

// Everything positionFrom() reads, in float, after startAt(): shared with the assembly, whose
// offsets (fast_orbit_p4.S, FO_*) follow this order - the static_asserts in fast_orbit.cpp
// keep the two together.
struct FastOrbitConsts {
    float ts0, twoTs0;                   // startAt()'s minutes from the epoch, and twice them
    float startM, startW, startRaan;     // the angles there, wrapped
    float mDot, wDot, raanDot, raanDrag; // their rates (per minute), the node's drag term
    float c1, d2, d3, d4;                // the semi-major axis's drag (d* zero for the simple model)
    float bstarC4;                       // B* C4
    float t2, t3, t4, t5;                // the mean longitude's drag (t3-t5 zero for the simple model)
    float a0, e0, n0;                    // recovered semi-major axis, eccentricity, mean motion
    float eta, omgCoef, xmCoef, negDelM0, bstarC5, sinM0;  // the full model's terms
    float xlCoef, ayCoef, inc;
    float x3thm1x15, sinSqIx05, x7thm1xm025, cosI0x15, cosSinI0x15;  // 1.5 (3 cos^2 i - 1), ...
    int32_t simple;                      // the simple model (perigee under 220 km)
};

// The observer and the Earth's turning, for FastSky::elevation(); shared with the assembly
// (FS_* offsets) as FastOrbitConsts is.
struct FastSkyConsts {
    float gmst0, rot;                    // GMST at jd0 (rad) and the Earth's rate (rad/s)
    float nObsX, nObsY, nObsZ;           // minus the observer's ECEF position (km)
    float e0, e1;                        // ECEF to east, north, up (east has no z)
    float n0, n1, n2;
    float u0, u1, u2;
};

// Assembly on, where it's built (-DASTRO_ASM, the Tab5): false for the C.
extern bool useAsm;

class Satellite;

class FastOrbit {
public:
    // False for a deep-space orbit, which this doesn't cover.
    bool init(const Satellite& sat);

    // TEME position (km) at `tsince` minutes from the elements' epoch; false where SGP4 would
    // refuse (decayed, or elements that give nonsense so far out).
    bool position(double tsince, Vec3f& r) const;

    // For a search: fixes a start (minutes from the epoch) once, in double, so that each
    // position after it is float throughout (no double arithmetic per call: 2.5 us for each
    // double operation on the Tab5). `dt` is minutes from that start, within a few days.
    // `r` is left as it was when this returns false.
    void startAt(double tsince0);
    bool positionFrom(float dt, Vec3f& r) const;
    // The C, whatever useAsm says (for the checks).
    bool positionFromC(float dt, Vec3f& r) const;

    const FastOrbitConsts& consts() const { return k_; }
    // For the checks: constants made elsewhere (positionFrom only).
    void setConsts(const FastOrbitConsts& k) { k_ = k; }

private:
    // startAt()'s fixed start, in double.
    double startTs_ = 0;
    // The near-Earth model's elements and rates, as lib/sgp4's SGP4::NearEarthModel.
    double m0_ = 0, w0_ = 0, raan0_ = 0, mDot_ = 0, wDot_ = 0, raanDot_ = 0;
    FastOrbitConsts k_{};
};

// The observer and the Earth's turning, worked out once for a search starting at jd0, so each
// look in the search is float and cheap. Times are seconds from jd0 (within a few days).
class FastSky {
public:
    FastSky(const Observer& o, double jd0);
    // For the checks: constants made elsewhere (elevation only).
    explicit FastSky(const FastSkyConsts& k) : jd0_(0), k_(k) {}
    double jd0() const { return jd0_; }
    // Elevation (degrees) and range (km) of a TEME position at `seconds` after jd0.
    float elevation(const Vec3f& rTeme, float seconds, float* rangeKm = nullptr) const;
    // The C, whatever useAsm says (for the checks).
    float elevationC(const Vec3f& rTeme, float seconds, float* rangeKm = nullptr) const;
    // Azimuth (degrees from north, clockwise) too.
    void lookAt(const Vec3f& rTeme, float seconds, float& azDeg, float& elDeg, float& rangeKm) const;
    // The observer's TEME position at `seconds` (km).
    Vec3f observerTeme(float seconds) const;

    const FastSkyConsts& consts() const { return k_; }

private:
    void topocentric(const Vec3f& rTeme, float seconds, float& e, float& n, float& u) const;
    double jd0_;
    FastSkyConsts k_;
};

}  // namespace astro

// The assembly (fast_orbit_p4.S), built with -DASTRO_ASM on RV32: positionFrom() and
// elevation() exactly. astro_propagate_f returns 1 with out[] set, or 0 with out[] untouched;
// `range` may be null.
extern "C" int astro_propagate_f(const astro::FastOrbitConsts* k, float dt, float out[3]);
extern "C" float astro_elevation_f(const astro::FastSkyConsts* k, const float r[3], float seconds, float* range);
