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
    // Naked eye (settings.bortle set and the brightness known): how much brighter than the
    // sky's limit it gets at its best moment, extinction and the limit then (twilight, Moon)
    // allowed for; nakedEye when that's above zero.
    float bestMargin = NAN;
    bool nakedEye = false;
    // Watch it vanish (DESIGN.md 7.7): the moment it enters the Earth's shadow while above the
    // horizon, and the moment it comes out (0 for neither), to half a second; and why its
    // visible part ends.
    double shadowInJd = 0, shadowOutJd = 0;
    enum class End : uint8_t { None, Shadow, Low, Twilight, Set } visibleEnds = End::None;
    std::vector<PassPoint> track;              // every 5 s from rise to set
};

// How much work the search did (counted across calls; reset by the caller), for profiling.
struct PassStats {
    uint32_t elCalls = 0;     // elevation only: the scan, edges and highest point
    uint32_t pointCalls = 0;  // full points: the track, visibility and its edges
};
extern PassStats g_passStats;

class FastSky;
class FastSunMoon;

struct PassSettings {
    double minElevationDeg = 10.0;
    double sunMaxElevationDeg = -6.0;  // civil twilight; -9 and -12 for darker skies
    double stdMag = NAN;               // the satellite's standard magnitude, if known
    int bortle = 0;                    // the sky's Bortle class 1-9 for the naked-eye margin; 0: none
    bool keepTrack = true;
    // Set-up shared by many satellites searched from the same observer over the same window (the
    // Tab5's predictor: 156 satellites a run): FastSky(o, jdStart) and FastSunMoon(jdStart), built
    // once by the caller instead of at each satellite (GMST and the Sun's and Moon's angles in soft
    // double). They must be for the call's own o and jdStart; the results are bit for bit the same.
    // nullptr: findPasses builds its own, as before.
    const FastSky* sky = nullptr;
    const FastSunMoon* sunMoon = nullptr;
};

// Every pass that rises between jdStart and jdEnd and reaches the minimum elevation (a pass
// already up at jdStart is included, from jdStart). Times are found to about a second; the
// visible part by its edges (a sliver under 10 s can be missed). Float SGP4 (fast_orbit.h),
// for the Tab5; deep-space orbits use the reference search.
std::vector<Pass> findPasses(const Satellite& sat, const Observer& o, double jdStart, double jdEnd,
                             const PassSettings& settings = {});

// The track of a pass already found (rise to set, say), every `stepSeconds`: direction, height,
// sunlit, brightness (settings.stdMag). Float SGP4, as findPasses; the Sun is taken at the
// middle of the span. For caching the passes coming up, and for the sky dome.
std::vector<PassPoint> passTrack(const Satellite& sat, const Observer& o, double jdFrom, double jdTo,
                                 const PassSettings& settings = {}, double stepSeconds = 5.0);

// The reference search: double precision throughout, every pass above the horizon, the
// visible part from a track sampled every 5 s. Slow on the Tab5 (11 minutes for the visual
// group); the host's check of the fast search.
std::vector<Pass> findPassesReference(const Satellite& sat, const Observer& o, double jdStart, double jdEnd,
                                      const PassSettings& settings = {});

}  // namespace astro
