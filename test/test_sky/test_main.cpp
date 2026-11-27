// Host unit tests for lib/sky, the real sky (DESIGN.md 5.3, 5.4, 6.3, 7.2):
//   ~/.platformio/penv/bin/pio test -e native
// Precession against Meeus, the horizon frame (the pole's altitude is the latitude), the dome's
// projection and orientation, the planets and their magnitudes against JPL Horizons, the Moon
// from Glasgow against Horizons, the constellation lines, the star table (the SAO catalogue:
// positions, magnitudes, names, colours) and the flash budget.
#include <unity.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "astro.h"
#include "sky.h"
#include "sky_kernels.h"

void setUp() {}
void tearDown() {}

static const astro::Observer kGlasgow{55.8642, -4.2518, 40.0};
static constexpr double kDeg = astro::kDeg;

// The angle between two directions given as RA/Dec, arcminutes.
static double sepArcmin(double ra1, double dec1, double ra2, double dec2) {
    const double c = std::sin(dec1 * kDeg) * std::sin(dec2 * kDeg) +
                     std::cos(dec1 * kDeg) * std::cos(dec2 * kDeg) * std::cos((ra1 - ra2) * kDeg);
    return std::acos(c > 1 ? 1 : (c < -1 ? -1 : c)) / kDeg * 60.0;
}

static void applyD(const double m[9], const double v[3], double out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = m[i * 3] * v[0] + m[i * 3 + 1] * v[1] + m[i * 3 + 2] * v[2];
}

// --- Frames -----------------------------------------------------------------------------------
// Meeus, Astronomical Algorithms (2nd ed.), example 21.b: theta Persei, J2000 RA 41.049942,
// Dec +49.228467 with proper motion +0.03425 s and -0.0895" a year, to 2028 Nov 13.19 TD
// (JDE 2462088.69): RA 41.547214, Dec +49.348483. (J2000: 2h 44m 11.986s, +49 13' 42.48".)
void precession_matches_meeus_21b() {
    const double years = (2462088.69 - 2451545.0) / 365.25;
    const double ra0 = 41.049942 + years * 0.03425 * 15.0 / 3600.0;
    const double dec0 = 49.228467 - years * 0.0895 / 3600.0;
    double P[9];
    sky::precessionMatrix(2462088.69, P);
    const double v[3] = {std::cos(dec0 * kDeg) * std::cos(ra0 * kDeg), std::cos(dec0 * kDeg) * std::sin(ra0 * kDeg),
                         std::sin(dec0 * kDeg)};
    double w[3];
    applyD(P, v, w);
    const double ra = std::atan2(w[1], w[0]) / kDeg, dec = std::asin(w[2]) / kDeg;
    TEST_ASSERT_DOUBLE_WITHIN(1.0 / 3600.0, 41.547214, ra);
    TEST_ASSERT_DOUBLE_WITHIN(1.0 / 3600.0, 49.348483, dec);
}

// The pole of date stands at the observer's (geodetic) latitude, due north, at any time;
// Polaris (SIMBAD J2000: 02h 31m 49.09s, +89 15' 50.8") within its 0.7 degrees of it.
void pole_altitude_is_the_latitude() {
    for (double jd : {2461373.25, 2461373.5, 2461373.75, 2433282.5, 2488068.5}) {
        double P[9];
        sky::precessionMatrix(jd, P);
        // The pole of date in J2000: P's transpose times (0, 0, 1) is P's third row.
        const sky::Vec3f pole = {static_cast<float>(P[6]), static_cast<float>(P[7]), static_cast<float>(P[8])};
        const sky::Mat3f m = sky::j2000ToHorizon(jd, kGlasgow);
        float alt, az;
        sky::altAz(m.apply(pole), alt, az);
        TEST_ASSERT_FLOAT_WITHIN(0.01f, 55.8642f, alt);
        TEST_ASSERT_TRUE(az < 0.05f || az > 359.95f);
        const sky::Vec3f polaris = sky::fromRaDec((2 + 31 / 60.0 + 49.09 / 3600.0) * 15.0, 89 + 15 / 60.0 + 50.8 / 3600.0);
        sky::altAz(m.apply(polaris), alt, az);
        TEST_ASSERT_FLOAT_WITHIN(0.80f, 55.8642f, alt);
    }
}

