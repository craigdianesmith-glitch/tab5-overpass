// Pass prediction (docs/DESIGN.md 6.6): when a satellite rises and sets over the observer,
// its highest point, and the part of the pass a person can see (the satellite in sunlight,
// above the minimum elevation, the observer's sky dark enough).
#pragma once

#include <cstdint>
#include <vector>

#include "astro.h"
#include "satellite.h"

namespace astro {

struct PassPoint {
    double jd;
    float az, el, mag;  // degrees; mag NAN when unknown or not lit
    bool sunlit;
};

struct Pass {
    uint32_t norad = 0;
    double aosJd = 0, losJd = 0, maxJd = 0;    // rise and set (elevation 0), and highest
    double visStartJd = 0, visEndJd = 0;       // the visible part, when `visible`
    float maxEl = 0, aosAz = 0, losAz = 0, maxAz = 0;
    float visStartEl = 0, visEndEl = 0, visStartAz = 0, visEndAz = 0;
    float peakMag = NAN;                       // brightest while visible
    bool visible = false;
    std::vector<PassPoint> track;              // every 5 s from rise to set
};

struct PassSettings {
    double minElevationDeg = 10.0;
    double sunMaxElevationDeg = -6.0;  // civil twilight; -9 and -12 for darker skies
    double stdMag = NAN;               // the satellite's standard magnitude, if known
    bool keepTrack = true;
};

// Every pass that rises between jdStart and jdEnd (a pass already up at jdStart is included,
// from jdStart). Times are found to about a second.
std::vector<Pass> findPasses(const Satellite& sat, const Observer& o, double jdStart, double jdEnd,
                             const PassSettings& settings = {});

}  // namespace astro
