// Overpass's astronomy (docs/DESIGN.md section 6): time, frames, the Sun, visibility and
// brightness. Plain C++ and double precision throughout, with no Arduino or M5 code, so it
// builds and is tested on the host as well as the Tab5.
#pragma once

#include <cmath>
#include <cstdint>

namespace astro {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kDeg = kPi / 180.0;
constexpr double kSecondsPerDay = 86400.0;
constexpr double kJdUnixEpoch = 2440587.5;    // 1970-01-01T00:00:00Z
constexpr double kEarthRadiusKm = 6378.137;   // WGS-84 equatorial radius
constexpr double kWgs84F = 1.0 / 298.257223563;
constexpr double kEarthRotation = 7.292115146706979e-5;  // rad/s
constexpr double kAuKm = 149597870.7;

struct Vec3 {
    double x = 0, y = 0, z = 0;
};
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
inline double dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double norm(Vec3 a) { return std::sqrt(dot(a, a)); }

// --- Time (UTC Julian Date; UT1 is taken as UTC, a second at most) -----------------------
inline double jdFromUnix(double unixSeconds) { return kJdUnixEpoch + unixSeconds / kSecondsPerDay; }
inline double unixFromJd(double jd) { return (jd - kJdUnixEpoch) * kSecondsPerDay; }

// Greenwich mean sidereal time in radians, IAU 1982 (Vallado's gstime, the one SGP4's TEME
// frame is defined against).
double gmst(double jd);

// --- Frames -----------------------------------------------------------------------------
struct Observer {
    double latDeg = 0, lonDeg = 0, altM = 0;  // geodetic, WGS-84; east longitude positive
};

// The observer's position on the rotating Earth (ECEF), km.
Vec3 observerEcef(const Observer& o);

// TEME (SGP4's frame) to ECEF: a rotation by GMST about the pole; polar motion ignored.
Vec3 temeToEcef(Vec3 r, double jd);
Vec3 ecefToTeme(Vec3 r, double jd);

struct Look {
    double azDeg = 0;       // from true north, clockwise
    double elDeg = 0;
    double rangeKm = 0;
    double rangeRateKmS = 0;  // positive when moving away
};

// Where a body at TEME position r (velocity v, km/s) is in the observer's sky.
Look look(const Observer& o, double jd, Vec3 rTeme, Vec3 vTeme = {});

// --- Sun ----------------------------------------------------------------------------------
// The Sun's position in the mean equator-of-date frame (close enough to TEME for shadows
// and twilight), km; the Astronomical Almanac's low-precision formula, about 0.01 degree.
Vec3 sunPosition(double jd);
double sunElevationDeg(const Observer& o, double jd);

// --- Visibility ---------------------------------------------------------------------------
// Whether a satellite at TEME position r is in sunlight (a cylindrical Earth shadow).
bool sunlit(Vec3 rTeme, Vec3 sun);

// The phase angle at the satellite between the Sun and the observer, radians.
double phaseAngle(const Observer& o, double jd, Vec3 rTeme, Vec3 sun);

// Estimated visual magnitude from the standard magnitude (at 1,000 km, half lit), the range
// and the phase angle (a diffuse sphere). NAN when the standard magnitude is unknown (NAN).
double magnitude(double stdMag, double rangeKm, double phase);

// --- Moon -----------------------------------------------------------------------------------
// The Moon's position (mean equator of date, km): the Astronomical Almanac's low-precision
// series, about 0.3 degrees and 0.2% in distance.
Vec3 moonPosition(double jd);
// The fraction of its disc lit, 0 (new) to 1 (full).
double moonIlluminated(double jd);

// --- What the eye can see (DESIGN.md 6.5a) ----------------------------------------------------
// The naked-eye limiting magnitude at the zenith for a sky of Bortle class 1 to 9 (John
// Bortle's scale, 2001: the faint end of each class's range).
double bortleLimit(int bortle);
// The zenith limit there and then: the class's, made brighter by twilight (the Sun less than
// 18 degrees down) and by the Moon (its phase and height, more so the darker the sky).
double skyLimit(int bortle, double sunElDeg, double moonElDeg, double moonLit);
// How much fainter a star looks at an elevation than at the zenith: extinction of 0.25
// magnitudes per extra airmass (Kasten and Young's airmass).
double extinction(double elDeg);

}  // namespace astro