// Vega (J2000 18h 36m 56.3s, +38 47' 01") on the meridian at its upper culmination: due south
// at altitude 90 - 55.86 + 38.78 = 72.9, when the local sidereal time equals its RA (of date).
void vega_culminates_due_south() {
    const double ra = (18 + 36 / 60.0 + 56.3 / 3600.0) * 15.0, dec = 38 + 47 / 60.0 + 1 / 3600.0;
    // Find the time near 2026-11-28 when it is highest (scan in 1-minute steps over a day).
    const sky::Vec3f vega = sky::fromRaDec(ra, dec);
    float best = -90, bestAz = 0;
    for (int k = 0; k < 1440; ++k) {
        const double jd = 2461373.0 + k / 1440.0;
        float alt, az;
        sky::altAz(sky::j2000ToHorizon(jd, kGlasgow).apply(vega), alt, az);
        if (alt > best) best = alt, bestAz = az;
    }
    // + 0.023: Vega's declination of date is 84 arcseconds higher than J2000's by 2026.
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 90.0f - 55.8642f + 38.7836f + 0.023f, best);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 180.0f, bestAz);
}

void alt_az_round_trip() {
    for (float alt : {-30.0f, 0.0f, 12.5f, 45.0f, 89.0f})
        for (float az : {0.0f, 45.0f, 90.0f, 200.0f, 359.0f}) {
            float a2, z2;
            sky::altAz(sky::fromAltAz(alt, az), a2, z2);
            TEST_ASSERT_FLOAT_WITHIN(1e-3f, alt, a2);
            float dz = std::fabs(z2 - az);
            if (dz > 180) dz = 360 - dz;
            TEST_ASSERT_TRUE(dz < 1e-3f || alt > 88.9f);
        }
}

// --- The dome ---------------------------------------------------------------------------------
void dome_orientation_east_on_the_left() {
    sky::Dome d;  // centre (360, 360), radius 340, east left
    float x, y;
    TEST_ASSERT_TRUE(sky::domeProject(d, sky::fromAltAz(90, 0), x, y));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 360, x);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 360, y);
    sky::domeProject(d, sky::fromAltAz(0, 0), x, y);  // north horizon: top
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 360, x);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 20, y);
    sky::domeProject(d, sky::fromAltAz(0, 90), x, y);  // east: left
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 20, x);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 360, y);
    sky::domeProject(d, sky::fromAltAz(0, 180), x, y);  // south: bottom
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 700, y);
    sky::domeProject(d, sky::fromAltAz(30, 270), x, y);  // west at 30 degrees: right, r = 2R/3
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 360 + 340 * 60.0f / 90.0f, x);
    TEST_ASSERT_FALSE(sky::domeProject(d, sky::fromAltAz(-5, 10), x, y));
    d.eastLeft = false;
    sky::domeProject(d, sky::fromAltAz(0, 90), x, y);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 700, x);
}

// The fast arctangent against the library's, everywhere on the sky; and back again.
void dome_projection_is_equidistant_and_inverts() {
    sky::Dome d;
    for (int i = 0; i < 2000; ++i) {
        const float alt = -20.0f + 110.0f * (i % 97) / 96.0f, az = 360.0f * (i % 89) / 89.0f;
        if (alt > 90) continue;
        const sky::Vec3f v = sky::fromAltAz(alt, az);
        float x, y;
        sky::domeProject(d, v, x, y);
        const float r = std::sqrt((x - d.cx) * (x - d.cx) + (y - d.cy) * (y - d.cy));
        TEST_ASSERT_FLOAT_WITHIN(0.01f, d.radius * (90.0f - alt) / 90.0f, r);
        const sky::Vec3f back = sky::domeUnproject(d, x, y);
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f, sky::dot(back, v));
    }
}

void dome_angle_towards() {
    sky::Dome d;
    // From the zenith towards the east horizon: left on the screen (angle pi).
    const float a = sky::domeAngleTowards(d, sky::fromAltAz(90, 0), sky::fromAltAz(0, 90));
    TEST_ASSERT_FLOAT_WITHIN(1e-3f, 3.14159f, std::fabs(a));
    // From low in the south towards the zenith: up the screen (-pi/2).
    const float b = sky::domeAngleTowards(d, sky::fromAltAz(10, 180), sky::fromAltAz(90, 0));
    TEST_ASSERT_FLOAT_WITHIN(1e-3f, -1.5708f, b);
}

