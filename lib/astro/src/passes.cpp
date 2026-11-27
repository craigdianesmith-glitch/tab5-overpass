#include "passes.h"

#include <algorithm>

namespace astro {

namespace {

constexpr double kSecond = 1.0 / kSecondsPerDay;

struct Sky {
    const Satellite& sat;
    const Observer& o;
    // Elevation in degrees; -90 where SGP4 can't place the satellite.
    double el(double jd) const {
        Vec3 r, v;
        if (!sat.at(jd, r, v)) return -90.0;
        return look(o, jd, r, v).elDeg;
    }
};

// Bisects to within half a second for where f(jd) changes between a and b.
template <class F>
double edge(F f, double a, double b) {
    const bool atA = f(a);
    while ((b - a) > 0.5 * kSecond) {
        const double m = 0.5 * (a + b);
        if (f(m) == atA) a = m;
        else b = m;
    }
    return 0.5 * (a + b);
}

// The fastest the satellite's elevation can change while it is below the horizon, deg/s: its
// fastest speed over the shortest range it can have from below the horizon (the horizon
// distance at perigee), with half as much again for the Earth's turning and good measure.
double fastestBelowHorizon(const Satellite& s) {
    const double rp = kEarthRadiusKm + std::max(s.perigeeKm(), 100.0);
    const double a = kEarthRadiusKm + 0.5 * (s.perigeeKm() + s.apogeeKm());
    const double vMax = std::sqrt(398600.4418 * (2.0 / rp - 1.0 / a));
    const double horizon = std::sqrt(rp * rp - kEarthRadiusKm * kEarthRadiusKm);
    return 1.5 * vMax / horizon / kDeg;
}

PassPoint pointAt(const Satellite& sat, const Observer& o, double jd, const PassSettings& set,
                  double* sunEl) {
    Vec3 r, v;
    PassPoint p{jd, 0, -90, NAN, false};
    if (!sat.at(jd, r, v)) return p;
    const Look l = look(o, jd, r, v);
    const Vec3 sun = sunPosition(jd);
    p.az = static_cast<float>(l.azDeg);
    p.el = static_cast<float>(l.elDeg);
    p.sunlit = sunlit(r, sun);
    if (p.sunlit) p.mag = static_cast<float>(magnitude(set.stdMag, l.rangeKm, phaseAngle(o, jd, r, sun)));
    if (sunEl) *sunEl = look(o, jd, sun).elDeg;
    return p;
}

bool seen(const Satellite& sat, const Observer& o, double jd, const PassSettings& set) {
    double sunEl = 0;
    const PassPoint p = pointAt(sat, o, jd, set, &sunEl);
    return p.el >= set.minElevationDeg && p.sunlit && sunEl <= set.sunMaxElevationDeg;
}

}  // namespace

std::vector<Pass> findPasses(const Satellite& sat, const Observer& o, double jdStart, double jdEnd,
                             const PassSettings& set) {
    std::vector<Pass> passes;
    const Sky sky{sat, o};
    const double base = (sat.periodMinutes() < 100.0 ? 10.0 : 30.0) * kSecond;
    const double rate = fastestBelowHorizon(sat);
    auto above = [&](double jd) { return sky.el(jd) >= 0.0; };

    double t = jdStart;
    double el = sky.el(t);
    bool inPass = el >= 0.0;
    double aos = jdStart;
    // A pass still up at the end is followed to its set, for at most a day.
    const double hardEnd = jdEnd + 1.0;
    while (t < hardEnd) {
        if (!inPass && t >= jdEnd) break;
        // Step: one base step near or above the horizon, further when well below it.
        double step = base;
        if (el < -1.0) step = std::max(base, (-el - 0.5) / rate * kSecond);
        const double next = t + step;
        const double elNext = sky.el(next);
        if (!inPass && elNext >= 0.0) {
            aos = edge(above, t, next);
            inPass = true;
        } else if (inPass && elNext < 0.0) {
            const double los = edge(above, t, next);
            Pass p;
            p.norad = sat.norad();
            p.aosJd = aos;
            p.losJd = los;
            // Highest point: golden-section search on elevation, to a second.
            double a = aos, b = los;
            const double g = 0.5 * (std::sqrt(5.0) - 1.0);
            double c = b - g * (b - a), d = a + g * (b - a);
            double fc = sky.el(c), fd = sky.el(d);
            while ((b - a) > kSecond) {
                if (fc > fd) { b = d; d = c; fd = fc; c = b - g * (b - a); fc = sky.el(c); }
                else { a = c; c = d; fc = fd; d = a + g * (b - a); fd = sky.el(d); }
            }
            p.maxJd = 0.5 * (a + b);
            // The track every 5 s, and the visible part.
            const double dt = 5.0 * kSecond;
            int firstSeen = -1, lastSeen = -1;
            std::vector<PassPoint> track;
            for (double jd = aos;; jd += dt) {
                if (jd > los) jd = los;
                double sunEl = 0;
                PassPoint q = pointAt(sat, o, jd, set, &sunEl);
                const bool s = q.el >= set.minElevationDeg && q.sunlit && sunEl <= set.sunMaxElevationDeg;
                if (s) {
                    if (firstSeen < 0) firstSeen = static_cast<int>(track.size());
                    lastSeen = static_cast<int>(track.size());
                }
                track.push_back(q);
                if (jd >= los) break;
            }
            PassPoint at;
            at = pointAt(sat, o, p.maxJd, set, nullptr);
            p.maxEl = at.el;
            p.maxAz = at.az;
            p.aosAz = track.front().az;
            p.losAz = track.back().az;
            if (firstSeen >= 0) {
                auto isSeen = [&](double jd) { return seen(sat, o, jd, set); };
                p.visible = true;
                p.visStartJd = firstSeen > 0 ? edge(isSeen, track[firstSeen - 1].jd, track[firstSeen].jd)
                                             : track[firstSeen].jd;
                p.visEndJd = lastSeen + 1 < static_cast<int>(track.size())
                                 ? edge(isSeen, track[lastSeen].jd, track[lastSeen + 1].jd)
                                 : track[lastSeen].jd;
                const PassPoint s = pointAt(sat, o, p.visStartJd, set, nullptr);
                const PassPoint e = pointAt(sat, o, p.visEndJd, set, nullptr);
                p.visStartEl = s.el;
                p.visStartAz = s.az;
                p.visEndEl = e.el;
                p.visEndAz = e.az;
                for (int i = firstSeen; i <= lastSeen; ++i) {
                    const float m = track[i].mag;
                    if (!std::isnan(m) && (std::isnan(p.peakMag) || m < p.peakMag)) p.peakMag = m;
                }
            }
            if (set.keepTrack) p.track = std::move(track);
            passes.push_back(std::move(p));
            inPass = false;
        }
        t = next;
        el = elNext;
    }
    return passes;
}

}  // namespace astro
