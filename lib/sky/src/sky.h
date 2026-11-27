// The real sky (docs/DESIGN.md 5.3, 5.4, 6.3, 7.2): stars, constellation lines, the planets,
// the Moon, and the sums that put them on the sky dome and behind the globe. Plain C++17 with
// no Arduino, M5 or ESP code, so it builds on the host (tools/render_sky.cpp, test/test_sky)
// as well as the Tab5.
//
// Precision: the things that move (planets, Moon, Sun, the frame for a moment) are worked out
// in double, once a frame or less; everything done per star or per line vertex is float (the
// ESP32-P4's FPU is single precision only). The pattern, per DESIGN.md 9:
//
//     const sky::Mat3f m = sky::j2000ToHorizon(jd, observer);   // once a frame (double inside)
//     sky::starsToFrame(m, n, enu);                              // n stars, 15 flops each
//     for (i...) if (sky::domeProject(dome, enu[i], x, y)) draw(x, y, sky::starRadius(...));
//
// Frames: "J2000" is the mean equator and equinox of J2000 (x to RA 0 Dec 0, y to RA 6h,
// z to the north celestial pole), the frame the catalogue data are in. "Of date" is lib/astro's
// mean equator of date (its Sun and Moon). "Horizon" is the observer's east, north, up.
// J2000 -> date is IAU 1976 precession (22 arcminutes by 2026: worth one matrix); nutation
// (under 20 arcseconds), aberration (20 arcseconds) and the stars' proper motions (Arcturus,
// the fastest bright one, about 1 arcminute since 2000) are left out, as is refraction.
#pragma once

#include <cstddef>
#include <cstdint>

#include "astro.h"