// --- Planets -----------------------------------------------------------------------------------
// JPL Horizons (ssd.jpl.nasa.gov/api/horizons.api, queried 27 Nov 2026): EPHEM_TYPE=OBSERVER,
// CENTER='500@399' (geocentre), QUANTITIES='1,9,24' (astrometric ICRF RA/Dec, APmag, the
// Sun-target-observer angle), times in UT. Columns: JD, RA, Dec, APmag, phase angle.
struct HorizonsRow {
    double jd, ra, dec, mag, phase;
};
static const HorizonsRow kHorizons[sky::kPlanetCount][5] = {
    {{2433282.5, 302.620421505, -21.319350821, -0.531, 76.9420},  // Mercury
     {2451545.0, 272.085216823, -24.420380797, -0.734, 18.2386},
     {2461373.25, 226.515015384, -15.598501014, -0.669, 51.8271},
     {2468146.5, 105.774130007, 24.637767999, -0.310, 70.6521},
     {2488068.5, 286.526240415, -24.657321224, -0.974, 16.2008}},
    {{2433282.5, 319.928887204, -14.936110250, -4.919, 124.7810},  // Venus
     {2451545.0, 239.901182168, -18.451853395, -4.066, 58.9239},
     {2461373.25, 204.932949639, -9.137189855, -4.883, 118.8512},
     {2468146.5, 108.092293091, 23.821711825, -3.888, 33.3072},
     {2488068.5, 320.514022814, -17.373526880, -4.056, 59.2062}},
    {{2433282.5, 183.668230562, 1.147980751, 0.549, 35.8428},  // Mars
     {2451545.0, 330.524600894, -13.180499386, 1.083, 31.4632},
     {2461373.25, 153.580088056, 13.328219831, 0.437, 37.2772},
     {2468146.5, 71.542573622, 22.670933610, 1.356, 7.1669},
     {2488068.5, 25.401871916, 11.526503350, -0.434, 37.9134}},
    {{2433282.5, 309.769287161, -19.039005361, -1.987, 4.9634},  // Jupiter
     {2451545.0, 23.869829157, 8.595898751, -2.521, 11.0305},
     {2461373.25, 148.828109124, 13.490455240, -2.175, 10.5206},
     {2468146.5, 343.113764824, -8.319463288, -2.452, 11.3937},
     {2488068.5, 198.673425181, -6.522471909, -1.926, 10.1826}},
    {{2433282.5, 171.727060099, 5.752978153, 0.771, 5.6525},  // Saturn
     {2451545.0, 38.765998675, 12.616277574, 0.104, 5.3163},
     {2461373.25, 8.082549447, 0.663876336, 0.598, 5.1195},
     {2468146.5, 245.152293234, -19.493576895, 0.119, 1.7092},
     {2488068.5, 203.283797134, -7.119716698, 0.753, 5.6134}},
};

// Positions within an arcminute, 1950 to 2100 (the target was a few), the worst printed.
void planets_match_horizons() {
    const double limit[sky::kPlanetCount] = {1.0, 1.0, 1.0, 1.0, 1.0};  // arcminutes
    for (int p = 0; p < sky::kPlanetCount; ++p) {
        double worst = 0;
        const char* name = "";
        for (const HorizonsRow& h : kHorizons[p]) {
            sky::Planet out[sky::kPlanetCount];
            sky::planets(h.jd, out);
            const double s = sepArcmin(out[p].raDeg, out[p].decDeg, h.ra, h.dec);
            worst = s > worst ? s : worst;
            name = out[p].name;
            TEST_ASSERT_FLOAT_WITHIN(0.5, h.phase, out[p].phaseDeg);
            char msg[96];
            std::snprintf(msg, sizeof msg, "%s at JD %.2f: %.2f arcmin", out[p].name, h.jd, s);
            TEST_ASSERT_TRUE_MESSAGE(s < limit[p], msg);
        }
        char msg[96];
        std::snprintf(msg, sizeof msg, "%s: worst %.2f arcmin", name, worst);
        TEST_MESSAGE(msg);
    }
}

