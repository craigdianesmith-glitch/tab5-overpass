// Host unit tests for lib/astro and lib/sgp4 (DESIGN.md milestone M2):
//   ~/.platformio/penv/bin/pio test -e native
// SGP4 against Vallado's published results, GMST, the Sun, the frames, the Earth's shadow,
// the magnitude formula and the pass search against Skyfield for an invented orbit.
#include <unity.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "../support/vallado.h"
#include "astro.h"
#include "fast_math.h"
#include "fast_orbit.h"
#include "passes.h"
#include "satellite.h"

using namespace astro;

void setUp() {}
void tearDown() {}

// --- SGP4 -------------------------------------------------------------------------------

static void sgp4_matches_vallado() {
    const ValladoResult r = runVallado();
    char msg[200];
    std::snprintf(msg, sizeof msg, "%d cases, %d rows, %d failed (%s); near %.6f km, deep %.3f km", r.cases, r.rows,
                  r.failedRows, r.problem.c_str(), r.worstNearKm, r.worstDeepKm);
    TEST_ASSERT_EQUAL_INT_MESSAGE(31, r.cases, msg);
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(700, r.rows, msg);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, r.failedRows, msg);
    // Near-Earth orbits (every satellite a person can see) within a centimetre; deep-space
    // ones within 2 km (dnwrnr's deep-space terms differ from Vallado's latest by up to ~1 km,
    // 0.003 degrees seen from the ground at those ranges).
    TEST_ASSERT_TRUE_MESSAGE(r.worstNearKm < 1e-5, msg);
    TEST_ASSERT_TRUE_MESSAGE(r.worstDeepKm < 2.0, msg);
}

static void sgp4_error_cases_fail_safely() {
    // Vallado's error-code checks: they must throw (caught by Satellite::at), never crash.
    const char* cases[][2] = {
        {"1 33333U 05037B   05333.02012661  .25992681  00000-0  24476-3 0  1534",
         "2 33333  96.4736 157.9986 9950000 244.0492 110.6523  4.00004038 10708"},
        {"1 33334U 78066F   06174.85818871  .00000620  00000-0  10000-3 0  6809",
         "2 33334  68.4714 236.1303 5602877 123.7484 302.5767  0.00001000 67521"},
    };
    for (auto& c : cases) {
        bool threw = false;
        try {
            libsgp4::Tle tle(c[0], c[1]);
            libsgp4::SGP4 model(tle);
            for (double t = 0; t <= 1440; t += 5) model.FindPosition(t);
        } catch (const std::exception&) {
            threw = true;
        }
        TEST_ASSERT_TRUE_MESSAGE(threw, c[0]);
    }
}

// --- Time and frames ----------------------------------------------------------------------

static void gmst_known_values() {
    // J2000.0: 280.46061837 degrees.
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 280.46061837, gmst(2451545.0) / kDeg);
    // Vallado example 3-5: 20 Aug 1992 12:14 UT1, 152.578787886 degrees.
    TEST_ASSERT_DOUBLE_WITHIN(1e-5, 152.578787886, gmst(2448855.009722222) / kDeg);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2440587.5, jdFromUnix(0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-3, 1795780800.0, unixFromJd(jdFromUnix(1795780800.0)));
}

static void observer_on_the_ellipsoid() {
    const Vec3 a = observerEcef({0, 0, 0});
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 6378.137, a.x);
    const Vec3 p = observerEcef({90, 0, 0});
    TEST_ASSERT_DOUBLE_WITHIN(1e-3, 6356.752, p.z);
    const Vec3 h = observerEcef({0, 90, 1000});
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 6379.137, h.y);
}