namespace sky {

struct Vec3f {
    float x = 0, y = 0, z = 0;
};
inline float dot(Vec3f a, Vec3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// A rotation, row-major: apply() is m * v.
struct Mat3f {
    float m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    Vec3f apply(Vec3f v) const {
        return {m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z,
                m[6] * v.x + m[7] * v.y + m[8] * v.z};
    }
};

// --- Frames (double inside; call once a frame) ---------------------------------------------
// J2000 to the mean equator of date, IAU 1976 (Lieske) precession, row-major.
void precessionMatrix(double jd, double out[9]);
// J2000 to the observer's horizon (x east, y north, z up) at jd (UTC): precession, the Earth's
// turning (lib/astro's GMST) and the observer's geodetic latitude and longitude. About a dozen
// double sines and cosines (some 0.25 ms on the Tab5, estimated).
Mat3f j2000ToHorizon(double jd, const astro::Observer& o);
// The same from lib/astro's mean equator of date (its sunPosition, moonPosition).
Mat3f dateToHorizon(double jd, const astro::Observer& o);

Vec3f fromRaDec(double raDeg, double decDeg);     // a unit vector
void toRaDec(Vec3f v, double& raDeg, double& decDeg);
// Altitude and azimuth (from north, through east) of a horizon-frame unit vector, and back.
void altAz(Vec3f enu, float& altDeg, float& azDeg);
Vec3f fromAltAz(float altDeg, float azDeg);

// --- The sky dome (DESIGN.md 7.2) -------------------------------------------------------------
// Azimuthal equidistant: the zenith at (cx, cy), the horizon a circle of `radius`, north up,
// east on the LEFT (the sky seen looking up) unless eastLeft is false (map-style).
struct Dome {
    float cx = 360, cy = 360, radius = 340;
    bool eastLeft = true;
};
// The screen position of a horizon-frame unit vector. False below the horizon (x and y are
// still written: outside the circle). Float only: a square root, a division and a polynomial
// arctangent (no acos), about 40 flops.
bool domeProject(const Dome& d, Vec3f enu, float& x, float& y);
// The direction under a screen position (for touch); its altitude is negative outside.
Vec3f domeUnproject(const Dome& d, float x, float y);
// The screen angle (radians, atan2(dy, dx) in screen pixels, y down) of the way from `from`
// towards `to` on the sky: e.g. which way the Moon's bright limb faces (to = the Sun).
float domeAngleTowards(const Dome& d, Vec3f from, Vec3f to);

// --- Stars ----------------------------------------------------------------------------------
// The compiled-in catalogue (stars.inc, written by tools/gen_stars.py): the SAO Star Catalog
// (public domain, docs/LICENSES.md "Sky") to V 6.0, 5,054 stars, brightest first, so the stars
// brighter than a magnitude are a prefix of the table. V is to 0.1 mag; B-V comes from the
// spectral type (a tint, not a measurement). Everything below also works on an empty table.
struct StarRecord {
    int16_t x, y, z;  // J2000 unit vector * 32767
    int8_t mag20;     // V magnitude * 20 (0.05 mag steps, -6.4 to 6.35)
    int8_t bv50;      // B-V * 50 (0.02 steps); kNoColour when unknown
};
constexpr int8_t kNoColour = -128;
constexpr float kUnitScale = 1.0f / 32767.0f;

int starCount();
const StarRecord* starTable();
int starsBrighterThan(float mag);   // how many of the table's first stars are
float starMag(int i);
float starBV(int i);                // 0.6 (a G star: near white) when unknown
Vec3f starDirJ2000(int i);
const char* starName(int i);        // the IAU (WGSN) proper name, or nullptr
int namedStarCount();               // the named stars, brightest first
int namedStarIndex(int k);

// Stars [0, n) turned into a frame (e.g. j2000ToHorizon's) as float unit vectors: one
// matrix-vector product each, the int16 scale folded into the matrix.
void starsToFrame(const Mat3f& m, int n, Vec3f* out);

// The stars expanded once into RAM, for a renderer that keeps its own copy (the globe's
// backdrop). out must hold n.
struct StarF {
    float x, y, z;     // J2000 unit vector
    float mag;
    uint16_t rgb565;   // starColor565
};
void starsEquatorial(StarF* out, int n);

// A star's colour from its B-V index: blue-white (B-V -0.3) through white (0.3) to orange
// (1.6 and redder), a hand-made ramp, somewhat more saturated than the real thing so the
// colours read on a small screen. 0xRRGGBB.
uint32_t bvToRgb(float bv);
uint16_t rgb565(uint32_t rgb);       // 5-6-5, not byte-swapped
uint16_t starColor565(int i);
// A draw radius in pixels: maxPx for magnitude -1.5, minPx at limitMag, between them in
// proportion to the square root of the brightness ratio (so a disc's area follows flux^0.5,
// a common chart convention).
float starRadius(float mag, float limitMag = 6.0f, float minPx = 0.7f, float maxPx = 5.0f);
// 0..1 brightness for a one-pixel blend (the globe's stars): 1 at magnitude 0 or brighter,
// falling to 0.15 at limitMag.
float starLevel(float mag, float limitMag = 6.0f);

// --- Constellations ---------------------------------------------------------------------------
// d3-celestial's lines (BSD 3-Clause, docs/LICENSES.md), as segments between vertices that are
// the line stars' own J2000 positions; and the IAU names and abbreviations. Serpens is two
// entries (Caput, Cauda), so constellationCount() is 89.
int constellationCount();
const char* constellationAbbr(int c);    // "Ori"
const char* constellationName(int c);    // "Orion"
int constellationRank(int c);            // 1 well known .. 3 obscure (d3-celestial's)
Vec3f constellationLabelJ2000(int c);    // where its name goes
void constellationSegments(int c, int& first, int& count);
int lineVertexCount();
Vec3f lineVertexJ2000(int v);
int lineSegmentCount();
void lineSegment(int s, int& a, int& b);   // indices into the vertices
// All the vertices turned into a frame, as starsToFrame.
void lineVerticesToFrame(const Mat3f& m, Vec3f* out);

// --- Planets ------------------------------------------------------------------------------------
// E.M. Standish's Keplerian elements (JPL, "Approximate Positions of the Major Planets"), with
// periodic corrections fitted to JPL Horizons for 1900-2100 (planet_terms.inc, from
// lib/sky/fit/fit_planets.py): within an arcminute of Horizons over 1900-2100 (worst: Jupiter
// 0.9'); outside those years Standish's 3000 BC - 3000 AD tables alone (several arcminutes).
// Geocentric with one light-time step, the Earth taken from the Earth-Moon barycentre less
// lib/astro's Moon; TT - UTC taken as 69.2 s. Magnitudes: Mallama and Hilton (2018).
enum PlanetId { Mercury = 0, Venus, Mars, Jupiter, Saturn, kPlanetCount };

struct Planet {
    const char* name = "";
    double raDeg = 0, decDeg = 0;   // geocentric astrometric, J2000 equator
    Vec3f dir;                      // the same, a J2000 unit vector (rotate with the stars)
    double distanceAu = 0;          // from the Earth
    double sunDistanceAu = 0;
    double phaseDeg = 0;            // the Sun-planet-Earth angle
    double illuminated = 1;         // the fraction of the disc lit, (1 + cos phase) / 2
    double elongationDeg = 0;       // the angle from the Sun as seen from the Earth
    double mag = 0;                 // visual magnitude
    uint32_t rgb = 0xffffff;        // a colour to draw it in
};
// About 6 ms on the Tab5 (estimated: some 270 double sines and cosines at the P4's measured
// 20 us each): once a second, or once a simulated minute, not every frame.
void planets(double jd, Planet out[kPlanetCount]);
// Heliocentric J2000 equatorial position (AU) at a TDB Julian date, for tests.
astro::Vec3 heliocentric(int planet, double jdTdb);   // planet: PlanetId, or -1 for the EM barycentre

// --- Sun and Moon -----------------------------------------------------------------------------
struct MoonView {
    Vec3f enu;              // topocentric direction (parallax included: up to a degree)
    float altDeg = 0, azDeg = 0;
    float illuminated = 0;  // 0 new .. 1 full
    bool waxing = true;
    float distanceKm = 0;
    Vec3f sunEnu;           // the Sun's direction, for the bright limb (domeAngleTowards)
};
// lib/astro's low-precision Moon (about 0.3 degrees). About 1 ms on the Tab5 (estimated,
// double): once a second or simulated minute, as planets().
MoonView moonView(double jd, const astro::Observer& o);
Vec3f sunHorizon(double jd, const astro::Observer& o);

// --- Budget ---------------------------------------------------------------------------------
// The flash the compiled-in tables take: stars and their names, constellation vertices,
// segments and records with their strings (DESIGN.md 9: under 64 KB with the constellations).
size_t starDataBytes();
size_t constellationDataBytes();

}  // namespace sky