// Magnitudes against Horizons' (which uses Mallama and Hilton 2018 too). Mars leaves out the
// formula's rotation and season terms (up to about 0.2 mag), Saturn's rings are modelled.
void planet_magnitudes_match_horizons() {
    const double tol[sky::kPlanetCount] = {0.05, 0.05, 0.25, 0.05, 0.25};
    for (int p = 0; p < sky::kPlanetCount; ++p)
        for (const HorizonsRow& h : kHorizons[p]) {
            sky::Planet out[sky::kPlanetCount];
            sky::planets(h.jd, out);
            char msg[96];
            std::snprintf(msg, sizeof msg, "%s at JD %.2f: %.3f vs %.3f", out[p].name, h.jd, out[p].mag, h.mag);
            TEST_ASSERT_TRUE_MESSAGE(std::fabs(out[p].mag - h.mag) <= tol[p], msg);
        }
}

// Venus always between -3.8 and -4.95 (it is never fainter than -3.8 or brighter than -4.9
// when it can be seen; at conjunction, hidden by the Sun, it can dip slightly lower).
void venus_magnitude_is_sane() {
    double lo = 0, hi = -10;
    for (int d = 0; d < 2 * 584; d += 3) {
        sky::Planet out[sky::kPlanetCount];
        sky::planets(2461000.5 + d, out);
        if (out[sky::Venus].elongationDeg < 10) continue;  // in the Sun's glare
        lo = std::fmin(lo, out[sky::Venus].mag);
        hi = std::fmax(hi, out[sky::Venus].mag);
        TEST_ASSERT_TRUE(out[sky::Venus].illuminated >= 0 && out[sky::Venus].illuminated <= 1);
    }
    TEST_ASSERT_TRUE(lo > -4.95 && lo < -4.6);
    TEST_ASSERT_TRUE(hi < -3.8 && hi > -4.1);
}

// --- Moon -------------------------------------------------------------------------------------
// Horizons, CENTER='coord@399', SITE_COORD='-4.2518,55.8642,0.040' (Glasgow, geodetic),
// QUANTITIES='4,10': apparent azimuth and elevation (airless) and the lit percentage.
void moon_from_glasgow_matches_horizons() {
    struct Row {
        double jd, az, el, lit;
    };
    const Row rows[] = {{2461373.25, 25.149636467, -10.947349667, 76.60041},
                        {2461375.0, 280.114380145, 6.094115634, 58.62464},
                        {2461380.5, 49.537049908, -46.007444087, 8.45533}};
    for (const Row& r : rows) {
        const sky::MoonView m = sky::moonView(r.jd, kGlasgow);
        float daz = std::fabs(m.azDeg - static_cast<float>(r.az));
        if (daz > 180) daz = 360 - daz;
        TEST_ASSERT_FLOAT_WITHIN(0.5f, r.el, m.altDeg);
        TEST_ASSERT_TRUE(daz * std::cos(r.el * kDeg) < 0.5f);
        TEST_ASSERT_FLOAT_WITHIN(0.02f, r.lit / 100.0, m.illuminated);
    }
    // 28 Nov 2026 is three days after full Moon (24 Nov): waning; 6 Dec is near new (9 Dec).
    TEST_ASSERT_FALSE(sky::moonView(2461373.25, kGlasgow).waxing);
    TEST_ASSERT_TRUE(sky::moonView(2461388.5, kGlasgow).waxing);  // 13 Dec: a young Moon
}

void sun_below_horizon_at_night() {
    float alt, az;
    sky::altAz(sky::sunHorizon(2461373.25, kGlasgow), alt, az);  // 18:00 UTC, late November: -17
    TEST_ASSERT_TRUE(alt < -12 && alt > -25);
    TEST_ASSERT_TRUE(az > 230 && az < 290);  // set in the south-west, now west-south-west below
    TEST_ASSERT_FLOAT_WITHIN(0.2f, static_cast<float>(astro::sunElevationDeg(kGlasgow, 2461373.25)), alt);
}