static void look_overhead_and_north() {
    const Observer o{55.8642, -4.2518, 40};
    const double jd = 2461000.5;
    const Vec3 here = observerEcef(o);
    const double lat = o.latDeg * kDeg, lon = o.lonDeg * kDeg;
    const Vec3 up{std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat)};
    // 400 km straight up the local vertical: elevation 90, range 400.
    const Look l = look(o, jd, ecefToTeme(here + up * 400.0, jd));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 90.0, l.elDeg);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 400.0, l.rangeKm);
    // Due north along the horizon: azimuth 0, elevation 0.
    const Vec3 north{-std::sin(lat) * std::cos(lon), -std::sin(lat) * std::sin(lon), std::cos(lat)};
    const Look n = look(o, jd, ecefToTeme(here + north * 100.0, jd));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 0.0, n.elDeg);
    TEST_ASSERT_TRUE(n.azDeg < 1e-6 || n.azDeg > 360.0 - 1e-6);
}

// --- Sun, shadow, brightness --------------------------------------------------------------

static void sun_vallado_example() {
    // Vallado example 5-1: 2 Apr 2006 0h UT1, (0.9771945, 0.1924424, 0.0834308) AU.
    const Vec3 s = sunPosition(2453827.5) * (1.0 / kAuKm);
    TEST_ASSERT_DOUBLE_WITHIN(2e-5, 0.9771945, s.x);
    TEST_ASSERT_DOUBLE_WITHIN(2e-5, 0.1924424, s.y);
    TEST_ASSERT_DOUBLE_WITHIN(2e-5, 0.0834308, s.z);
}

static void earth_shadow() {
    const Vec3 sun{kAuKm, 0, 0};
    TEST_ASSERT_TRUE(sunlit({7000, 0, 0}, sun));             // on the day side
    TEST_ASSERT_FALSE(sunlit({-7000, 0, 0}, sun));           // straight behind the Earth
    TEST_ASSERT_FALSE(sunlit({-7000, 0, 6000}, sun));        // behind, inside the shadow
    TEST_ASSERT_TRUE(sunlit({-7000, 0, 6500}, sun));         // behind, outside it
}

static void magnitude_formula() {
    // The standard magnitude is at 1,000 km, half lit.
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, -1.8, magnitude(-1.8, 1000, kPi / 2));
    // Twice as far, four times fainter: 1.505 magnitudes.
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -1.8 + 5 * std::log10(2.0), magnitude(-1.8, 2000, kPi / 2));
    // Fully lit (phase 0) is pi times brighter than half lit: 1.243 magnitudes.
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -1.8 - 2.5 * std::log10(kPi), magnitude(-1.8, 1000, 0));
    TEST_ASSERT_TRUE(std::isnan(magnitude(NAN, 1000, 1)));
    TEST_ASSERT_TRUE(std::isnan(magnitude(-1.8, 1000, kPi)));
}

// --- Pass search ----------------------------------------------------------------------------

// An invented ISS-like orbit (not real elements) and, for it, Skyfield 1.55's rise, highest
// and set times (Unix seconds) and highest elevation over the Glasgow test point from
// 27 Nov 2026 12:00 UTC for 48 hours (docs/VALIDATION.md says how they were made).
static const char* kTestStation =
    "TEST STATION,2000-001A,2026-11-27T03:00:00.000000,15.5,.0007,51.6,200.0,70.0,100.0,0,U,99999,999,1000,.0001,.00006,0";
struct Expect { double rise, max, set, maxEl; };
static const Expect kSkyfield[] = {
    {1795785642.29, 1795785949.55, 1795786257.76, 26.655}, {1795791410.84, 1795791728.50, 1795792046.47, 39.456},
    {1795797199.59, 1795797507.24, 1795797814.40, 26.191}, {1795803012.86, 1795803261.98, 1795803510.91, 9.122},
    {1795863492.35, 1795863709.17, 1795863926.45, 6.025},  {1795869156.17, 1795869455.56, 1795869756.09, 21.640},
    {1795874913.54, 1795875230.55, 1795875548.01, 38.427}, {1795880699.04, 1795881011.79, 1795881324.10, 31.165},
    {1795886501.51, 1795886774.46, 1795887046.98, 12.888}, {1795892452.58, 1795892501.23, 1795892550.07, 0.227},
    {1795947062.97, 1795947226.24, 1795947390.11, 2.944},  {1795952675.09, 1795952963.03, 1795953251.97, 16.952},
};

