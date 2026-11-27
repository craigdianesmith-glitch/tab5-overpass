#include "passes.h"

#include <algorithm>

#include "fast_orbit.h"

namespace astro {

PassStats g_passStats;

namespace {

constexpr double kSecond = 1.0 / kSecondsPerDay;

struct Sky {
    const Satellite& sat;
    const Observer& o;
    // Elevation in degrees; -90 where SGP4 can't place the satellite.
    double el(double jd) const {
        ++g_passStats.elCalls;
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
    ++g_passStats.pointCalls;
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

std::vector<Pass> findPassesReference(const Satellite& sat, const Observer& o, double jdStart, double jdEnd,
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


// --- The search the device uses: float SGP4 (fast_orbit.h), passes reaching the minimum
// elevation only, visibility by its edges rather than a sampled track. ---------------------

namespace {

struct FastSearch {
    const FastOrbit& orbit;  // startAt() the search's start
    const FastSky& sky;

    bool pos(double t, Vec3f& r) const { return orbit.positionFrom(static_cast<float>(t / 60.0), r); }
    float el(double t, float* range = nullptr) const {
        ++g_passStats.elCalls;
        Vec3f r;
        if (!pos(t, r)) return -90.0f;
        return sky.elevation(r, static_cast<float>(t), range);
    }
};

// Bisects to half a second for where f changes between a and b (seconds).
template <class F>
double edgeS(F f, double a, double b) {
    const bool atA = f(a);
    while (b - a > 0.5) {
        const double m = 0.5 * (a + b);
        if (f(m) == atA) a = m;
        else b = m;
    }
    return 0.5 * (a + b);
}

// Where a smooth value g(x) crosses `target` between a and b (g(a), g(b) on either side),
// to half a second: regula falsi with the Illinois step, a few evaluations where halving
// takes seven or more.
template <class G>
double crossS(G g, float target, double a, double b, float ga, float gb) {
    ga -= target;
    gb -= target;
    int side = 0;
    for (int i = 0; i < 40 && b - a > 0.5; ++i) {
        double x = (ga == gb) ? 0.5 * (a + b) : b - gb * (b - a) / (gb - ga);
        // Keep each step a quarter of a second inside the bracket, so it always shrinks.
        x = std::min(std::max(x, a + 0.25), b - 0.25);
        const float gx = g(x) - target;
        if ((gx < 0) == (ga < 0)) {
            a = x;
            ga = gx;
            if (side == -1) gb *= 0.5f;
            side = -1;
        } else {
            b = x;
            gb = gx;
            if (side == 1) ga *= 0.5f;
            side = 1;
        }
    }
    return 0.5 * (a + b);
}

// Float twins of magnitude(), extinction() and skyLimit() (astro.cpp) for the search's inner
// loop: in double on the Tab5 they doubled the whole search (pow and log10 in software).
inline float magnitudeF(float stdMag, float rangeKm, float phase) {
    const float f = sinf(phase) + (static_cast<float>(kPi) - phase) * cosf(phase);
    if (std::isnan(stdMag) || f <= 1e-9f) return NAN;
    return stdMag + 5.0f * log10f(rangeKm / 1000.0f) - 2.5f * log10f(f);
}

inline float extinctionF(float elDeg) {
    if (elDeg < 0.5f) elDeg = 0.5f;
    const float airmass = 1.0f / (sinf(elDeg * static_cast<float>(kDeg)) + 0.50572f * powf(elDeg + 6.07995f, -1.6364f));
    return 0.25f * (airmass - 1.0f);
}

inline float skyLimitF(int bortle, float sunElDeg, float moonElDeg, float moonLit) {
    const float dark = static_cast<float>(bortleLimit(bortle));
    float limit = dark;
    if (sunElDeg > -18.0f) {
        const float twilight = sunElDeg >= -6.0f ? 1.0f : sunElDeg >= -12.0f ? 1.0f + (-6.0f - sunElDeg) * (4.0f / 6.0f)
                                                                           : 5.0f + (-12.0f - sunElDeg) * (2.6f / 6.0f);
        limit = std::min(limit, twilight);
    }
    if (moonElDeg > 0 && moonLit > 0) {
        const float darkness = std::min(1.0f, std::max(0.0f, (dark - 4.0f) / 3.6f));
        limit -= 1.5f * moonLit * sinf(moonElDeg * static_cast<float>(kDeg)) * darkness;
    }
    return limit;
}

bool litF(const Vec3f& r, const Vec3f& s) {
    const float along = r.x * s.x + r.y * s.y + r.z * s.z;
    if (along > 0) return true;
    const float x = r.x - s.x * along, y = r.y - s.y * along, z = r.z - s.z * along;
    return x * x + y * y + z * z > static_cast<float>(kEarthRadiusKm * kEarthRadiusKm);
}

}  // namespace

std::vector<Pass> findPasses(const Satellite& sat, const Observer& o, double jdStart, double jdEnd,
                             const PassSettings& set) {
    FastOrbit orbit;
    if (!orbit.init(sat)) return findPassesReference(sat, o, jdStart, jdEnd, set);
    orbit.startAt((jdStart - sat.epochJd()) * 1440.0);
    const FastSky sky(o, jdStart);
    const FastSearch f{orbit, sky};
    auto elAt = [&](double x) { return f.el(x); };
    const float minEl = static_cast<float>(set.minElevationDeg);
    const float sunMax = static_cast<float>(set.sunMaxElevationDeg);
    auto jdAt = [&](double t) { return jdStart + t / kSecondsPerDay; };

    // Steps: near the horizon, a third of the shortest pass that reaches the minimum elevation
    // (so each such pass has samples above the horizon), from the lowest the orbit goes: a pass
    // peaking at elevation m crosses a ground circle of central angle acos(cos L0 / cos Lm),
    // L0 and Lm the central angles at which the satellite is at 0 and at m; the ISS's lasts
    // 6.7 minutes at 5 degrees. Below the horizon, as far as the elevation can't climb back
    // in the time (its rate under 1.5 v / range, the range shrinking by at most v a second).
    const double hLow = std::max(sat.perigeeKm(), 150.0);
    const double ratio = kEarthRadiusKm / (kEarthRadiusKm + hLow);
    const double m = std::max(set.minElevationDeg, 0.0) * kDeg;
    const double l0 = std::acos(ratio);
    const double lm = kPi / 2 - m - std::asin(ratio * std::cos(m));
    const double shortest = sat.periodMinutes() * 60.0 * std::acos(std::cos(l0) / std::cos(lm)) / kPi;
    const double base = std::min(std::max(shortest / 3.0, 20.0), 150.0);
    const double rp = kEarthRadiusKm + std::max(sat.perigeeKm(), 100.0);
    const double a = kEarthRadiusKm + 0.5 * (sat.perigeeKm() + sat.apogeeKm());
    const double vMax = std::sqrt(398600.4418 * (2.0 / rp - 1.0 / a));
    const double end = (jdEnd - jdStart) * kSecondsPerDay;
    const double hardEnd = end + kSecondsPerDay;

    std::vector<Pass> passes;
    double t = 0;
    float range = 0;
    float el = f.el(t, &range);
    bool inPass = el >= 0.0f;
    // The samples either side of the rise (refined only for a pass worth keeping), and the
    // highest sample, for the peak's bracket.
    double riseA = 0, riseB = 0;
    float riseElA = el, riseElB = el;
    bool upAtStart = inPass;
    double tSampledMax = 0;
    float sampledMax = el;
    while (t < hardEnd) {
        if (!inPass && t >= end) break;
        double step = base;
        if (el < -2.0f) {
            const double k = (-el - 2.0) * kDeg / 1.5;
            step = std::max(base, k * range / (vMax * (1.0 + k)));
        }
        const double next = t + step;
        float nextRange = 0;
        const float elNext = f.el(next, &nextRange);
        if (!inPass && elNext >= 0.0f) {
            riseA = t;
            riseB = next;
            riseElA = el;
            riseElB = elNext;
            upAtStart = false;
            inPass = true;
            sampledMax = elNext;
            tSampledMax = next;
        } else if (inPass && elNext >= 0.0f) {
            if (elNext > sampledMax) {
                sampledMax = elNext;
                tSampledMax = next;
            }
        } else if (inPass) {
            inPass = false;
            // Low passes: the curve is flat at its top, within a degree or so of the samples.
            if (sampledMax >= minEl - 2.0f) {
                const double aos = upAtStart ? 0.0 : crossS(elAt, 0.0f, riseA, riseB, riseElA, riseElB);
                const double los = crossS(elAt, 0.0f, t, next, el, elNext);
                // The peak lies within a step of the highest sample.
                double lo = std::max(aos, tSampledMax - base), hi = std::min(los, tSampledMax + base);
                const double g = 0.5 * (std::sqrt(5.0) - 1.0);
                double c = hi - g * (hi - lo), d = lo + g * (hi - lo);
                float fc = f.el(c), fd = f.el(d);
                while (hi - lo > 1.0) {
                    if (fc > fd) { hi = d; d = c; fd = fc; c = hi - g * (hi - lo); fc = f.el(c); }
                    else { lo = c; c = d; fc = fd; d = lo + g * (hi - lo); fd = f.el(d); }
                }
                const double tMax = 0.5 * (lo + hi);
                Vec3f r;
                float azM = 0, elM = -90, rgM = 0;
                if (f.pos(tMax, r)) sky.lookAt(r, static_cast<float>(tMax), azM, elM, rgM);
                if (elM >= minEl) {
                    Pass p;
                    p.norad = sat.norad();
                    p.aosJd = jdAt(aos);
                    p.losJd = jdAt(los);
                    p.maxJd = jdAt(tMax);
                    p.maxEl = elM;
                    p.maxAz = azM;
                    float az, e2, rg;
                    if (f.pos(aos, r)) { sky.lookAt(r, static_cast<float>(aos), az, e2, rg); p.aosAz = az; }
                    if (f.pos(los, r)) { sky.lookAt(r, static_cast<float>(los), az, e2, rg); p.losAz = az; }
                    // The Sun for the pass, fixed in space for its few minutes; the Earth's
                    // turning under it gives the twilight.
                    const Vec3 sunD = sunPosition(p.maxJd);
                    const Vec3f sunKm{static_cast<float>(sunD.x), static_cast<float>(sunD.y), static_cast<float>(sunD.z)};
                    const float sn = 1.0f / sqrtf(sunKm.x * sunKm.x + sunKm.y * sunKm.y + sunKm.z * sunKm.z);
                    const Vec3f sunDir{sunKm.x * sn, sunKm.y * sn, sunKm.z * sn};
                    auto sunEl = [&](double x) { return sky.elevation(sunKm, static_cast<float>(x)); };
                    // The Moon too, fixed in space for the pass, for the naked-eye limit.
                    const bool judge = set.bortle > 0 && !std::isnan(set.stdMag);
                    Vec3f moonKm{};
                    float moonLit = 0;
                    if (judge) {
                        const Vec3 m = moonPosition(p.maxJd);
                        moonKm = {static_cast<float>(m.x), static_cast<float>(m.y), static_cast<float>(m.z)};
                        moonLit = static_cast<float>(moonIlluminated(p.maxJd));
                    }
                    // Above the minimum elevation from u0 to u1.
                    // (A pass already above it at the window's start, or still above it at the
                    // end, has no edge to find there.)
                    const float elAos = f.el(aos), elLos = f.el(los);
                    const double u0 = elAos >= minEl ? aos : crossS(elAt, minEl, aos, tMax, elAos, elM);
                    const double u1 = elLos >= minEl ? los : crossS(elAt, minEl, tMax, los, elM, elLos);
                    auto seenAt = [&](double x, float* mag, float* margin = nullptr) {
                        ++g_passStats.pointCalls;
                        Vec3f q;
                        if (!f.pos(x, q)) return false;
                        float rgX = 0;
                        const float elX = sky.elevation(q, static_cast<float>(x), &rgX);
                        if (elX < minEl) return false;
                        const float sunX = sunEl(x);
                        if (sunX > sunMax || !litF(q, sunDir)) return false;
                        if (mag) {
                            const Vec3f ob = sky.observerTeme(static_cast<float>(x));
                            const float tx = ob.x - q.x, ty = ob.y - q.y, tz = ob.z - q.z;
                            const float tn = sqrtf(tx * tx + ty * ty + tz * tz);
                            float c = (tx * sunDir.x + ty * sunDir.y + tz * sunDir.z) / tn;
                            c = c > 1 ? 1 : (c < -1 ? -1 : c);
                            *mag = magnitudeF(static_cast<float>(set.stdMag), tn, acosf(c));
                            if (margin && judge && !std::isnan(*mag)) {
                                const float moonEl = sky.elevation(moonKm, static_cast<float>(x));
                                *margin = skyLimitF(set.bortle, sunX, moonEl, moonLit) - (*mag + extinctionF(elX));
                            }
                        }
                        return true;
                    };
                    // A daytime pass is never seen: the Sun moves less than 4 degrees in a pass.
                    if (!(sunEl(u0) > sunMax && sunEl(u1) > sunMax)) {
                        double first = -1, last = -1;
                        double prev = u0;
                        bool prevSeen = false;
                        for (double x = u0;; x += 10.0) {
                            if (x > u1) x = u1;
                            float m = NAN, margin = NAN;
                            const bool s = seenAt(x, &m, &margin);
                            if (!std::isnan(margin) && (std::isnan(p.bestMargin) || margin > p.bestMargin)) p.bestMargin = margin;
                            if (s) {
                                if (first < 0) first = x > u0 && !prevSeen ? edgeS([&](double y) { return seenAt(y, nullptr); }, prev, x) : x;
                                last = x;
                                if (!std::isnan(m) && (std::isnan(p.peakMag) || m < p.peakMag)) p.peakMag = m;
                            } else if (prevSeen) {
                                last = edgeS([&](double y) { return seenAt(y, nullptr); }, prev, x);
                            }
                            prevSeen = s;
                            prev = x;
                            if (x >= u1) break;
                        }
                        if (first >= 0) {
                            p.visible = true;
                            p.nakedEye = !std::isnan(p.bestMargin) && p.bestMargin > 0;
                            p.visStartJd = jdAt(first);
                            p.visEndJd = jdAt(last);
                            if (f.pos(first, r)) { sky.lookAt(r, static_cast<float>(first), az, e2, rg); p.visStartAz = az; p.visStartEl = e2; }
                            if (f.pos(last, r)) { sky.lookAt(r, static_cast<float>(last), az, e2, rg); p.visEndAz = az; p.visEndEl = e2; }
                        }
                    }
                    // Into and out of the Earth's shadow while up (only where it can be seen: not
                    // in daylight): sunlight checked every 15 s, each change found to half a second.
                    if (!(sunEl(u0) > sunMax && sunEl(u1) > sunMax)) {
                        auto lit = [&](double x) {
                            Vec3f q;
                            return f.pos(x, q) && litF(q, sunDir);
                        };
                        bool was = lit(aos);
                        double prev = aos;
                        for (double x = aos + 15.0;; x += 15.0) {
                            if (x > los) x = los;
                            const bool now = lit(x);
                            if (now != was) {
                                const double at = edgeS(lit, prev, x);
                                if (was && p.shadowInJd == 0) p.shadowInJd = jdAt(at);
                                if (!was && p.shadowOutJd == 0) p.shadowOutJd = jdAt(at);
                            }
                            was = now;
                            prev = x;
                            if (x >= los) break;
                        }
                    }
                    if (p.visible) {
                        // Why the visible part ends: what fails just after it.
                        const double after = (p.visEndJd - jdStart) * kSecondsPerDay + 1.0;
                        Vec3f q;
                        if (after >= (los - 0.5)) p.visibleEnds = Pass::End::Set;
                        else if (!f.pos(after, q) || !litF(q, sunDir)) p.visibleEnds = Pass::End::Shadow;
                        else if (f.el(after) < minEl) p.visibleEnds = Pass::End::Low;
                        else p.visibleEnds = Pass::End::Twilight;
                    }
                    if (set.keepTrack) {
                        for (double x = aos;; x += 5.0) {
                            if (x > los) x = los;
                            PassPoint q{jdAt(x), 0, -90, NAN, false};
                            if (f.pos(x, r)) {
                                float rg2;
                                sky.lookAt(r, static_cast<float>(x), q.az, q.el, rg2);
                                q.sunlit = litF(r, sunDir);
                                float m = NAN;
                                if (q.sunlit && seenAt(x, &m)) q.mag = m;
                            }
                            p.track.push_back(q);
                            if (x >= los) break;
                        }
                    }
                    passes.push_back(std::move(p));
                }
            }
        }
        t = next;
        el = elNext;
        range = nextRange;
    }
    return passes;
}

std::vector<PassPoint> passTrack(const Satellite& sat, const Observer& o, double jdFrom, double jdTo,
                                 const PassSettings& set, double stepSeconds) {
    std::vector<PassPoint> track;
    FastOrbit orbit;
    const bool fast = orbit.init(sat);
    if (fast) orbit.startAt((jdFrom - sat.epochJd()) * 1440.0);
    const FastSky sky(o, jdFrom);
    const Vec3 sunD = sunPosition(0.5 * (jdFrom + jdTo));
    const Vec3f sunKm{static_cast<float>(sunD.x), static_cast<float>(sunD.y), static_cast<float>(sunD.z)};
    const float sn = 1.0f / sqrtf(sunKm.x * sunKm.x + sunKm.y * sunKm.y + sunKm.z * sunKm.z);
    const Vec3f sunDir{sunKm.x * sn, sunKm.y * sn, sunKm.z * sn};
    const double span = (jdTo - jdFrom) * kSecondsPerDay;
    track.reserve(static_cast<size_t>(span / stepSeconds) + 2);
    for (double x = 0;; x += stepSeconds) {
        if (x > span) x = span;
        PassPoint q{jdFrom + x / kSecondsPerDay, 0, -90, NAN, false};
        Vec3f r;
        bool ok;
        if (fast) {
            ok = orbit.positionFrom(static_cast<float>(x / 60.0), r);
        } else {
            Vec3 rd, vd;
            ok = sat.at(q.jd, rd, vd);
            r = {static_cast<float>(rd.x), static_cast<float>(rd.y), static_cast<float>(rd.z)};
        }
        if (ok) {
            float rg;
            sky.lookAt(r, static_cast<float>(x), q.az, q.el, rg);
            q.sunlit = litF(r, sunDir);
            if (q.sunlit) {
                const Vec3f ob = sky.observerTeme(static_cast<float>(x));
                const float tx = ob.x - r.x, ty = ob.y - r.y, tz = ob.z - r.z;
                const float tn = sqrtf(tx * tx + ty * ty + tz * tz);
                float c = (tx * sunDir.x + ty * sunDir.y + tz * sunDir.z) / tn;
                c = c > 1 ? 1 : (c < -1 ? -1 : c);
                q.mag = magnitudeF(static_cast<float>(set.stdMag), tn, acosf(c));
            }
        }
        track.push_back(q);
        if (x >= span) break;
    }
    return track;
}

}  // namespace astro