// --- Constellations ---------------------------------------------------------------------------
void constellation_lines_are_valid() {
    TEST_ASSERT_EQUAL(89, sky::constellationCount());
    const int nv = sky::lineVertexCount(), ns = sky::lineSegmentCount();
    TEST_ASSERT_TRUE(nv > 600 && nv < 1000);
    TEST_ASSERT_TRUE(ns > 600 && ns < 1000);
    for (int v = 0; v < nv; ++v) TEST_ASSERT_FLOAT_WITHIN(2e-4f, 1.0f, std::sqrt(sky::dot(sky::lineVertexJ2000(v), sky::lineVertexJ2000(v))));
    int total = 0;
    for (int c = 0; c < sky::constellationCount(); ++c) {
        int first, count;
        sky::constellationSegments(c, first, count);
        TEST_ASSERT_EQUAL(total, first);
        total += count;
        TEST_ASSERT_TRUE(count > 0);
        TEST_ASSERT_EQUAL(3, static_cast<int>(std::strlen(sky::constellationAbbr(c))));
        for (int s = first; s < first + count; ++s) {
            int a, b;
            sky::lineSegment(s, a, b);
            TEST_ASSERT_TRUE(a >= 0 && a < nv && b >= 0 && b < nv && a != b);
            // No segment longer than 45 degrees (a wrapped RA would make one span the sky).
            TEST_ASSERT_TRUE(sky::dot(sky::lineVertexJ2000(a), sky::lineVertexJ2000(b)) > std::cos(45 * kDeg));
        }
    }
    TEST_ASSERT_EQUAL(ns, total);
    // Orion has a vertex at Betelgeuse (J2000 05h 55m 10.3s, +07 24' 25") and one at Rigel
    // (05h 14m 32.3s, -08 12' 06").
    int ori = -1;
    for (int c = 0; c < sky::constellationCount(); ++c)
        if (!std::strcmp(sky::constellationAbbr(c), "Ori")) ori = c;
    TEST_ASSERT_TRUE(ori >= 0);
    TEST_ASSERT_EQUAL_STRING("Orion", sky::constellationName(ori));
    auto near = [&](double raH, double decD) {
        int first, count;
        sky::constellationSegments(ori, first, count);
        for (int s = first; s < first + count; ++s) {
            int a, b;
            sky::lineSegment(s, a, b);
            for (int v : {a, b}) {
                double ra, dec;
                sky::toRaDec(sky::lineVertexJ2000(v), ra, dec);
                if (sepArcmin(ra, dec, raH * 15.0, decD) < 1.0) return true;
            }
        }
        return false;
    };
    TEST_ASSERT_TRUE(near(5 + 55 / 60.0 + 10.3 / 3600.0, 7 + 24 / 60.0 + 25 / 3600.0));
    TEST_ASSERT_TRUE(near(5 + 14 / 60.0 + 32.3 / 3600.0, -(8 + 12 / 60.0 + 6 / 3600.0)));
}

// --- Stars ------------------------------------------------------------------------------------
static int findStar(const char* name) {
    for (int k = 0; k < sky::namedStarCount(); ++k) {
        const int i = sky::namedStarIndex(k);
        if (!std::strcmp(sky::starName(i), name)) return i;
    }
    return -1;
}