static void check_against_skyfield(const std::vector<Pass>& passes, bool onlyHigh) {
    int k = 0;
    for (const Expect& e : kSkyfield) {
        if (onlyHigh && e.maxEl < 10.0) continue;
        TEST_ASSERT_TRUE_MESSAGE(k < static_cast<int>(passes.size()), "a pass is missing");
        const Pass& p = passes[k++];
        TEST_ASSERT_DOUBLE_WITHIN(1.0, e.rise, unixFromJd(p.aosJd));
        TEST_ASSERT_DOUBLE_WITHIN(1.0, e.set, unixFromJd(p.losJd));
        TEST_ASSERT_DOUBLE_WITHIN(2.0, e.max, unixFromJd(p.maxJd));
        TEST_ASSERT_DOUBLE_WITHIN(0.1, e.maxEl, p.maxEl);
    }
    TEST_ASSERT_EQUAL_INT(k, static_cast<int>(passes.size()));
}

static void passes_match_skyfield() {
    std::string why;
    auto sat = Satellite::fromCsv(kTestStation, &why);
    TEST_ASSERT_NOT_NULL_MESSAGE(sat.get(), why.c_str());
    const Observer o{55.8642, -4.2518, 40};
    const double j0 = jdFromUnix(1795780800.0);
    PassSettings set;
    set.stdMag = -1.8;
    // The reference search (double, every pass above the horizon): all 12.
    const auto all = findPassesReference(*sat, o, j0, j0 + 2.0, set);
    check_against_skyfield(all, false);
    // The fast search (float, for the Tab5): the 8 reaching the minimum elevation, 10 degrees.
    const auto passes = findPasses(*sat, o, j0, j0 + 2.0, set);
    check_against_skyfield(passes, true);
    // Twilight: the 16:33 pass is seen from 16:37:10, when the sky is dark enough, to 16:41:18
    // (down to 10 degrees), the next evening's 17:21 pass from 17:24:39 to 17:27:50; no
    // daytime pass is. Both searches agree.
    for (const auto* list : {&all, &passes}) {
        int seen = 0;
        for (const auto& p : *list) {
            seen += p.visible;
            if (p.visible && std::fabs(unixFromJd(p.aosJd) - 1795797199.6) < 5) {
                TEST_ASSERT_DOUBLE_WITHIN(3.0, 1795797430.0, unixFromJd(p.visStartJd));
                TEST_ASSERT_DOUBLE_WITHIN(3.0, 1795797678.0, unixFromJd(p.visEndJd));
            }
        }
        TEST_ASSERT_EQUAL_INT(2, seen);
    }
    // A track every 5 s, rise to set, when asked for.
    TEST_ASSERT_GREATER_THAN_INT(100, static_cast<int>(passes[1].track.size()));
}

static void fast_orbit_matches_sgp4() {
    // The float model, float throughout after startAt (as the search uses it), against the
    // double one, every 7 minutes for 3 days: within 0.5 km (0.38 km measured: 0.05 s along
    // the orbit, the float sum of the mean anomaly's growth), and the elevation seen from the
    // test point within 0.01 degrees (0.004 measured).
    auto sat = Satellite::fromCsv(kTestStation);
    FastOrbit f;
    TEST_ASSERT_TRUE(f.init(*sat));
    const Observer o{55.8642, -4.2518, 40};
    const double j0 = jdFromUnix(1795780800.0);
    f.startAt((j0 - sat->epochJd()) * 1440.0);
    const FastSky sky(o, j0);
    double worstKm = 0, worstEl = 0;
    for (double dt = 0; dt <= 3.0; dt += 0.005) {
        Vec3 r, v;
        Vec3f q;
        TEST_ASSERT_TRUE(sat->at(j0 + dt, r, v));
        TEST_ASSERT_TRUE(f.positionFrom(static_cast<float>(dt * 1440.0), q));
        worstKm = std::max(worstKm, norm(r - Vec3{q.x, q.y, q.z}));
        const double el = look(o, j0 + dt, r).elDeg;
        if (el > -5) worstEl = std::max(worstEl, std::fabs(sky.elevation(q, static_cast<float>(dt * 86400.0)) - el));
    }
    char msg[80];
    std::snprintf(msg, sizeof msg, "worst %.3f km, %.4f deg", worstKm, worstEl);
    TEST_ASSERT_TRUE_MESSAGE(worstKm < 0.5, msg);
    TEST_ASSERT_TRUE_MESSAGE(worstEl < 0.01, msg);
}

