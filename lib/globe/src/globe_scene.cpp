#include "globe_scene.h"

#include <cmath>
#include <cstring>

namespace globe {

namespace {

Vec3f toF(astro::Vec3 v, double scale) {
    return {(float)(v.x * scale), (float)(v.y * scale), (float)(v.z * scale)};
}

Vec3f unitF(astro::Vec3 v) {
    const double n = astro::norm(v);
    return n > 0 ? toF(v, 1.0 / n) : Vec3f{};
}

TrackPoint trackPoint(const astro::Satellite& sat, double jd) {
    TrackPoint p;
    astro::Vec3 r, v;
    if (sat.at(jd, r, v)) {
        p.dir = unitF(astro::temeToEcef(r, jd));
        p.valid = true;
    }
    return p;
}

}  // namespace

bool buildScene(const astro::Satellite& sat, const astro::Observer& home, double jd, Scene& s) {
    s.jd = jd;
    s.gmstRad = (float)astro::gmst(jd);

    // The Sun: lib/astro gives it in the mean equator of date, taken as TEME (DESIGN.md 6.3).
    s.sun = unitF(astro::temeToEcef(astro::sunPosition(jd), jd));

    s.hasHome = !std::isnan(home.latDeg) && !std::isnan(home.lonDeg);
    if (s.hasHome) s.home = unitF(astro::observerEcef(home));

    s.satModel = kModelFor(sat.norad());
    astro::Vec3 r, v;
    s.satValid = sat.at(jd, r, v);
    if (s.satValid) {
        const astro::Vec3 re = astro::temeToEcef(r, jd);
        // ECEF velocity: the rotated TEME velocity less the Earth's turning under it.
        astro::Vec3 ve = astro::temeToEcef(v, jd);
        ve.x += astro::kEarthRotation * re.y;
        ve.y -= astro::kEarthRotation * re.x;
        s.sat = toF(re, 1.0 / kEarthRadiusKm);
        s.satSunlit = astro::sunlit(r, astro::sunPosition(jd));
        s.satVel = unitF(ve);
    }

    // The ground track on a fixed time grid, reusing the points it already has.
    const double periodDays = sat.periodMinutes() / 1440.0;
    if (!(periodDays > 0) || !std::isfinite(periodDays)) {
        s.trackCount = s.trackNow = 0;
        return s.satValid;
    }
    const int kHalf = 180;  // points per orbit
    const double step = periodDays / kHalf;
    const int64_t first = (int64_t)std::floor(jd / step) - kHalf;
    const int count = 2 * kHalf + 2;  // -1 orbit .. +1 orbit, both ends included
    if (s.trackNorad != sat.norad() || s.trackStepDays != step || s.trackCount == 0) {
        s.trackCount = 0;
    }
    // Old point j is at grid time trackFirstIndex + j, new point i at first + i: i = j - shift.
    int keepFrom = 0, keepTo = 0;  // the new indices already worked out
    if (s.trackCount > 0) {
        const int64_t shift = first - s.trackFirstIndex;
        const int64_t jlo = shift > 0 ? shift : 0;
        const int64_t jhi = (int64_t)s.trackCount < count + shift ? (int64_t)s.trackCount : count + shift;
        if (jhi > jlo) {
            std::memmove(&s.track[jlo - shift], &s.track[jlo], sizeof(TrackPoint) * (size_t)(jhi - jlo));
            keepFrom = (int)(jlo - shift);
            keepTo = (int)(jhi - shift);
        }
    }
    for (int i = 0; i < count; ++i) {
        if (i >= keepFrom && i < keepTo) continue;
        s.track[i] = trackPoint(sat, (first + i) * step);
    }
    s.trackCount = count;
    s.trackFirstIndex = first;
    s.trackStepDays = step;
    s.trackNorad = sat.norad();
    // Grid point kHalf is the last at or before jd.
    s.trackNow = kHalf + 1;
    return s.satValid;
}

}  // namespace globe