void named_stars_at_their_j2000_positions() {
    if (sky::starCount() == 0) TEST_IGNORE_MESSAGE("empty star table");
    struct Known {
        const char* name;
        double raH, decD, mag;
    };
    // J2000 positions and V (SIMBAD values, rounded). The catalogue's V is to 0.1 mag on the
    // older Harvard scale (Sirius -1.6, Polaris 2.1), hence 0.15.
    const Known known[] = {{"Sirius", 6 + 45 / 60.0 + 8.92 / 3600.0, -(16 + 42 / 60.0 + 58.0 / 3600.0), -1.46},
                           {"Vega", 18 + 36 / 60.0 + 56.34 / 3600.0, 38 + 47 / 60.0 + 1.3 / 3600.0, 0.03},
                           {"Polaris", 2 + 31 / 60.0 + 49.09 / 3600.0, 89 + 15 / 60.0 + 50.8 / 3600.0, 1.98}};
    for (const Known& k : known) {
        const int i = findStar(k.name);
        TEST_ASSERT_TRUE_MESSAGE(i >= 0, k.name);
        double ra, dec;
        sky::toRaDec(sky::starDirJ2000(i), ra, dec);
        TEST_ASSERT_TRUE_MESSAGE(sepArcmin(ra, dec, k.raH * 15.0, k.decD) < 0.5, k.name);
        TEST_ASSERT_FLOAT_WITHIN(0.15f, k.mag, sky::starMag(i));
    }
    TEST_ASSERT_EQUAL(0, findStar("Sirius"));  // the brightest first
    for (int i = 1; i < sky::starCount(); ++i) TEST_ASSERT_TRUE(sky::starMag(i) >= sky::starMag(i - 1));
    TEST_ASSERT_EQUAL(sky::starCount(), sky::starsBrighterThan(99));
    const int n4 = sky::starsBrighterThan(4.0f);
    TEST_ASSERT_TRUE(n4 > 400 && n4 < 600);
    // Colours: Betelgeuse and Antares red, Rigel and Spica blue-white.
    TEST_ASSERT_TRUE(sky::starBV(findStar("Betelgeuse")) > 1.3f);
    TEST_ASSERT_TRUE(sky::starBV(findStar("Antares")) > 1.3f);
    TEST_ASSERT_TRUE(sky::starBV(findStar("Rigel")) < 0.1f);
    TEST_ASSERT_TRUE(sky::starBV(findStar("Spica")) < 0.0f);
    // The Sun-like and known: Capella yellowish, Vega white.
    TEST_ASSERT_FLOAT_WITHIN(0.15f, 0.0f, sky::starBV(findStar("Vega")));
    TEST_ASSERT_TRUE(sky::starMag(n4 - 1) <= 4.0f && sky::starMag(n4) > 4.0f);
}

void stars_to_frame_matches_one_by_one() {
    if (sky::starCount() == 0) TEST_IGNORE_MESSAGE("empty star table");
    const sky::Mat3f m = sky::j2000ToHorizon(2461373.25, kGlasgow);
    static sky::Vec3f out[16];
    sky::starsToFrame(m, 16, out);
    for (int i = 0; i < 16; ++i) {
        const sky::Vec3f a = m.apply(sky::starDirJ2000(i));
        TEST_ASSERT_FLOAT_WITHIN(1e-6f, a.x, out[i].x);
        TEST_ASSERT_FLOAT_WITHIN(1e-6f, a.z, out[i].z);
    }
}

void colours_and_sizes() {
    const uint32_t blue = sky::bvToRgb(-0.3f), white = sky::bvToRgb(0.3f), orange = sky::bvToRgb(1.6f);
    TEST_ASSERT_TRUE((blue & 0xff) > (blue >> 16));
    TEST_ASSERT_TRUE((orange >> 16) > (orange & 0xff) + 100);
    TEST_ASSERT_TRUE((white >> 16) > 230 && (white & 0xff) > 230);
    TEST_ASSERT_EQUAL_HEX16(0xffff, sky::rgb565(0xffffff));
    TEST_ASSERT_EQUAL_HEX16(0xf800, sky::rgb565(0xff0000));
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 5.0f, sky::starRadius(-1.5f));
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 0.7f, sky::starRadius(6.0f));
    TEST_ASSERT_TRUE(sky::starRadius(1.0f) > sky::starRadius(2.0f));
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f, sky::starLevel(-1.0f));
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 0.15f, sky::starLevel(6.0f));
}

// DESIGN.md 9: stars and constellations under 64 KB of flash.
void data_within_budget() {
    const size_t stars = sky::starDataBytes(), cons = sky::constellationDataBytes();
    char msg[128];
    std::snprintf(msg, sizeof msg, "%d stars, %u bytes; constellations %u bytes; total %u", sky::starCount(),
                  static_cast<unsigned>(stars), static_cast<unsigned>(cons), static_cast<unsigned>(stars + cons));
    TEST_MESSAGE(msg);
    TEST_ASSERT_TRUE(stars + cons < 64 * 1024);
    TEST_ASSERT_EQUAL(8, static_cast<int>(sizeof(sky::StarRecord)));
}