static void fast_math_accuracy() {
    // The float sine, cosine and arcsine the search uses (fast_math.h, and the Tab5's
    // assembly, which is them bit for bit): sin and cos within 1e-7 over a thousand radians
    // either way (9.3e-8 measured), asin within 2e-7 rad (1.7e-7, 2.4 ulp) over [-1, 1], its
    // ends exact and a rounding past them pi/2, and the wrap into [0, 2 pi) fmodf's exactly
    // (for angles that aren't negative, bar the very edge).
    double worstSc = 0, worstAsin = 0;
    uint32_t seed = 12345;
    auto next = [&]() {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return (seed >> 8) * (1.0 / 16777216.0);
    };
    for (int i = 0; i < 200000; ++i) {
        const float x = static_cast<float>((next() - 0.5) * (i % 2 ? 2000.0 : 20.0));
        float s, c;
        fastSinCos(x, s, c);
        worstSc = std::max(worstSc, std::max(std::fabs(s - std::sin(double(x))), std::fabs(c - std::cos(double(x)))));
        const float a = static_cast<float>(next() * 2.0 - 1.0);
        worstAsin = std::max(worstAsin, std::fabs(fastAsin(a) - std::asin(double(a))));
        const float w = static_cast<float>(next() * 500.0 - 20.0);
        const float wr = wrapTwoPi(w);
        TEST_ASSERT_TRUE(wr > -1e-6f && wr < kTwoPiF + 1e-6f);
        if (w >= 0 && wr >= 0 && wr < kTwoPiF) TEST_ASSERT_TRUE(std::fmod(w, kTwoPiF) == wr);
        else if (wr >= 0 && wr < kTwoPiF) TEST_ASSERT_FLOAT_WITHIN(1e-6f, std::fmod(w, kTwoPiF) + kTwoPiF, wr);
    }
    char msg[80];
    std::snprintf(msg, sizeof msg, "sin/cos %.3g, asin %.3g", worstSc, worstAsin);
    TEST_ASSERT_TRUE_MESSAGE(worstSc < 1.0e-7, msg);
    TEST_ASSERT_TRUE_MESSAGE(worstAsin < 2.0e-7, msg);
    const float pio2 = static_cast<float>(kPi / 2);
    TEST_ASSERT_EQUAL_FLOAT(pio2, fastAsin(1.0f));
    TEST_ASSERT_EQUAL_FLOAT(-pio2, fastAsin(-1.0f));
    TEST_ASSERT_EQUAL_FLOAT(pio2, fastAsin(std::nextafter(1.0f, 2.0f)));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, fastAsin(0.0f));
    // The brightness's (fast_math.h): acos within 3e-7 rad, its ends exact; ln and exp within
    // 1.5e-7 relative (ln: of its size or 1, whichever is more); atan2 within 3e-7 rad.
    double worstAcos = 0, worstLn = 0, worstExp = 0, worstAtan2 = 0;
    for (int i = 0; i < 200000; ++i) {
        const float c = static_cast<float>(next() * 2.0 - 1.0);
        worstAcos = std::max(worstAcos, std::fabs(fastAcos(c) - std::acos(double(c))));
        const float x = static_cast<float>(std::ldexp(1.0 + next(), static_cast<int>(next() * 80) - 40));
        worstLn = std::max(worstLn, std::fabs(fastLn(x) - std::log(double(x))) / std::max(1.0, std::fabs(std::log(double(x)))));
        const float y = static_cast<float>(next() * 40.0 - 20.0);
        worstExp = std::max(worstExp, std::fabs(fastExp(y) / std::exp(double(y)) - 1.0));
        const float ay = static_cast<float>((next() - 0.5) * std::pow(10.0, next() * 6 - 3));
        const float ax = static_cast<float>((next() - 0.5) * std::pow(10.0, next() * 6 - 3));
        worstAtan2 = std::max(worstAtan2, std::fabs(fastAtan2(ay, ax) - std::atan2(double(ay), double(ax))));
    }
    std::snprintf(msg, sizeof msg, "acos %.3g, ln %.3g, exp %.3g, atan2 %.3g", worstAcos, worstLn, worstExp, worstAtan2);
    TEST_ASSERT_TRUE_MESSAGE(worstAcos < 3e-7 && worstLn < 1.5e-7 && worstExp < 1.5e-7 && worstAtan2 < 3e-7, msg);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, fastAcos(1.0f));
    TEST_ASSERT_EQUAL_FLOAT(static_cast<float>(kPi), fastAcos(-1.0f));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, fastLn(1.0f));
    TEST_ASSERT_EQUAL_FLOAT(1.0f, fastExp(0.0f));
}

