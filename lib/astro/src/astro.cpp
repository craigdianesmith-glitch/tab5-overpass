#include "astro.h"

#include <algorithm>

namespace astro {

double gmst(double jd) {
    const double t = (jd - 2451545.0) / 36525.0;
    // Seconds of time; 876600 h * 3600 s + 8640184.812866 s per Julian century.
    double s = -6.2e-6 * t * t * t + 0.093104 * t * t + (876600.0 * 3600.0 + 8640184.812866) * t +
               67310.54841;
    double g = std::fmod(s * kDeg / 240.0, kTwoPi);  // 240 s of time per degree
    return g < 0 ? g + kTwoPi : g;
}

Vec3 observerEcef(const Observer& o) {
    const double lat = o.latDeg * kDeg, lon = o.lonDeg * kDeg;
    const double e2 = kWgs84F * (2.0 - kWgs84F);
    const double sl = std::sin(lat), cl = std::cos(lat);
    const double n = kEarthRadiusKm / std::sqrt(1.0 - e2 * sl * sl);
    const double h = o.altM / 1000.0;
    return {(n + h) * cl * std::cos(lon), (n + h) * cl * std::sin(lon), (n * (1.0 - e2) + h) * sl};
}

Vec3 temeToEcef(Vec3 r, double jd) {
    const double g = gmst(jd), c = std::cos(g), s = std::sin(g);
    return {c * r.x + s * r.y, -s * r.x + c * r.y, r.z};
}

Vec3 ecefToTeme(Vec3 r, double jd) {
    const double g = gmst(jd), c = std::cos(g), s = std::sin(g);
    return {c * r.x - s * r.y, s * r.x + c * r.y, r.z};
}

Look look(const Observer& o, double jd, Vec3 rTeme, Vec3 vTeme) {
    const Vec3 r = temeToEcef(rTeme, jd);
    // The velocity seen on the rotating Earth: rotated, less the Earth's turning (w x r).
    Vec3 v = temeToEcef(vTeme, jd);
    v = {v.x + kEarthRotation * r.y, v.y - kEarthRotation * r.x, v.z};
    const Vec3 d = r - observerEcef(o);
    const double lat = o.latDeg * kDeg, lon = o.lonDeg * kDeg;
    const double sl = std::sin(lat), cl = std::cos(lat), sn = std::sin(lon), cn = std::cos(lon);
    const double east = -sn * d.x + cn * d.y;
    const double north = -sl * cn * d.x - sl * sn * d.y + cl * d.z;
    const double up = cl * cn * d.x + cl * sn * d.y + sl * d.z;
    Look l;
    l.rangeKm = norm(d);
    l.elDeg = std::asin(up / l.rangeKm) / kDeg;
    double az = std::atan2(east, north) / kDeg;
    l.azDeg = az < 0 ? az + 360.0 : az;
    l.rangeRateKmS = dot(d, v) / l.rangeKm;
    return l;
}

Vec3 sunPosition(double jd) {
    const double t = (jd - 2451545.0) / 36525.0;
    const double meanLon = 280.460 + 36000.771 * t;
    const double m = (357.5291092 + 35999.05034 * t) * kDeg;
    const double lon = (meanLon + 1.914666471 * std::sin(m) + 0.019994643 * std::sin(2 * m)) * kDeg;
    const double rAu = 1.000140612 - 0.016708617 * std::cos(m) - 0.000139589 * std::cos(2 * m);
    const double eps = (23.439291 - 0.0130042 * t) * kDeg;
    const double r = rAu * kAuKm;
    return {r * std::cos(lon), r * std::cos(eps) * std::sin(lon), r * std::sin(eps) * std::sin(lon)};
}

double sunElevationDeg(const Observer& o, double jd) { return look(o, jd, sunPosition(jd)).elDeg; }

bool sunlit(Vec3 r, Vec3 sun) {
    const Vec3 s = sun * (1.0 / norm(sun));
    const double along = dot(r, s);
    if (along > 0) return true;  // on the Sun's side of the Earth
    return norm(r - s * along) > kEarthRadiusKm;
}

double phaseAngle(const Observer& o, double jd, Vec3 rTeme, Vec3 sun) {
    const Vec3 toSun = sun - rTeme;
    const Vec3 toObserver = ecefToTeme(observerEcef(o), jd) - rTeme;
    double c = dot(toSun, toObserver) / (norm(toSun) * norm(toObserver));
    c = c > 1 ? 1 : (c < -1 ? -1 : c);
    return std::acos(c);
}

double magnitude(double stdMag, double rangeKm, double phase) {
    if (std::isnan(stdMag)) return NAN;
    // A diffuse sphere's brightness against phase, F(phi) = (sin phi + (pi - phi) cos phi) / pi,
    // taken relative to its value at the standard magnitude's own 90 degrees (1 / pi), and the
    // inverse square of the range against the standard 1,000 km. (DESIGN.md 6.5's formula,
    // -15.75 + 2.5 log10(range^2 / F), comes out 0.49 too faint at that reference point:
    // docs/DECISIONS.md.)
    const double f = std::sin(phase) + (kPi - phase) * std::cos(phase);  // pi * F(phi)
    if (f <= 1e-9) return NAN;  // the unlit side, all but invisible
    return stdMag + 5.0 * std::log10(rangeKm / 1000.0) - 2.5 * std::log10(f);
}

Vec3 moonPosition(double jd) {
    const double t = (jd - 2451545.0) / 36525.0;
    auto sd = [](double deg) { return std::sin(deg * kDeg); };
    auto cd = [](double deg) { return std::cos(deg * kDeg); };
    const double lambda = 218.32 + 481267.881 * t + 6.29 * sd(134.9 + 477198.85 * t) - 1.27 * sd(259.2 - 413335.38 * t) +
                          0.66 * sd(235.7 + 890534.23 * t) + 0.21 * sd(269.9 + 954397.70 * t) -
                          0.19 * sd(357.5 + 35999.05 * t) - 0.11 * sd(186.6 + 966404.05 * t);
    const double beta = 5.13 * sd(93.3 + 483202.03 * t) + 0.28 * sd(228.2 + 960400.87 * t) -
                        0.28 * sd(318.3 + 6003.18 * t) - 0.17 * sd(217.6 - 407332.20 * t);
    const double parallax = 0.9508 + 0.0518 * cd(134.9 + 477198.85 * t) + 0.0095 * cd(259.2 - 413335.38 * t) +
                            0.0078 * cd(235.7 + 890534.23 * t) + 0.0028 * cd(269.9 + 954397.70 * t);
    const double r = kEarthRadiusKm / std::sin(parallax * kDeg);
    const double eps = (23.439291 - 0.0130042 * t) * kDeg;
    const double l = lambda * kDeg, b = beta * kDeg;
    const double x = std::cos(b) * std::cos(l), y = std::cos(b) * std::sin(l), z = std::sin(b);
    return {r * x, r * (std::cos(eps) * y - std::sin(eps) * z), r * (std::sin(eps) * y + std::cos(eps) * z)};
}

double moonIlluminated(double jd) {
    const Vec3 m = moonPosition(jd), sun = sunPosition(jd);
    // The phase angle at the Moon, between the Sun and the Earth.
    const Vec3 toSun = sun - m, toEarth = m * -1.0;
    double c = dot(toSun, toEarth) / (norm(toSun) * norm(toEarth));
    c = c > 1 ? 1 : (c < -1 ? -1 : c);
    return 0.5 * (1.0 + c);
}

double bortleLimit(int bortle) {
    static const double limit[9] = {7.6, 7.1, 6.6, 6.1, 5.6, 5.1, 4.6, 4.1, 4.0};
    if (bortle < 1) bortle = 1;
    if (bortle > 9) bortle = 9;
    return limit[bortle - 1];
}

double skyLimit(int bortle, double sunElDeg, double moonElDeg, double moonLit) {
    double limit = bortleLimit(bortle);
    // Twilight: with the Sun 6 degrees down only first-magnitude stars show, by 12 most of the
    // bright constellations (about 5), from 18 the sky is as dark as it gets. Linear between.
    if (sunElDeg > -18.0) {
        const double twilight = sunElDeg >= -6.0 ? 1.0 : sunElDeg >= -12.0 ? 1.0 + (-6.0 - sunElDeg) * (4.0 / 6.0)
                                                                         : 5.0 + (-12.0 - sunElDeg) * (2.6 / 6.0);
        limit = std::min(limit, twilight);
    }
    // The Moon: a full Moon high up takes about 1.5 magnitudes off a dark sky, hardly any off a
    // city's (whose limit is set by its own lights); scaled by its phase and its height.
    if (moonElDeg > 0 && moonLit > 0) {
        const double darkness = std::min(1.0, std::max(0.0, (bortleLimit(bortle) - 4.0) / 3.6));
        limit -= 1.5 * moonLit * std::sin(moonElDeg * kDeg) * darkness;
    }
    return limit;
}

double extinction(double elDeg) {
    if (elDeg < 0.5) elDeg = 0.5;
    const double airmass = 1.0 / (std::sin(elDeg * kDeg) + 0.50572 * std::pow(elDeg + 6.07995, -1.6364));
    return 0.25 * (airmass - 1.0);
}

}  // namespace astro