// --- The dome's drawing kernels (sky_kernels.h) ------------------------------------------------------
// Their projection (a polynomial in the altitude's sine) against domeProject's (an arctangent of
// the unit vector's own parts): within 0.03 px everywhere above the horizon, both ways round.
void dome_kernels_project_like_domeProject() {
    if (sky::starCount() == 0) TEST_IGNORE_MESSAGE("empty star table");
    float worst = 0;
    for (int k = 0; k < 6; ++k) {
        const sky::Dome d{380.0f + 40 * k, 392.0f - 10 * k, 296.0f - 30 * k, (k & 1) == 0};
        const astro::Observer o{-60.0 + 25 * k, 30.0 * k - 100, 0};
        const sky::Mat3f m = sky::j2000ToHorizon(2461373.25 + 0.37 * k, o);
        const sky::kernels::ProjParams p = sky::kernels::projParams(m, d);
        const int n = sky::starCount();
        static std::vector<sky::Vec3f> e;
        e.resize(n);
        sky::starsToFrame(m, n, e.data());
        const sky::StarRecord* s = sky::starTable();
        for (int i = 0; i < n; ++i) {
            float X, Y, up, x, y;
            sky::kernels::projectOne(p, s[i].x, s[i].y, s[i].z, X, Y, up);
            const bool ok = sky::domeProject(d, e[i], x, y);
            if (std::fabs(e[i].z) < 1e-4f) continue;  // on the horizon: either may say up
            TEST_ASSERT_EQUAL(ok, up >= 0);
            if (!ok) continue;
            worst = std::max(worst, std::max(std::fabs(X / 16 - x), std::fabs(Y / 16 - y)));
        }
    }
    char msg[64];
    std::snprintf(msg, sizeof msg, "worst %.4f px", worst);
    TEST_MESSAGE(msg);
    TEST_ASSERT_TRUE(worst < 0.03f);
}

// A segment: its two end pixels, one pixel a column (or row) between, the same either way round.
void dome_segments_are_whole_and_symmetric() {
    constexpr int W = 64, H = 48;
    static uint16_t a[W * H], b[W * H];
    sky::kernels::Target t;
    t.xStride = 1, t.yStride = W, t.x0 = 0, t.y0 = 0, t.x1 = W, t.y1 = H;
    uint32_t seed = 12345;
    auto rnd = [&]() { return seed = seed * 1664525u + 1013904223u, (int)(seed >> 8); };
    for (int k = 0; k < 400; ++k) {
        const sky::kernels::Segment s{(int16_t)(rnd() % (W * 16)), (int16_t)(rnd() % (H * 16)), (int16_t)(rnd() % (W * 16)),
                                      (int16_t)(rnd() % (H * 16))};
        const sky::kernels::Segment r{s.x1, s.y1, s.x0, s.y0};
        std::memset(a, 0, sizeof a), std::memset(b, 0, sizeof b);
        t.base = a;
        sky::kernels::drawSegmentsC(t, &s, 1, 1);
        t.base = b;
        sky::kernels::drawSegmentsC(t, &r, 1, 1);
        TEST_ASSERT_EQUAL_MEMORY(a, b, sizeof a);
        const int i0 = s.x0 >> 4, j0 = s.y0 >> 4, i1 = s.x1 >> 4, j1 = s.y1 >> 4;
        TEST_ASSERT_EQUAL(1, a[j0 * W + i0]);
        TEST_ASSERT_EQUAL(1, a[j1 * W + i1]);
        int count = 0;
        for (uint16_t v : a) count += v;
        const int along = std::max(std::abs(i1 - i0), std::abs(j1 - j0)) + 1;
        TEST_ASSERT_TRUE(count >= along - 1 && count <= along + 1);  // a corner pixel either side at most
    }
}

