// The real sky: see sky.h.
#include "sky.h"

#include <cmath>
#include <cstring>

namespace sky {

struct StarNameRecord {
    uint16_t index;  // into kStars
    const char* name;
};
struct ConstellationRecord {
    const char* abbr;
    const char* name;
    int16_t label[3];
    uint8_t rank;
    uint16_t first, count;
};

namespace {
// SKY_STARS_INC: a host tool may compile in a star table from elsewhere (a catalogue still
// under licence review, for a private render); the firmware always uses stars.inc.
#ifdef SKY_STARS_INC
#include SKY_STARS_INC
#else
#include "stars.inc"
#endif
#include "constellations.inc"
#include "planet_terms.inc"

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;
constexpr float kPiF = 3.14159265358979f;

void matMul(const double a[9], const double b[9], double out[9]) {
    double r[9];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
    for (int k = 0; k < 9; ++k) out[k] = r[k];
}

// Date -> observer's east-north-up: the Earth's turning, then the local axes.
void dateToEnu(double jd, const astro::Observer& o, double out[9]) {
    const double g = astro::gmst(jd), cg = std::cos(g), sg = std::sin(g);
    const double G[9] = {cg, sg, 0, -sg, cg, 0, 0, 0, 1};  // as astro::temeToEcef
    const double lat = o.latDeg * kDeg, lon = o.lonDeg * kDeg;
    const double sp = std::sin(lat), cp = std::cos(lat), sl = std::sin(lon), cl = std::cos(lon);
    const double A[9] = {-sl, cl, 0, -sp * cl, -sp * sl, cp, cp * cl, cp * sl, sp};
    matMul(A, G, out);
}

Mat3f toFloat(const double m[9]) {
    Mat3f f;
    for (int i = 0; i < 9; ++i) f.m[i] = static_cast<float>(m[i]);
    return f;
}

// Abramowitz and Stegun 4.4.49: atan on [0, 1], |error| <= 2e-8.
inline float atanUnit(float t) {
    const float t2 = t * t;
    return t * (0.9999993329f +
                t2 * (-0.3332985605f +
                      t2 * (0.1994653599f +
                            t2 * (-0.1390853351f +
                                  t2 * (0.0964200441f + t2 * (-0.0559098861f + t2 * (0.0218612288f + t2 * -0.0040540580f)))))));
}
// atan2(y, x) for y >= 0: [0, pi].
inline float atan2Upper(float y, float x) {
    const float ax = std::fabs(x);
    float a;
    if (y <= ax) {
        a = ax > 0 ? atanUnit(y / ax) : 0.0f;
    } else {
        a = 0.5f * kPiF - atanUnit(ax / y);
    }
    return x < 0 ? kPiF - a : a;
}
}  // namespace

// --- Frames ---------------------------------------------------------------------------------
void precessionMatrix(double jd, double P[9]) {
    const double t = (jd - 2451545.0) / 36525.0;
    const double as = kDeg / 3600.0;
    const double zeta = (2306.2181 * t + 0.30188 * t * t + 0.017998 * t * t * t) * as;
    const double z = (2306.2181 * t + 1.09468 * t * t + 0.018203 * t * t * t) * as;
    const double theta = (2004.3109 * t - 0.42665 * t * t - 0.041833 * t * t * t) * as;
    const double cz = std::cos(zeta), sz = std::sin(zeta), cZ = std::cos(z), sZ = std::sin(z);
    const double ct = std::cos(theta), st = std::sin(theta);
    P[0] = cz * cZ * ct - sz * sZ;
    P[1] = -sz * cZ * ct - cz * sZ;
    P[2] = -cZ * st;
    P[3] = cz * sZ * ct + sz * cZ;
    P[4] = -sz * sZ * ct + cz * cZ;
    P[5] = -sZ * st;
    P[6] = cz * st;
    P[7] = -sz * st;
    P[8] = ct;
}

Mat3f j2000ToHorizon(double jd, const astro::Observer& o) {
    double P[9], E[9];
    precessionMatrix(jd, P);
    dateToEnu(jd, o, E);
    matMul(E, P, E);
    return toFloat(E);
}

Mat3f dateToHorizon(double jd, const astro::Observer& o) {
    double E[9];
    dateToEnu(jd, o, E);
    return toFloat(E);
}

Vec3f fromRaDec(double raDeg, double decDeg) {
    const double ra = raDeg * kDeg, dec = decDeg * kDeg;
    return {static_cast<float>(std::cos(dec) * std::cos(ra)), static_cast<float>(std::cos(dec) * std::sin(ra)),
            static_cast<float>(std::sin(dec))};
}

void toRaDec(Vec3f v, double& raDeg, double& decDeg) {
    const double h = std::sqrt(static_cast<double>(v.x) * v.x + static_cast<double>(v.y) * v.y);
    raDeg = std::atan2(static_cast<double>(v.y), static_cast<double>(v.x)) / kDeg;
    if (raDeg < 0) raDeg += 360.0;
    decDeg = std::atan2(static_cast<double>(v.z), h) / kDeg;
}

void altAz(Vec3f enu, float& altDeg, float& azDeg) {
    const float h = std::sqrt(enu.x * enu.x + enu.y * enu.y);
    altDeg = std::atan2(enu.z, h) * (180.0f / kPiF);
    azDeg = std::atan2(enu.x, enu.y) * (180.0f / kPiF);
    if (azDeg < 0) azDeg += 360.0f;
}

Vec3f fromAltAz(float altDeg, float azDeg) {
    const float a = altDeg * (kPiF / 180.0f), z = azDeg * (kPiF / 180.0f);
    const float c = std::cos(a);
    return {c * std::sin(z), c * std::cos(z), std::sin(a)};
}

// --- The dome -----------------------------------------------------------------------------
bool domeProject(const Dome& d, Vec3f v, float& x, float& y) {
    const float h2 = v.x * v.x + v.y * v.y;
    if (h2 < 1e-12f) {  // the zenith (or the nadir)
        x = d.cx;
        y = v.z >= 0 ? d.cy : d.cy - 2 * d.radius;
        return v.z >= 0;
    }
    const float h = std::sqrt(h2);
    const float zenithAngle = atan2Upper(h, v.z);              // 0 .. pi
    const float k = d.radius * zenithAngle * (2.0f / kPiF) / h;  // pixels per unit of (e, n)
    x = d.eastLeft ? d.cx - k * v.x : d.cx + k * v.x;
    y = d.cy - k * v.y;
    return v.z >= 0;
}

Vec3f domeUnproject(const Dome& d, float x, float y) {
    float e = (x - d.cx) / d.radius, n = (d.cy - y) / d.radius;
    if (d.eastLeft) e = -e;
    const float r = std::sqrt(e * e + n * n);
    const float za = r * (kPiF / 2);  // zenith angle
    if (r < 1e-9f) return {0, 0, 1};
    const float s = std::sin(za) / r;
    return {e * s, n * s, std::cos(za)};
}

float domeAngleTowards(const Dome& d, Vec3f from, Vec3f to) {
    const float k = dot(to, from);
    Vec3f t = {to.x - k * from.x, to.y - k * from.y, to.z - k * from.z};
    const float l = std::sqrt(dot(t, t));
    if (l < 1e-9f) return 0;
    const float e = 0.01f / l;
    Vec3f p = {from.x + t.x * e, from.y + t.y * e, from.z + t.z * e};
    float x0, y0, x1, y1;
    domeProject(d, from, x0, y0);
    domeProject(d, p, x1, y1);
    return std::atan2(y1 - y0, x1 - x0);
}

// --- Stars ------------------------------------------------------------------------------------
int starCount() { return kStarCount; }
const StarRecord* starTable() { return kStars; }

int starsBrighterThan(float mag) {
    // Brightest first: binary search for the first star fainter than mag.
    const int lim = static_cast<int>(std::floor(mag * 20.0f + 1e-4f));
    int lo = 0, hi = kStarCount;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (kStars[mid].mag20 <= lim) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

float starMag(int i) { return kStars[i].mag20 * 0.05f; }
float starBV(int i) { return kStars[i].bv50 == kNoColour ? 0.6f : kStars[i].bv50 * 0.02f; }
Vec3f starDirJ2000(int i) {
    const StarRecord& s = kStars[i];
    return {s.x * kUnitScale, s.y * kUnitScale, s.z * kUnitScale};
}

const char* starName(int i) {
    for (int k = 0; k < kStarNameCount; ++k)
        if (kStarNames[k].index == i) return kStarNames[k].name;
    return nullptr;
}
int namedStarCount() { return kStarNameCount; }
int namedStarIndex(int k) { return kStarNames[k].index; }

void starsToFrame(const Mat3f& mat, int n, Vec3f* out) {
    float m[9];
    for (int i = 0; i < 9; ++i) m[i] = mat.m[i] * kUnitScale;
    const StarRecord* s = kStars;
    for (int i = 0; i < n; ++i, ++s) {
        const float x = s->x, y = s->y, z = s->z;
        out[i] = {m[0] * x + m[1] * y + m[2] * z, m[3] * x + m[4] * y + m[5] * z, m[6] * x + m[7] * y + m[8] * z};
    }
}

void starsEquatorial(StarF* out, int n) {
    for (int i = 0; i < n; ++i) {
        const Vec3f d = starDirJ2000(i);
        out[i] = {d.x, d.y, d.z, starMag(i), starColor565(i)};
    }
}

uint32_t bvToRgb(float bv) {
    // B-V, then the colour: hot blue-white, white near F0, then yellow-white, orange.
    static const float kBv[] = {-0.40f, -0.20f, 0.00f, 0.30f, 0.60f, 0.90f, 1.20f, 1.60f, 2.00f};
    static const uint8_t kRgb[][3] = {{150, 175, 255}, {170, 191, 255}, {204, 216, 255}, {244, 244, 255}, {255, 242, 224},
                                      {255, 222, 180}, {255, 200, 140}, {255, 176, 104}, {255, 156, 84}};
    constexpr int n = sizeof(kBv) / sizeof(kBv[0]);
    if (!(bv > kBv[0])) bv = kBv[0];
    if (bv > kBv[n - 1]) bv = kBv[n - 1];
    int i = 0;
    while (i < n - 2 && bv > kBv[i + 1]) ++i;
    const float t = (bv - kBv[i]) / (kBv[i + 1] - kBv[i]);
    uint32_t rgb = 0;
    for (int c = 0; c < 3; ++c) {
        const float v = kRgb[i][c] + t * (kRgb[i + 1][c] - kRgb[i][c]);
        rgb = (rgb << 8) | static_cast<uint32_t>(v + 0.5f);
    }
    return rgb;
}

uint16_t rgb565(uint32_t rgb) {
    return static_cast<uint16_t>(((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x07e0) | ((rgb >> 3) & 0x001f));
}

uint16_t starColor565(int i) { return rgb565(bvToRgb(starBV(i))); }

float starRadius(float mag, float limitMag, float minPx, float maxPx) {
    // sqrt of the flux ratio to the limit, mapped so -1.5 gives maxPx.
    const float span = std::pow(10.0f, 0.2f * (limitMag + 1.5f)) - 1.0f;
    float f = (std::pow(10.0f, 0.2f * (limitMag - mag)) - 1.0f) / span;
    f = f < 0 ? 0 : (f > 1 ? 1 : f);
    return minPx + (maxPx - minPx) * f;
}

float starLevel(float mag, float limitMag) {
    float t = (limitMag - mag) / limitMag;
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    return 0.15f + 0.85f * t * t;
}

// --- Constellations -----------------------------------------------------------------------------
int constellationCount() { return kConstellationCount; }
const char* constellationAbbr(int c) { return kConstellation[c].abbr; }
const char* constellationName(int c) { return kConstellation[c].name; }
int constellationRank(int c) { return kConstellation[c].rank; }
Vec3f constellationLabelJ2000(int c) {
    const int16_t* l = kConstellation[c].label;
    return {l[0] * kUnitScale, l[1] * kUnitScale, l[2] * kUnitScale};
}
void constellationSegments(int c, int& first, int& count) {
    first = kConstellation[c].first;
    count = kConstellation[c].count;
}
int lineVertexCount() { return kLineVertexCount; }
Vec3f lineVertexJ2000(int v) {
    return {kLineVertex[v][0] * kUnitScale, kLineVertex[v][1] * kUnitScale, kLineVertex[v][2] * kUnitScale};
}
int lineSegmentCount() { return kLineSegmentCount; }
void lineSegment(int s, int& a, int& b) {
    a = kLineSegment[s][0];
    b = kLineSegment[s][1];
}
void lineVerticesToFrame(const Mat3f& mat, Vec3f* out) {
    float m[9];
    for (int i = 0; i < 9; ++i) m[i] = mat.m[i] * kUnitScale;
    for (int i = 0; i < kLineVertexCount; ++i) {
        const float x = kLineVertex[i][0], y = kLineVertex[i][1], z = kLineVertex[i][2];
        out[i] = {m[0] * x + m[1] * y + m[2] * z, m[3] * x + m[4] * y + m[5] * z, m[6] * x + m[7] * y + m[8] * z};
    }
}

// --- Planets ----------------------------------------------------------------------------------
namespace {
// E.M. Standish, "Keplerian Elements for Approximate Positions of the Major Planets" (JPL Solar
// System Dynamics, ssd.jpl.nasa.gov/planets/approx_pos.html). Per body: a (au), e, I, L,
// long. of perihelion, long. of node (degrees), each followed by its rate per Julian century;
// mean ecliptic and equinox of J2000. Order: Mercury, Venus, EM barycentre, Mars, Jupiter, Saturn.
struct Elements {
    double v[6], rate[6];
};
const Elements kTable1[6] = {  // 1800 AD - 2050 AD
    {{0.38709927, 0.20563593, 7.00497902, 252.25032350, 77.45779628, 48.33076593},
     {0.00000037, 0.00001906, -0.00594749, 149472.67411175, 0.16047689, -0.12534081}},
    {{0.72333566, 0.00677672, 3.39467605, 181.97909950, 131.60246718, 76.67984255},
     {0.00000390, -0.00004107, -0.00078890, 58517.81538729, 0.00268329, -0.27769418}},
    {{1.00000261, 0.01671123, -0.00001531, 100.46457166, 102.93768193, 0.0},
     {0.00000562, -0.00004392, -0.01294668, 35999.37244981, 0.32327364, 0.0}},
    {{1.52371034, 0.09339410, 1.84969142, -4.55343205, -23.94362959, 49.55953891},
     {0.00001847, 0.00007882, -0.00813131, 19140.30268499, 0.44441088, -0.29257343}},
    {{5.20288700, 0.04838624, 1.30439695, 34.39644051, 14.72847983, 100.47390909},
     {-0.00011607, -0.00013253, -0.00183714, 3034.74612775, 0.21252668, 0.20469106}},
    {{9.53667594, 0.05386179, 2.48599187, 49.95424423, 92.59887831, 113.66242448},
     {-0.00125060, -0.00050991, 0.00193609, 1222.49362201, -0.41897216, -0.28867794}},
};
const Elements kTable2[6] = {  // 3000 BC - 3000 AD (Table 2a)
    {{0.38709843, 0.20563661, 7.00559432, 252.25166724, 77.45771895, 48.33961819},
     {0.00000000, 0.00002123, -0.00590158, 149472.67486623, 0.15940013, -0.12214182}},
    {{0.72332102, 0.00676399, 3.39777545, 181.97970850, 131.76755713, 76.67261496},
     {-0.00000026, -0.00005107, 0.00043494, 58517.81560260, 0.05679648, -0.27274174}},
    {{1.00000018, 0.01673163, -0.00054346, 100.46691572, 102.93005885, -5.11260389},
     {-0.00000003, -0.00003661, -0.01337178, 35999.37306329, 0.31795260, -0.24123856}},
    {{1.52371243, 0.09336511, 1.85181869, -4.56813164, -23.91744784, 49.71320984},
     {0.00000097, 0.00009149, -0.00724757, 19140.29934243, 0.45223625, -0.26852431}},
    {{5.20248019, 0.04853590, 1.29861416, 34.33479152, 14.27495244, 100.29282654},
     {-0.00002864, 0.00018026, -0.00322699, 3034.90371757, 0.18199196, 0.13024619}},
    {{9.54149883, 0.05550825, 2.49424102, 50.07571329, 92.86136063, 113.63998702},
     {-0.00003065, -0.00032044, 0.00451969, 1222.11494724, 0.54179478, -0.25015002}},
};
// Table 2b: extra terms b T^2 + c cos(f T) + s sin(f T) in M, Jupiter and Saturn.
const double kTable2b[2][4] = {{-0.00012452, 0.06064060, -0.35635438, 38.35125000},
                               {0.00025899, -0.13434469, 0.87320147, 38.35125000}};

constexpr double kObliquityJ2000 = 23.43928 * kDeg;
constexpr double kLightDayAu = 173.1446327;      // the speed of light, au per day
constexpr double kEarthMoonMassRatio = 81.30056;
constexpr double kDeltaTDays = 69.2 / 86400.0;   // TT - UTC, the 2020s' value (a constant)

// Body index into the tables: Mercury 0, Venus 1, EMB 2, Mars 3, Jupiter 4, Saturn 5.
// 1900-2100: Table 1 (fitted over 1800-2050, here run on to 2100) and the fitted corrections in
// planet_terms.inc (lib/sky/fit/fit_planets.py); outside, Standish's Tables 2a/2b as they are.
constexpr double kFitStart = -1.0, kFitEnd = 1.0;  // Julian centuries from J2000

double meanAnomaly(int body, double T) {
    const Elements& el = kTable1[body];
    return ((el.v[3] + el.rate[3] * T) - (el.v[4] + el.rate[4] * T)) * kDeg;
}

// Wrapped to [-pi, pi] in double, then float trigonometry: the terms are at most a few
// thousand arcseconds (or micro-AU), so float's 1e-7 is far below what matters.
inline float wrapPi(double a) {
    a = std::fmod(a, 2.0 * kPi);
    if (a > kPi) a -= 2.0 * kPi;
    if (a < -kPi) a += 2.0 * kPi;
    return static_cast<float>(a);
}

void applyFit(int body, double T, double& x, double& y, double& z) {
    const PlanetFit& f = kPlanetFit[body];
    double M[6];
    for (int b = 0; b < 6; ++b) M[b] = meanAnomaly(b, T);
    double d[3];
    for (int c = 0; c < 3; ++c) d[c] = f.poly[c][0] + T * (f.poly[c][1] + T * f.poly[c][2]);
    for (int k = f.first; k < f.first + f.count; ++k) {
        const PlanetTerm& t = kPlanetTerms[k];
        const float a = wrapPi(t.i * M[body] + t.j * M[t.q]);
        d[t.component] += t.s * std::sin(a) + t.c * std::cos(a);
    }
    const double r = std::sqrt(x * x + y * y + z * z);
    const double lon = std::atan2(y, x) + d[0] * (kDeg / 3600.0);
    const double lat = std::asin(z / r) + d[1] * (kDeg / 3600.0);
    const double rr = r + d[2] * 1e-6;
    x = rr * std::cos(lat) * std::cos(lon);
    y = rr * std::cos(lat) * std::sin(lon);
    z = rr * std::sin(lat);
}

astro::Vec3 heliocentricBody(int body, double jdTdb) {
    const double T = (jdTdb - 2451545.0) / 36525.0;
    const bool fitted = T >= kFitStart && T <= kFitEnd;
    const bool t1 = fitted || (T >= -2.0 && T <= 0.5);  // Table 1: 1800 - 2050
    const Elements& el = t1 ? kTable1[body] : kTable2[body];
    double x[6];
    for (int k = 0; k < 6; ++k) x[k] = el.v[k] + el.rate[k] * T;
    const double a = x[0], e = x[1], I = x[2] * kDeg, L = x[3], peri = x[4], node = x[5];
    double M = L - peri;
    if (!t1 && body >= 4) {
        const double* b = kTable2b[body - 4];
        M += b[0] * T * T + b[1] * std::cos(b[3] * T * kDeg) + b[2] * std::sin(b[3] * T * kDeg);
    }
    const double w = (peri - node) * kDeg, W = node * kDeg;
    M = std::fmod(M, 360.0);
    if (M > 180) M -= 360;
    if (M < -180) M += 360;
    M *= kDeg;
    double E = M + e * std::sin(M);
    for (int it = 0; it < 12; ++it) {
        const double dE = (M - (E - e * std::sin(E))) / (1.0 - e * std::cos(E));
        E += dE;
        if (std::fabs(dE) < 1e-12) break;
    }
    const double xp = a * (std::cos(E) - e), yp = a * std::sqrt(1.0 - e * e) * std::sin(E);
    const double cw = std::cos(w), sw = std::sin(w), cW = std::cos(W), sW = std::sin(W), cI = std::cos(I), sI = std::sin(I);
    double xe = (cw * cW - sw * sW * cI) * xp + (-sw * cW - cw * sW * cI) * yp;
    double ye = (cw * sW + sw * cW * cI) * xp + (-sw * sW + cw * cW * cI) * yp;
    double ze = (sw * sI) * xp + (cw * sI) * yp;
    if (fitted) applyFit(body, T, xe, ye, ze);
    const double ce = std::cos(kObliquityJ2000), se = std::sin(kObliquityJ2000);
    return {xe, ce * ye - se * ze, se * ye + ce * ze};
}

const int kBodyOf[kPlanetCount] = {0, 1, 3, 4, 5};
const char* const kNames[kPlanetCount] = {"Mercury", "Venus", "Mars", "Jupiter", "Saturn"};
const uint32_t kColours[kPlanetCount] = {0xd8cfc4, 0xfff4d6, 0xff9b6a, 0xffe3b8, 0xf2dc9a};

double clampUnit(double c) { return c > 1 ? 1 : (c < -1 ? -1 : c); }

// Mallama, A. and Hilton, J.L. (2018), "Computing apparent planetary magnitudes for The
// Astronomical Almanac", Astronomy and Computing 25, 10-24 (arXiv:1808.01973): the V(1, alpha)
// part (the 5 log10(r d) is added by the caller). alpha in degrees.
double magnitudeAtUnitDistance(int planet, double alpha, double betaDeg) {
    const double a = alpha;
    switch (planet) {
        case Mercury:  // Eq. 2
            return -0.613 + a * (6.3280e-02 + a * (-1.6336e-03 + a * (3.3644e-05 + a * (-3.4265e-07 + a * (1.6893e-09 + a * -3.0334e-12)))));
        case Venus:  // Eq. 3 (alpha <= 163.7), Eq. 4 beyond
            if (a <= 163.7) return -4.384 + a * (-1.044e-03 + a * (3.687e-04 + a * (-2.814e-06 + a * 8.938e-09)));
            return 236.05828 + a * (-2.81914 + a * 8.39034e-03);
        case Mars:  // Eq. 6 (alpha <= 50) without the rotation and season terms; Eq. 7 beyond
            if (a <= 50) return -1.601 + a * (0.02267 - a * 0.0001302);
            return -0.367 + a * (-0.02573 + a * 0.0003445);
        case Jupiter:  // Eq. 8 (alpha <= 12, all that is seen from the Earth)
            return -9.395 + a * (-3.7e-04 + a * 6.16e-04);
        case Saturn: {  // Eq. 10: the globe and rings, beta the rings' effective tilt
            const double sb = std::sin(betaDeg * kDeg);
            return -8.914 - 1.825 * sb + 0.026 * a - 0.378 * sb * std::exp(-2.25 * a);
        }
        default:
            return 0;
    }
}
}  // namespace

astro::Vec3 heliocentric(int planet, double jdTdb) {
    return heliocentricBody(planet < 0 ? 2 : kBodyOf[planet], jdTdb);
}

void planets(double jd, Planet out[kPlanetCount]) {
    const double tdb = jd + kDeltaTDays;
    // The Earth: the barycentre less the Moon's share (lib/astro's Moon, km, of date: its
    // frame is 0.4 degrees from J2000, which moves the Earth by 30 km at most).
    const astro::Vec3 moon = astro::moonPosition(jd) * (1.0 / astro::kAuKm);
    const astro::Vec3 earth = heliocentricBody(2, tdb) - moon * (1.0 / (1.0 + kEarthMoonMassRatio));
    // Saturn's pole (IAU WGCCRE: RA 40.589, Dec 83.537 degrees), for its rings' tilt.
    const astro::Vec3 pole = {std::cos(83.537 * kDeg) * std::cos(40.589 * kDeg),
                              std::cos(83.537 * kDeg) * std::sin(40.589 * kDeg), std::sin(83.537 * kDeg)};
    for (int p = 0; p < kPlanetCount; ++p) {
        Planet& o = out[p];
        astro::Vec3 h = heliocentricBody(kBodyOf[p], tdb);
        astro::Vec3 g = h - earth;
        // One light-time step: where the planet was when the light left it.
        const double tau = astro::norm(g) / kLightDayAu;
        h = heliocentricBody(kBodyOf[p], tdb - tau);
        g = h - earth;
        const double d = astro::norm(g), r = astro::norm(h), R = astro::norm(earth);
        o.name = kNames[p];
        o.distanceAu = d;
        o.sunDistanceAu = r;
        o.dir = {static_cast<float>(g.x / d), static_cast<float>(g.y / d), static_cast<float>(g.z / d)};
        o.raDeg = std::atan2(g.y, g.x) / kDeg;
        if (o.raDeg < 0) o.raDeg += 360.0;
        o.decDeg = std::asin(clampUnit(g.z / d)) / kDeg;
        o.phaseDeg = std::acos(clampUnit((r * r + d * d - R * R) / (2.0 * r * d))) / kDeg;
        o.illuminated = 0.5 * (1.0 + std::cos(o.phaseDeg * kDeg));
        o.elongationDeg = std::acos(clampUnit((R * R + d * d - r * r) / (2.0 * R * d))) / kDeg;
        double beta = 0;
        if (p == Saturn) {
            const double bE = std::asin(clampUnit(-astro::dot(g, pole) / d));  // Earth seen from Saturn
            const double bS = std::asin(clampUnit(-astro::dot(h, pole) / r));  // the Sun seen from Saturn
            beta = bE * bS > 0 ? std::sqrt(bE * bS) / kDeg : 0.0;
        }
        o.mag = 5.0 * std::log10(r * d) + magnitudeAtUnitDistance(p, o.phaseDeg, beta);
        o.rgb = kColours[p];
    }
}

// --- Sun and Moon -----------------------------------------------------------------------------
MoonView moonView(double jd, const astro::Observer& o) {
    MoonView m;
    const astro::Vec3 pos = astro::moonPosition(jd);
    const astro::Look l = astro::look(o, jd, pos);  // topocentric: parallax included
    m.altDeg = static_cast<float>(l.elDeg);
    m.azDeg = static_cast<float>(l.azDeg);
    m.enu = fromAltAz(m.altDeg, m.azDeg);
    m.distanceKm = static_cast<float>(l.rangeKm);
    const astro::Vec3 sun = astro::sunPosition(jd);
    // Lit fraction from the phase angle at the Moon; waxing while the Moon is east of the Sun
    // (its ecliptic longitude ahead), i.e. (sun x moon) points north of the ecliptic.
    const astro::Vec3 toSun = sun - pos, toEarth = pos * -1.0;
    const double c = astro::dot(toSun, toEarth) / (astro::norm(toSun) * astro::norm(toEarth));
    m.illuminated = static_cast<float>(0.5 * (1.0 + clampUnit(c)));
    const double cy = sun.z * pos.x - sun.x * pos.z, cz = sun.x * pos.y - sun.y * pos.x;
    const double t = (jd - 2451545.0) / 36525.0, eps = (23.439291 - 0.0130042 * t) * kDeg;
    m.waxing = (cy * -std::sin(eps) + cz * std::cos(eps)) > 0;  // ecliptic pole (0, -sin e, cos e)
    const Mat3f toH = dateToHorizon(jd, o);
    const double sn = astro::norm(sun);
    m.sunEnu = toH.apply({static_cast<float>(sun.x / sn), static_cast<float>(sun.y / sn), static_cast<float>(sun.z / sn)});
    return m;
}

Vec3f sunHorizon(double jd, const astro::Observer& o) {
    const astro::Vec3 s = astro::sunPosition(jd);
    const double n = astro::norm(s);
    return dateToHorizon(jd, o).apply({static_cast<float>(s.x / n), static_cast<float>(s.y / n), static_cast<float>(s.z / n)});
}

// --- Budget -------------------------------------------------------------------------------------
size_t starDataBytes() {
    size_t n = sizeof(kStars) + sizeof(kStarNames);
    for (int k = 0; k < kStarNameCount; ++k) n += std::strlen(kStarNames[k].name) + 1;
    return n;
}

size_t constellationDataBytes() {
    size_t n = sizeof(kLineVertex) + sizeof(kLineSegment) + sizeof(kConstellation);
    for (int c = 0; c < kConstellationCount; ++c)
        n += std::strlen(kConstellation[c].abbr) + 1 + std::strlen(kConstellation[c].name) + 1;
    return n;
}

}  // namespace sky