static void fast_sun_moon_matches_double() {
    // The Sun and the Moon in float (FastSunMoon: the search's) against the double series
    // they copy, every half hour for 3 days from 27 starts over 27 years: within 1e-4
    // degrees and 1e-5 of the distance (4.5e-5 and 7.4e-5 degrees, 3.9e-7 measured), the
    // Moon's lit fraction within 1e-5 (7.7e-7).
    double worstSun = 0, worstMoon = 0, worstR = 0, worstLit = 0;
    for (double jd0 = 2460000.5; jd0 < 2470000; jd0 += 371.3) {
        const FastSunMoon b(jd0);
        for (double sec = 0; sec <= 3 * 86400; sec += 1800) {
            const double jd = jd0 + sec / 86400;
            const Vec3 sd = sunPosition(jd), md = moonPosition(jd);
            const Vec3f sf = b.sun(static_cast<float>(sec)), mf = b.moon(static_cast<float>(sec));
            auto angle = [](Vec3 a, Vec3f f) {
                const Vec3 g{f.x, f.y, f.z};
                return std::acos(std::min(1.0, dot(a, g) / (norm(a) * norm(g)))) / kDeg;
            };
            worstSun = std::max(worstSun, angle(sd, sf));
            worstMoon = std::max(worstMoon, angle(md, mf));
            worstR = std::max(worstR, std::fabs(norm(Vec3{sf.x, sf.y, sf.z}) / norm(sd) - 1));
            worstR = std::max(worstR, std::fabs(norm(Vec3{mf.x, mf.y, mf.z}) / norm(md) - 1));
            worstLit = std::max(worstLit, std::fabs(FastSunMoon::moonLit(sf, mf) - moonIlluminated(jd)));
        }
        // The Sun alone, as passTrack makes it.
        const Vec3f s1 = FastSunMoon(jd0, false).sun(3600.0f), s2 = b.sun(3600.0f);
        TEST_ASSERT_TRUE(s1.x == s2.x && s1.y == s2.y && s1.z == s2.z);
    }
    char msg[120];
    std::snprintf(msg, sizeof msg, "Sun %.3g deg, Moon %.3g deg, distance %.3g, lit %.3g", worstSun, worstMoon, worstR, worstLit);
    TEST_ASSERT_TRUE_MESSAGE(worstSun < 1e-4 && worstMoon < 1e-4 && worstR < 1e-5 && worstLit < 1e-5, msg);
}