// The renderer: the same picture in the panel's page either way up and in a plain canvas, the
// same drawn whole or in slices; the square's corners, the disc and its rim where they should be.
void dome_renderer_draws_the_same_everywhere() {
    const sky::Dome d{380.0f, 392.0f, 296.0f, true};
    sky::DomeRenderer r(d, 80, 92, 600, 600);
    TEST_ASSERT_TRUE(r.ok());
    sky::DomeColours c;
    c.outside = 0x1111, c.sky = 0x0843, c.border = 0x4208, c.rings = 0x2945, c.lines = 0x2a4e;
    r.prepare(sky::j2000ToHorizon(2461373.25, kGlasgow), 5.2f, c);
    TEST_ASSERT_TRUE(r.starsShown() > 500 && r.segmentsShown() > 400);
    static std::vector<uint16_t> canvas, page3, page1, slices;
    canvas.assign(1280 * 720, 0xdead), page3.assign(1280 * 720, 0xdead), page1.assign(1280 * 720, 0xdead);
    slices.assign(1280 * 720, 0xdead);
    sky::kernels::Target t;
    t.x0 = 0, t.y0 = 0, t.x1 = 1280, t.y1 = 720;
    t.base = canvas.data(), t.xStride = 1, t.yStride = 1280;
    r.draw(t);
    t.base = page3.data() + 1279 * 720, t.xStride = -720, t.yStride = 1;
    r.draw(t);
    t.base = page1.data() + 719, t.xStride = 720, t.yStride = -1;
    r.draw(t);
    sky::kernels::Target s = t;
    s.base = slices.data() + 719;
    for (int x = 0; x < 1280; x += 97)
        for (int y = 0; y < 720; y += 131) {
            s.x0 = x, s.y0 = y, s.x1 = x + 97, s.y1 = y + 131;
            r.draw(s);
        }
    TEST_ASSERT_EQUAL_MEMORY(page1.data(), slices.data(), page1.size() * 2);
    int sky = 0;
    for (int y = 0; y < 720; ++y)
        for (int x = 0; x < 1280; ++x) {
            const uint16_t v = canvas[y * 1280 + x];
            TEST_ASSERT_EQUAL_HEX16(v, page3[(1279 - x) * 720 + y]);
            TEST_ASSERT_EQUAL_HEX16(v, page1[x * 720 + (719 - y)]);
            const bool inSquare = x >= 80 && x < 680 && y >= 92 && y < 692;
            if (!inSquare) TEST_ASSERT_EQUAL_HEX16(0xdead, v);
            sky += v == c.sky;
        }
    TEST_ASSERT_EQUAL_HEX16(c.outside, canvas[92 * 1280 + 80]);       // the square's corners
    TEST_ASSERT_EQUAL_HEX16(c.outside, canvas[691 * 1280 + 679]);
    TEST_ASSERT_EQUAL_HEX16(c.border, canvas[96 * 1280 + 380]);       // the rim, due north
    TEST_ASSERT_EQUAL_HEX16(c.outside, canvas[95 * 1280 + 380]);      // and just outside it
    TEST_ASSERT_EQUAL_HEX16(c.border, canvas[392 * 1280 + 84]);       // due east (on the left)
    // Most of the disc (pi 296^2 = 275,254 pixels) is sky; lines, rings and stars take the rest.
    TEST_ASSERT_TRUE(sky > 240000 && sky < 275254);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(precession_matches_meeus_21b);
    RUN_TEST(pole_altitude_is_the_latitude);
    RUN_TEST(vega_culminates_due_south);
    RUN_TEST(alt_az_round_trip);
    RUN_TEST(dome_orientation_east_on_the_left);
    RUN_TEST(dome_projection_is_equidistant_and_inverts);
    RUN_TEST(dome_angle_towards);
    RUN_TEST(planets_match_horizons);
    RUN_TEST(planet_magnitudes_match_horizons);
    RUN_TEST(venus_magnitude_is_sane);
    RUN_TEST(moon_from_glasgow_matches_horizons);
    RUN_TEST(sun_below_horizon_at_night);
    RUN_TEST(constellation_lines_are_valid);
    RUN_TEST(named_stars_at_their_j2000_positions);
    RUN_TEST(stars_to_frame_matches_one_by_one);
    RUN_TEST(colours_and_sizes);
    RUN_TEST(data_within_budget);
    RUN_TEST(dome_kernels_project_like_domeProject);
    RUN_TEST(dome_segments_are_whole_and_symmetric);
    RUN_TEST(dome_renderer_draws_the_same_everywhere);
    return UNITY_END();
}
