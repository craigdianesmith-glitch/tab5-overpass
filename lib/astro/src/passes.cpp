#include "passes.h"

#include <algorithm>
#include <optional>

#include "fast_math.h"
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
// elevation only, visibility by its edges rather than a sampled track. Its times are float
// seconds from jdStart (to 1/64 s three days on); each event's Julian Date is worked out
// once, in double. No double arithmetic per evaluation: on the Tab5 it is software. ----------

namespace {

struct FastSearch {
    const FastOrbit& orbit;  // startAt() the search's start
    const FastSky& sky;

    bool pos(float t, Vec3f& r) const { return orbit.positionFrom(t / 60.0f, r); }
    // Elevation (degrees), and the range and the satellite's distance from the Earth's centre
    // (km) if wanted; -90 (the others untouched) where the model can't place it.
    float el(float t, float* range = nullptr, float* centre = nullptr) const {
        ++g_passStats.elCalls;
        Vec3f r;
        if (!pos(t, r)) return -90.0f;
        if (centre) *centre = __builtin_sqrtf(fmaF(r.x, r.x, fmaF(r.y, r.y, r.z * r.z)));
        return sky.elevation(r, t, range);
    }
};

// Bisects to half a second for where f changes between a and b (seconds).
template <class F>
float edgeS(F f, float a, float b) {
    const bool atA = f(a);
    while (b - a > 0.5f) {
        const float m = 0.5f * (a + b);
        if (f(m) == atA) a = m;
        else b = m;
    }
    return 0.5f * (a + b);
}

// Where a smooth value g(x) crosses `target` between a and b (g(a), g(b) on either side),
// to half a second: regula falsi with the Illinois step, a few evaluations where halving
// takes seven or more.
template <class G>
float crossS(G g, float target, float a, float b, float ga, float gb) {
    ga -= target;
    gb -= target;
    int side = 0;
    for (int i = 0; i < 40 && b - a > 0.5f; ++i) {
        float x = (ga == gb) ? 0.5f * (a + b) : b - gb * (b - a) / (gb - ga);
        // Keep each step a quarter of a second inside the bracket, so it always shrinks.
        x = std::min(std::max(x, a + 0.25f), b - 0.25f);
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
    return 0.5f * (a + b);
}

// The satellite's path through one pass: positions from the float model every h seconds
// (h at most 60; each knot worked out when first wanted) and between them by cubic
// interpolation through the nearest four. Against double SGP4 over the visual group's 48
// hours it is as close as each position worked out outright (0.21 km at worst, 0.042 km
// rms, both: the float model's own error), for a fraction of the work: everything the search
// asks about a pass it has found - its edges, peak, visibility, shadow - comes from it.
class PassPath {
public:
    explicit PassPath(const FastOrbit& orbit) : orbit_(orbit) {}

    // Knots from `from` to `to` (seconds), at least four.
    void reset(float from, float to) {
        const float span = to - from;
        n_ = std::max(3, static_cast<int>(span / 60.0f) + 1);
        h_ = span / static_cast<float>(n_);
        t0_ = from;
        r_.resize(n_ + 1);
        state_.assign(n_ + 1, 0);
        ready_.assign(n_ - 2, 0);
    }

    // The position at x (within the knots); where the model refuses a knot it needs (an
    // orbit decaying, or nonsense elements), the model's own position there instead.
    bool at(float x, Vec3f& r) {
        // The four knots i..i+3 around x, x between i+1 and i+2 bar the ends; s from knot i+1.
        const float u = (x - t0_) / h_;
        const int i = std::min(std::max(static_cast<int>(floorF(u)) - 1, 0), n_ - 3);
        if (!ready_[i]) return fillThenAt(i, x, r);  // (a tail call: the rest needs no frame)
        const Vec3f* p = &r_[i];
        const float s = u - static_cast<float>(i + 1);
        // Lagrange's weights for knots at s = -1, 0, 1, 2.
        const float a = s + 1.0f, c = s - 1.0f, d = s - 2.0f;
        const float sc = s * c, ad = a * d;
        const float w0 = (sc * d) * (-1.0f / 6.0f), w1 = (ad * c) * 0.5f, w2 = (ad * s) * -0.5f, w3 = (sc * a) * (1.0f / 6.0f);
        r.x = fmaF(w3, p[3].x, fmaF(w2, p[2].x, fmaF(w1, p[1].x, w0 * p[0].x)));
        r.y = fmaF(w3, p[3].y, fmaF(w2, p[2].y, fmaF(w1, p[1].y, w0 * p[0].y)));
        r.z = fmaF(w3, p[3].z, fmaF(w2, p[2].z, fmaF(w1, p[1].z, w0 * p[0].z)));
        return true;
    }

private:
    // Works out knots i..i+3 not yet worked out: false if the model refuses any. Each run of
    // four placed knots marks its start ready.
    __attribute__((noinline)) bool fill(int i) {
        for (int j = i; j < i + 4; ++j) {
            if (state_[j] == 0) state_[j] = orbit_.positionFrom(fmaF(static_cast<float>(j), h_, t0_) / 60.0f, r_[j]) ? 1 : 2;
            if (state_[j] != 1) return false;
        }
        ready_[i] = 1;
        return true;
    }
    __attribute__((noinline)) bool fillThenAt(int i, float x, Vec3f& r) {
        return fill(i) ? at(x, r) : orbit_.positionFrom(x / 60.0f, r);
    }

    const FastOrbit& orbit_;
    float t0_ = 0, h_ = 60;
    int n_ = 3;
    std::vector<Vec3f> r_;
    std::vector<uint8_t> state_;  // each knot's: 0 not worked out yet, 1 placed, 2 refused
    std::vector<uint8_t> ready_;  // 1 where knots i..i+3 are all placed
};

}  // namespace

std::vector<Pass> findPasses(const Satellite& sat, const Observer& o, double jdStart, double jdEnd,
                             const PassSettings& set) {
    FastOrbit orbit;
    if (!orbit.init(sat)) return findPassesReference(sat, o, jdStart, jdEnd, set);
    orbit.startAt((jdStart - sat.epochJd()) * 1440.0);
    const FastSky sky(o, jdStart);
    const FastSearch f{orbit, sky};
    // A pass once found: its path (PassPath), and the elevation along it.
    PassPath path(orbit);
    auto elAt = [&](float x) {
        ++g_passStats.elCalls;
        Vec3f r;
        return path.at(x, r) ? sky.elevation(r, x) : -90.0f;
    };
    const float minEl = static_cast<float>(set.minElevationDeg);
    const float sunMax = static_cast<float>(set.sunMaxElevationDeg);
    auto jdAt = [&](float t) { return jdStart + static_cast<double>(t) * (1.0 / kSecondsPerDay); };

    // Steps: near the horizon, a third of the shortest pass that reaches the minimum elevation
    // (so each such pass has samples above the horizon), from the lowest the orbit goes: a pass
    // peaking at elevation m crosses a ground circle of central angle acos(cos L0 / cos Lm),
    // L0 and Lm the central angles at which the satellite is at 0 and at m; the ISS's lasts
    // 6.7 minutes at 5 degrees. Below the horizon, as far as the elevation can't climb back
    // in the time (its rate under 1.5 v / range, the range shrinking by at most v a second).
    // Worked out once, in float (step sizes need no more).
    constexpr float kDegF = static_cast<float>(kDeg);
    constexpr float kPiF = static_cast<float>(kPi);
    constexpr float kReF = static_cast<float>(kEarthRadiusKm);
    const float perigee = static_cast<float>(sat.perigeeKm()), apogee = static_cast<float>(sat.apogeeKm());
    const float ratio = kReF / (kReF + std::max(perigee, 150.0f));
    const float mEl = std::max(minEl, 0.0f) * kDegF;
    float sinM, cosM, sinLm, cosLm;
    fastSinCos(mEl, sinM, cosM);
    const float lm = (0.5f * kPiF - mEl) - fastAsin(ratio * cosM);
    fastSinCos(lm, sinLm, cosLm);
    // (cos L0 is the ratio itself.)
    const float shortest = (static_cast<float>(sat.periodMinutes()) * 60.0f) * fastAcos(std::min(1.0f, ratio / cosLm)) / kPiF;
    const float base = std::min(std::max(shortest / 3.0f, 20.0f), 150.0f);
    const float rp = kReF + std::max(perigee, 100.0f);
    const float aSemi = fmaF(0.5f, perigee + apogee, kReF);
    const float vMax = __builtin_sqrtf(398600.4418f * (2.0f / rp - 1.0f / aSemi));
    const float end = static_cast<float>((jdEnd - jdStart) * kSecondsPerDay);
    const float hardEnd = end + static_cast<float>(kSecondsPerDay);
    constexpr float kStepK = static_cast<float>(kDeg / 1.5);
    // And as far as the satellite's direction from the Earth's centre can't turn to within
    // the observer's horizon in the time: it is at angle psi from the observer's (geodetic)
    // up, seen when r cos psi >= h0 (the observer's height along up from the centre), so never
    // while psi exceeds acos(h0 / r) for its highest r; and psi changes at most at v / r + the
    // Earth's rate (taken 1.2 times its perigee's, and 2 degrees kept in hand, as above).
    const FastSkyConsts& sk = sky.consts();
    const float h0 = -fmaF(sk.nObsX, sk.u0, fmaF(sk.nObsY, sk.u1, sk.nObsZ * sk.u2));
    const float psiMax = fastAcos(std::min(1.0f, h0 / ((kReF + 50.0f) + apogee))) + 2.0f * kDegF;
    const float perTurn = 1.0f / fmaF(1.2f, vMax / rp, static_cast<float>(kEarthRotation));
    // psi from a sample's elevation, range and distance from the centre (pi if not placed).
    auto psiOf = [&](float e, float rg, float ctr) {
        if (!(ctr > 0)) return kPiF;
        return fastAcos(std::min(1.0f, std::max(-1.0f, fmaF(rg, fastSin(e * kDegF), h0) / ctr)));
    };
    // Whether a pass reaches the minimum elevation, from its samples: psi can be no less than
    // (psi1 + psi2) / 2 - (the rate above) dt / 2 between two samples dt apart, and the
    // satellite at r is at the minimum elevation m when psi = acos((h0 / r) cos m) - m (half a
    // degree kept in hand for the observer's geodetic up, r its highest). Elevation itself
    // can't say: from a low orbit it peaks too sharply between samples.
    const float halfTurn = 0.5f / perTurn;
    float sinMinEl, cosMinEl;
    fastSinCos(minEl * kDegF, sinMinEl, cosMinEl);
    const float psiSeen = fastAcos(std::min(1.0f, (h0 / ((kReF + 50.0f) + apogee)) * cosMinEl)) - minEl * kDegF + 0.5f * kDegF;
    auto lowest = [&](float psi1, float psi2, float dt) { return fmaF(-halfTurn, dt, 0.5f * (psi1 + psi2)); };

    // The Sun and the Moon, in float from jdStart (made at the first pass that needs them).
    std::optional<FastSunMoon> bodies;
    const bool judge = set.bortle > 0 && !std::isnan(set.stdMag);
    const float dark = static_cast<float>(bortleLimit(set.bortle));
    const float darkness = std::min(1.0f, std::max(0.0f, (dark - 4.0f) / 3.6f));

    std::vector<Pass> passes;
    float t = 0;
    float range = 0, centre = 0;
    float el = f.el(t, &range, &centre);
    bool inPass = el >= 0.0f;
    // The samples either side of the rise (refined only for a pass worth keeping), and the
    // highest sample, for the peak's bracket.
    float riseA = 0, riseB = 0;
    float riseElA = el, riseElB = el;
    bool upAtStart = inPass;
    float tSampledMax = 0;
    float sampledMax = el;
    // psi at the pass's last sample, and the least it can have been since the rise.
    float psiLast = inPass ? psiOf(el, range, centre) : kPiF, psiLeast = inPass ? psiLast : kPiF;
    while (t < hardEnd) {
        if (!inPass && t >= end) break;
        float step = base;
        if (el < -2.0f) {
            // k = (-el - 2) deg / 1.5; step = k range / (v (1 + k)).
            const float below = -el - 2.0f;
            step = std::max(base, (below * kStepK * range) / (vMax * fmaF(below, kStepK, 1.0f)));
            if (centre > 0) {
                const float cosPsi = fmaF(range, fastSin(el * kDegF), h0) / centre;
                step = std::max(step, (fastAcos(cosPsi) - psiMax) * perTurn);
            }
        }
        const float next = t + step;
        float nextRange = 0, nextCentre = 0;
        const float elNext = f.el(next, &nextRange, &nextCentre);
        if (!inPass && elNext >= 0.0f) {
            riseA = t;
            riseB = next;
            riseElA = el;
            riseElB = elNext;
            upAtStart = false;
            inPass = true;
            sampledMax = elNext;
            tSampledMax = next;
            psiLast = psiOf(elNext, nextRange, nextCentre);
            psiLeast = lowest(psiOf(el, range, centre), psiLast, step);
        } else if (inPass && elNext >= 0.0f) {
            if (elNext > sampledMax) {
                sampledMax = elNext;
                tSampledMax = next;
            }
            const float psiNext = psiOf(elNext, nextRange, nextCentre);
            psiLeast = std::min(psiLeast, lowest(psiLast, psiNext, step));
            psiLast = psiNext;
        } else if (inPass) {
            inPass = false;
            psiLeast = std::min(psiLeast, lowest(psiLast, psiOf(elNext, nextRange, nextCentre), step));
            // Refined if it may reach the minimum elevation (or its samples come within 2 degrees).
            if (sampledMax >= minEl - 2.0f || psiLeast <= psiSeen) {
                path.reset(upAtStart ? 0.0f : riseA, next);
                const float aos = upAtStart ? 0.0f : crossS(elAt, 0.0f, riseA, riseB, riseElA, riseElB);
                const float los = crossS(elAt, 0.0f, t, next, el, elNext);
                // The peak lies within a step of the highest sample.
                float lo = std::max(aos, tSampledMax - base), hi = std::min(los, tSampledMax + base);
                constexpr float g = 0.6180339887498949f;  // (sqrt(5) - 1) / 2
                float c = fmaF(-g, hi - lo, hi), d = fmaF(g, hi - lo, lo);
                float fc = elAt(c), fd = elAt(d);
                while (hi - lo > 1.0f) {
                    if (fc > fd) { hi = d; d = c; fd = fc; c = fmaF(-g, hi - lo, hi); fc = elAt(c); }
                    else { lo = c; c = d; fc = fd; d = fmaF(g, hi - lo, lo); fd = elAt(d); }
                }
                const float tMax = 0.5f * (lo + hi);
                Vec3f r;
                float azM = 0, elM = -90, rgM = 0;
                if (path.at(tMax, r)) sky.lookAt(r, tMax, azM, elM, rgM);
                if (elM >= minEl) {
                    Pass p;
                    p.norad = sat.norad();
                    p.aosJd = jdAt(aos);
                    p.losJd = jdAt(los);
                    p.maxJd = jdAt(tMax);
                    p.maxEl = elM;
                    p.maxAz = azM;
                    float az, e2, rg;
                    if (path.at(aos, r)) { sky.lookAt(r, aos, az, e2, rg); p.aosAz = az; }
                    if (path.at(los, r)) { sky.lookAt(r, los, az, e2, rg); p.losAz = az; }
                    // The Sun for the pass, fixed in space for its few minutes; the Earth's
                    // turning under it gives the twilight. The Moon too, for the naked-eye limit.
                    if (!bodies) bodies.emplace(jdStart);
                    const Vec3f sunKm = bodies->sun(tMax);
                    const float sn = 1.0f / sqrtf(fmaF(sunKm.x, sunKm.x, fmaF(sunKm.y, sunKm.y, sunKm.z * sunKm.z)));
                    const Vec3f sunDir{sunKm.x * sn, sunKm.y * sn, sunKm.z * sn};
                    FastPassConsts v{};
                    v.sunX = sunKm.x, v.sunY = sunKm.y, v.sunZ = sunKm.z;
                    v.sunDirX = sunDir.x, v.sunDirY = sunDir.y, v.sunDirZ = sunDir.z;
                    v.minEl = minEl;
                    v.sunMax = sunMax;
                    v.stdMag = static_cast<float>(set.stdMag);
                    v.judge = judge ? 1 : 0;
                    if (judge) {
                        const Vec3f moonKm = bodies->moon(tMax);
                        v.moonX = moonKm.x, v.moonY = moonKm.y, v.moonZ = moonKm.z;
                        v.dark = dark;
                        v.moonK = 1.5f * FastSunMoon::moonLit(sunKm, moonKm) * darkness;
                    }
                    auto sunEl = [&](float x) { return sky.elevation(sunKm, x); };
                    auto seen = [&](float x, int level, float* out) {
                        ++g_passStats.pointCalls;
                        Vec3f q;
                        return path.at(x, q) && sky.seen(q, v, x, level, out) != 0;
                    };
                    auto seenOnly = [&](float x) { return seen(x, 0, nullptr); };
                    // Above the minimum elevation from u0 to u1.
                    // (A pass already above it at the window's start, or still above it at the
                    // end, has no edge to find there.)
                    const float elAos = elAt(aos), elLos = elAt(los);
                    const float u0 = elAos >= minEl ? aos : crossS(elAt, minEl, aos, tMax, elAos, elM);
                    const float u1 = elLos >= minEl ? los : crossS(elAt, minEl, tMax, los, elM, elLos);
                    // A daytime pass is never seen: the Sun moves less than 4 degrees in a pass.
                    const bool daytime = sunEl(u0) > sunMax && sunEl(u1) > sunMax;
                    if (!daytime) {
                        // Seen or not every 10 s, and the brightness and the naked-eye margin there.
                        float first = -1, last = -1;
                        float prev = u0;
                        bool prevSeen = false;
                        for (float x = u0;; x += 10.0f) {
                            if (x > u1) x = u1;
                            float out[2] = {NAN, NAN};
                            const bool s = seen(x, 2, out);
                            const float m = out[0], margin = out[1];
                            if (!std::isnan(margin) && (std::isnan(p.bestMargin) || margin > p.bestMargin)) p.bestMargin = margin;
                            if (s) {
                                if (first < 0) first = x > u0 && !prevSeen ? edgeS(seenOnly, prev, x) : x;
                                last = x;
                                if (!std::isnan(m) && (std::isnan(p.peakMag) || m < p.peakMag)) p.peakMag = m;
                            } else if (prevSeen) {
                                last = edgeS(seenOnly, prev, x);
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
                            if (path.at(first, r)) { sky.lookAt(r, first, az, e2, rg); p.visStartAz = az; p.visStartEl = e2; }
                            if (path.at(last, r)) { sky.lookAt(r, last, az, e2, rg); p.visEndAz = az; p.visEndEl = e2; }
                        }
                        // Into and out of the Earth's shadow while up (only where it can be
                        // seen: not in daylight): sunlight checked every 15 s, each change found
                        // to half a second.
                        auto lit = [&](float x) {
                            Vec3f q;
                            return path.at(x, q) && sunlitF(q, sunDir);
                        };
                        bool was = lit(aos);
                        float prevL = aos;
                        for (float x = aos + 15.0f;; x += 15.0f) {
                            if (x > los) x = los;
                            const bool now = lit(x);
                            if (now != was) {
                                const float at = edgeS(lit, prevL, x);
                                if (was && p.shadowInJd == 0) p.shadowInJd = jdAt(at);
                                if (!was && p.shadowOutJd == 0) p.shadowOutJd = jdAt(at);
                            }
                            was = now;
                            prevL = x;
                            if (x >= los) break;
                        }
                        if (p.visible) {
                            // Why the visible part ends: what fails just after it.
                            const float after = last + 1.0f;
                            Vec3f q;
                            if (after >= los - 0.5f) p.visibleEnds = Pass::End::Set;
                            else if (!path.at(after, q) || !sunlitF(q, sunDir)) p.visibleEnds = Pass::End::Shadow;
                            else if (elAt(after) < minEl) p.visibleEnds = Pass::End::Low;
                            else p.visibleEnds = Pass::End::Twilight;
                        }
                    }
                    if (set.keepTrack) {
                        for (float x = aos;; x += 5.0f) {
                            if (x > los) x = los;
                            PassPoint q{jdAt(x), 0, -90, NAN, false};
                            if (path.at(x, r)) {
                                float rg2;
                                sky.lookAt(r, x, q.az, q.el, rg2);
                                q.sunlit = sunlitF(r, sunDir);
                                float out[2] = {NAN, NAN};
                                if (q.sunlit && seen(x, 1, out)) q.mag = out[0];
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
        centre = nextCentre;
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
    const float span = static_cast<float>((jdTo - jdFrom) * kSecondsPerDay);
    const Vec3f sunKm = FastSunMoon(jdFrom, false).sun(0.5f * span);
    const float sn = 1.0f / sqrtf(fmaF(sunKm.x, sunKm.x, fmaF(sunKm.y, sunKm.y, sunKm.z * sunKm.z)));
    const Vec3f sunDir{sunKm.x * sn, sunKm.y * sn, sunKm.z * sn};
    const float stdMag = static_cast<float>(set.stdMag);
    const float step = static_cast<float>(stepSeconds);
    track.reserve(static_cast<size_t>(span / step) + 2);
    // The positions along the pass's path, as the search's; each point's Julian Date one
    // step on from the last (one double addition), the last point's jdTo.
    PassPath path(orbit);
    if (fast) path.reset(0.0f, span);
    const double stepDays = stepSeconds / kSecondsPerDay;
    double jd = jdFrom;
    for (float x = 0;; x += step, jd += stepDays) {
        if (x >= span) x = span, jd = jdTo;
        PassPoint q{jd, 0, -90, NAN, false};
        Vec3f r;
        bool ok;
        if (fast) {
            ok = path.at(x, r);
        } else {
            Vec3 rd, vd;
            ok = sat.at(q.jd, rd, vd);
            r = {static_cast<float>(rd.x), static_cast<float>(rd.y), static_cast<float>(rd.z)};
        }
        if (ok) {
            float rg;
            sky.lookAt(r, x, q.az, q.el, rg);
            q.sunlit = sunlitF(r, sunDir);
            if (q.sunlit) {
                // The phase angle as FastSky::seen has it: the observer less the satellite.
                const Vec3f ob = sky.observerTeme(x);
                const float tx = ob.x - r.x, ty = ob.y - r.y, tz = ob.z - r.z;
                q.mag = magnitudeFromCos(stdMag, rg, fmaF(tx, sunDir.x, fmaF(ty, sunDir.y, tz * sunDir.z)) / rg);
            }
        }
        track.push_back(q);
        if (x >= span) break;
    }
    return track;
}

}  // namespace astro
