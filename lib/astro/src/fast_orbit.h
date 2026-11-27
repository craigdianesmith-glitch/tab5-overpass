// SGP4's near-Earth model in single precision, for the pass search on the Tab5, whose ESP32-P4
// has hardware for float but not double: measured there, one double SGP4 step takes 407 us,
// a double sin() 19.5 us and sinf() 1.1 us (docs/DECISIONS.md). It is a copy of
// lib/sgp4's FindPositionSGP4 and CalculateFinalPositionVelocity (dnwrnr/sgp4, Apache-2.0)
// with the arithmetic in float, except the angles that build up over time (the mean anomaly,
// argument of perigee and node, and the mean longitude), which are summed in double and
// wrapped before they become float. Initialised from the double model's own constants, so it
// starts where SGP4 does. Deep-space orbits (225 minutes or more) aren't covered: they keep
// the double model.
#pragma once

#include "astro.h"

namespace astro {

struct Vec3f {
    float x = 0, y = 0, z = 0;
};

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
    void startAt(double tsince0);
    bool positionFrom(float dt, Vec3f& r) const;

private:
    bool propagate(float ts, float mSec, float w, float raan, Vec3f& out) const;
    // startAt()'s fixed start and its angles, wrapped.
    double startTs_ = 0;
    float startM_ = 0, startW_ = 0, startRaan_ = 0;
    // The near-Earth model's elements and constants, as lib/sgp4's SGP4::NearEarthModel.
    double m0_ = 0, w0_ = 0, raan0_ = 0, mDot_ = 0, wDot_ = 0, raanDot_ = 0, n0_ = 0;
    float inc_ = 0, e0_ = 0, bstar_ = 0, a0_ = 0;
    bool simple_ = true;
    float cosI0_ = 0, sinI0_ = 0, eta_ = 0, t2_ = 0, sinSqI_ = 0, x3thm1_ = 0, x7thm1_ = 0, ayCoef_ = 0,
          xlCoef_ = 0, raanDrag_ = 0, c1_ = 0, c4_ = 0;
    float c5_ = 0, omgCoef_ = 0, xmCoef_ = 0, delM0_ = 0, sinM0_ = 0, d2_ = 0, d3_ = 0, d4_ = 0, t3_ = 0, t4_ = 0,
          t5_ = 0;
};

// The observer and the Earth's turning, worked out once for a search starting at jd0, so each
// look in the search is float and cheap. Times are seconds from jd0 (within a few days).
class FastSky {
public:
    FastSky(const Observer& o, double jd0);
    double jd0() const { return jd0_; }
    // Elevation (degrees) and range (km) of a TEME position at `seconds` after jd0.
    float elevation(const Vec3f& rTeme, float seconds, float* rangeKm = nullptr) const;
    // Azimuth (degrees from north, clockwise) too.
    void lookAt(const Vec3f& rTeme, float seconds, float& azDeg, float& elDeg, float& rangeKm) const;
    // The observer's TEME position at `seconds` (km).
    Vec3f observerTeme(float seconds) const;

private:
    void topocentric(const Vec3f& rTeme, float seconds, float& e, float& n, float& u) const;
    double jd0_;
    float gmst0_;
    Vec3f obs_;  // ECEF, km
    float sinLat_, cosLat_, sinLon_, cosLon_;
};

}  // namespace astro