static void brightness_matches_double() {
    // A visibility sample's magnitude and naked-eye margin (FastSky::seen, in float) against
    // astro.cpp's double magnitude(), skyLimit() and extinction() of the same satellite, Sun
    // and Moon: the test orbit through 3 days from Glasgow, every lit moment above 0.5
    // degrees, Bortle 1 to 9, under twilight and the Moon: within 0.003 magnitudes (0.0008
    // measured, 1,167 samples). (Phase
    // angles past 170 degrees are left out: backlit, magnitude 10 or fainter, where the phase
    // from a float dot product has a few millionths of a radian left and the magnitude grows
    // as its cube: 0.03 apart at 179.7 degrees, as it was with acosf.)
    auto sat = Satellite::fromCsv(kTestStation);
    const Observer o{55.8642, -4.2518, 40};
    const double j0 = jdFromUnix(1795780800.0);
    FastOrbit f;
    TEST_ASSERT_TRUE(f.init(*sat));
    f.startAt((j0 - sat->epochJd()) * 1440.0);
    const FastSky sky(o, j0);
    const FastSunMoon bodies(j0);
    double worstMag = 0, worstMargin = 0;
    int samples = 0;
    for (float t = 0; t < 3 * 86400; t += 7) {
        Vec3f q;
        if (!f.positionFrom(t / 60.0f, q) || sky.elevation(q, t) < 0.5f) continue;
        // The Sun and Moon placed a little off the moment, so the twilight and the Moon vary.
        const Vec3f sunKm = bodies.sun(t + 4000.0f), moonKm = bodies.moon(t);
        const float sn = 1.0f / std::sqrt(sunKm.x * sunKm.x + sunKm.y * sunKm.y + sunKm.z * sunKm.z);
        const int bortle = 1 + samples % 9;
        FastPassConsts v{};
        v.sunX = sunKm.x, v.sunY = sunKm.y, v.sunZ = sunKm.z;
        v.sunDirX = sunKm.x * sn, v.sunDirY = sunKm.y * sn, v.sunDirZ = sunKm.z * sn;
        v.moonX = moonKm.x, v.moonY = moonKm.y, v.moonZ = moonKm.z;
        v.minEl = 0.0f;
        v.sunMax = 90.0f;
        v.stdMag = -1.8f;
        v.dark = static_cast<float>(bortleLimit(bortle));
        const float lit = FastSunMoon::moonLit(sunKm, moonKm);
        v.moonK = 1.5f * lit * std::min(1.0f, std::max(0.0f, (v.dark - 4.0f) / 3.6f));
        v.judge = 1;
        float out[2] = {NAN, NAN};
        if (!sky.seenC(q, v, t, 2, out)) continue;
        // The same in double.
        const double jd = j0 + t / 86400.0;
        const Vec3 r{q.x, q.y, q.z}, sun{sunKm.x, sunKm.y, sunKm.z}, moon{moonKm.x, moonKm.y, moonKm.z};
        const Look l = look(o, jd, r);
        const double mag = magnitude(-1.8, l.rangeKm, phaseAngle(o, jd, r, sun));
        const double margin = skyLimit(bortle, look(o, jd, sun).elDeg, look(o, jd, moon).elDeg, lit) - (mag + extinction(l.elDeg));
        if (phaseAngle(o, jd, r, sun) > 170 * kDeg) continue;
        worstMag = std::max(worstMag, std::fabs(out[0] - mag));
        worstMargin = std::max(worstMargin, std::fabs(out[1] - margin));
        ++samples;
    }
    char msg[120];
    std::snprintf(msg, sizeof msg, "%d samples: magnitude %.3g, margin %.3g", samples, worstMag, worstMargin);
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(1000, samples, msg);
    TEST_ASSERT_TRUE_MESSAGE(worstMag < 0.003 && worstMargin < 0.003, msg);
}

static void bad_csv_is_refused() {
    std::string why;
    TEST_ASSERT_NULL(Satellite::fromCsv("not,a,satellite", &why).get());
    TEST_ASSERT_FALSE(why.empty());
}


// --- Moon and the naked eye -------------------------------------------------------------------

static void moon_matches_meeus() {
    // Meeus, Astronomical Algorithms, example 47.a (1992 Apr 12 0h TD): ecliptic longitude
    // 133.162655, latitude -3.229126, distance 368,409.7 km; example 48.a: 0.679 lit. The
    // low-precision series is good to about 0.3 degrees.
    const double jd = 2448724.5;
    const Vec3 m = moonPosition(jd);
    const double t = (jd - 2451545.0) / 36525.0, eps = (23.439291 - 0.0130042 * t) * kDeg;
    const double y = m.y * std::cos(eps) + m.z * std::sin(eps), z = -m.y * std::sin(eps) + m.z * std::cos(eps);
    double lon = std::atan2(y, m.x) / kDeg;
    if (lon < 0) lon += 360.0;
    TEST_ASSERT_DOUBLE_WITHIN(0.3, 133.162655, lon);
    TEST_ASSERT_DOUBLE_WITHIN(0.3, -3.229126, std::asin(z / norm(m)) / kDeg);
    TEST_ASSERT_DOUBLE_WITHIN(1000.0, 368409.7, norm(m));
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 0.679, moonIlluminated(jd));
}

static void sky_limits() {
    // Dark skies by class; twilight brightens every sky alike; the Moon matters under a dark
    // sky, not a city's; extinction grows toward the horizon.
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 7.6, skyLimit(1, -30, -10, 0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 4.0, skyLimit(9, -30, -10, 0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 3.0, skyLimit(1, -9, -10, 0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1.0, skyLimit(5, -3, -10, 0));
    TEST_ASSERT_TRUE(skyLimit(1, -30, 60, 1) < 6.5);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 4.0, skyLimit(9, -30, 60, 1));
    TEST_ASSERT_DOUBLE_WITHIN(1e-3, 0.0, extinction(90));
    TEST_ASSERT_TRUE(extinction(10) > 1.0 && extinction(30) < 0.3);
}

static void naked_eye_judgement() {
    // The invented test orbit's 16:33 twilight pass (highest 26 degrees): an ISS-bright object
    // (-1.8) is a naked-eye sight even in a city (Bortle 9); one of magnitude 8 isn't, even in
    // the darkest sky.
    auto sat = Satellite::fromCsv(kTestStation);
    const Observer o{55.8642, -4.2518, 40};
    const double j0 = jdFromUnix(1795780800.0);
    PassSettings set;
    set.keepTrack = false;
    set.bortle = 9;
    set.stdMag = -1.8;
    auto passes = findPasses(*sat, o, j0, j0 + 2.0, set);
    const Pass* twilight = nullptr;
    for (const auto& p : passes)
        if (std::fabs(unixFromJd(p.aosJd) - 1795797199.6) < 5) twilight = &p;
    TEST_ASSERT_NOT_NULL(twilight);
    TEST_ASSERT_TRUE(twilight->visible && twilight->nakedEye && twilight->bestMargin > 1.0);
    set.bortle = 1;
    set.stdMag = 8.0;
    passes = findPasses(*sat, o, j0, j0 + 2.0, set);
    for (const auto& p : passes) TEST_ASSERT_FALSE(p.nakedEye);
    // With no class given, no judgement is made.
    set.bortle = 0;
    passes = findPasses(*sat, o, j0, j0 + 2.0, set);
    for (const auto& p : passes) TEST_ASSERT_TRUE(std::isnan(p.bestMargin));
}

static void shared_setup_is_bit_exact() {
    // The predictor builds FastSky and FastSunMoon once for all its satellites (PassSettings::sky,
    // sunMoon); every field of every pass must be the same as findPasses building its own.
    auto sat = Satellite::fromCsv(kTestStation);
    const Observer o{55.8642, -4.2518, 40};
    const double j0 = jdFromUnix(1795780800.0);
    PassSettings set;
    set.keepTrack = false;
    set.bortle = 5;
    set.stdMag = -1.8;
    const auto own = findPasses(*sat, o, j0, j0 + 2.0, set);
    const FastSky sky(o, j0);
    const FastSunMoon sunMoon(j0);
    set.sky = &sky;
    set.sunMoon = &sunMoon;
    const auto shared = findPasses(*sat, o, j0, j0 + 2.0, set);
    TEST_ASSERT_TRUE(own.size() >= 4);
    TEST_ASSERT_EQUAL(own.size(), shared.size());
    int visible = 0;
    for (size_t i = 0; i < own.size(); ++i) {
        const Pass &a = own[i], &b = shared[i];
        visible += a.visible;
        TEST_ASSERT_TRUE(a.aosJd == b.aosJd && a.losJd == b.losJd && a.maxJd == b.maxJd);
        TEST_ASSERT_TRUE(a.visStartJd == b.visStartJd && a.visEndJd == b.visEndJd && a.visible == b.visible);
        TEST_ASSERT_TRUE(a.maxEl == b.maxEl && a.aosAz == b.aosAz && a.losAz == b.losAz);
        TEST_ASSERT_TRUE(a.shadowInJd == b.shadowInJd && a.shadowOutJd == b.shadowOutJd);
        TEST_ASSERT_TRUE(a.nakedEye == b.nakedEye && a.visibleEnds == b.visibleEnds);
        TEST_ASSERT_TRUE(std::memcmp(&a.peakMag, &b.peakMag, sizeof(float)) == 0);
        TEST_ASSERT_TRUE(std::memcmp(&a.bestMargin, &b.bestMargin, sizeof(float)) == 0);
    }
    TEST_ASSERT_TRUE(visible > 0);  // the Sun and Moon were used
}

static void watch_it_vanish() {
    // From a Madrid test point (40.4168 N, 3.7038 W, 650 m) the invented orbit's evening pass
    // rising at 1795803097.6 fades out in mid-sky: it enters the Earth's shadow at
    // 1795803543.0 by Skyfield 1.55 (is_sunlit, DE421). Its visible part ends there.
    auto sat = Satellite::fromCsv(kTestStation);
    const Observer o{40.4168, -3.7038, 650};
    const double j0 = jdFromUnix(1795780800.0);
    PassSettings set;
    set.keepTrack = false;
    const Pass* p = nullptr;
    const auto passes = findPasses(*sat, o, j0, j0 + 2.0, set);
    for (const auto& q : passes)
        if (std::fabs(unixFromJd(q.aosJd) - 1795803097.6) < 5) p = &q;
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_TRUE(p->visible);
    TEST_ASSERT_TRUE(p->visibleEnds == Pass::End::Shadow);
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 1795803543.0, unixFromJd(p->shadowInJd));
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 1795803543.0, unixFromJd(p->visEndJd));
    // Its track: every 5 s from rise to set, sunlit up to the vanishing and dark after it.
    const auto track = passTrack(*sat, o, p->aosJd, p->losJd, set);
    TEST_ASSERT_INT_WITHIN(2, (int)((p->losJd - p->aosJd) * 86400 / 5) + 1, (int)track.size());
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 0.0f, track.front().el);
    for (const auto& pt : track) {
        const double t = unixFromJd(pt.jd);
        if (t < 1795803540.0) TEST_ASSERT_TRUE(pt.sunlit);
        if (t > 1795803546.0) TEST_ASSERT_FALSE(pt.sunlit);
    }
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(sgp4_matches_vallado);
    RUN_TEST(sgp4_error_cases_fail_safely);
    RUN_TEST(gmst_known_values);
    RUN_TEST(observer_on_the_ellipsoid);
    RUN_TEST(look_overhead_and_north);
    RUN_TEST(sun_vallado_example);
    RUN_TEST(earth_shadow);
    RUN_TEST(magnitude_formula);
    RUN_TEST(passes_match_skyfield);
    RUN_TEST(fast_orbit_matches_sgp4);
    RUN_TEST(fast_math_accuracy);
    RUN_TEST(fast_sun_moon_matches_double);
    RUN_TEST(brightness_matches_double);
    RUN_TEST(bad_csv_is_refused);
    RUN_TEST(moon_matches_meeus);
    RUN_TEST(sky_limits);
    RUN_TEST(naked_eye_judgement);
    RUN_TEST(shared_setup_is_bit_exact);
    RUN_TEST(watch_it_vanish);
    return UNITY_END();
}
