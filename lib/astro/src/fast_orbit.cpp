#include "fast_orbit.h"

#include <Globals.h>
#include <SGP4.h>

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "fast_math.h"
#include "satellite.h"

namespace astro {

bool useAsm = true;

namespace {

const float kCk2F = static_cast<float>(libsgp4::kCK2);
const float kXkmperF = static_cast<float>(libsgp4::kXKMPER);
constexpr float kRadToDegF = static_cast<float>(1.0 / kDeg);
constexpr float kDegF = static_cast<float>(kDeg);

// An angle summed in double, wrapped to [0, 2 pi) before it becomes float.
inline float wrapped(double a) {
    a = std::fmod(a, kTwoPi);
    return static_cast<float>(a < 0 ? a + kTwoPi : a);
}

// The assembly's offsets (fast_orbit_p4.S) are these.
#define ASTRO_AT(T, f, o) static_assert(offsetof(T, f) == (o), #T "::" #f " moved: fix fast_orbit_p4.S")
ASTRO_AT(FastOrbitConsts, ts0, 0);
ASTRO_AT(FastOrbitConsts, startM, 8);
ASTRO_AT(FastOrbitConsts, mDot, 20);
ASTRO_AT(FastOrbitConsts, c1, 36);
ASTRO_AT(FastOrbitConsts, bstarC4, 52);
ASTRO_AT(FastOrbitConsts, t2, 56);
ASTRO_AT(FastOrbitConsts, a0, 72);
ASTRO_AT(FastOrbitConsts, eta, 84);
ASTRO_AT(FastOrbitConsts, sinM0, 104);
ASTRO_AT(FastOrbitConsts, xlCoef, 108);
ASTRO_AT(FastOrbitConsts, x3thm1x15, 120);
ASTRO_AT(FastOrbitConsts, cosSinI0x15, 136);
ASTRO_AT(FastOrbitConsts, simple, 140);
static_assert(sizeof(FastOrbitConsts) == 144, "FastOrbitConsts changed: fix fast_orbit_p4.S");
ASTRO_AT(FastSkyConsts, rot, 4);
ASTRO_AT(FastSkyConsts, nObsX, 8);
ASTRO_AT(FastSkyConsts, e0, 20);
ASTRO_AT(FastSkyConsts, n0, 28);
ASTRO_AT(FastSkyConsts, u0, 40);
static_assert(sizeof(FastSkyConsts) == 52, "FastSkyConsts changed: fix fast_orbit_p4.S");
ASTRO_AT(FastPassConsts, sunDirX, 12);
ASTRO_AT(FastPassConsts, moonX, 24);
ASTRO_AT(FastPassConsts, minEl, 36);
ASTRO_AT(FastPassConsts, stdMag, 44);
ASTRO_AT(FastPassConsts, moonK, 52);
ASTRO_AT(FastPassConsts, judge, 56);
static_assert(sizeof(FastPassConsts) == 60, "FastPassConsts changed: fix fast_orbit_p4.S");
#if UINTPTR_MAX == 0xffffffffu
ASTRO_AT(FastPathConsts, n, 8);
ASTRO_AT(FastPathConsts, ready, 12);
ASTRO_AT(FastPathConsts, r, 16);
#endif
#undef ASTRO_AT

const float kEarthR2F = static_cast<float>(kEarthRadiusKm * kEarthRadiusKm);

// The Earth's turn `seconds` after the sky's jd0: its sine and cosine. The Earth turns at the
// sidereal rate from GMST at jd0 (within a few days, the rate's own drift is microseconds).
inline void earthTurn(const FastSkyConsts& k, float seconds, float& s, float& c) {
    fastSinCos(wrapTwoPi(fmaF(k.rot, seconds, k.gmst0)), s, c);
}

// A TEME position as east, north and up from the observer, the Earth's turn given.
inline void enu(const FastSkyConsts& k, float s, float c, float rx, float ry, float rz, float& e, float& n, float& u) {
    const float x = fmaF(c, rx, fmaF(s, ry, k.nObsX));
    const float y = fmaF(c, ry, fmaF(-s, rx, k.nObsY));
    const float z = rz + k.nObsZ;
    e = fmaF(k.e1, y, k.e0 * x);
    n = fmaF(k.n2, z, fmaF(k.n1, y, k.n0 * x));
    u = fmaF(k.u2, z, fmaF(k.u1, y, k.u0 * x));
}

inline float rangeOf(float e, float n, float u) { return __builtin_sqrtf(fmaF(e, e, fmaF(n, n, u * u))); }

// FindPositionSGP4 and CalculateFinalPositionVelocity from `ts` minutes after the epoch, the
// growing angles given. Written so no compiler can contract it (fast_math.h): each fused
// multiply-add is an fmaF, every other product feeds something that isn't an addition.
bool propagate(const FastOrbitConsts& k, float ts, float mSec, float w, float raan, Vec3f& out) {
    // Secular gravity and drag. The drag polynomials by Horner's rule (for the simple model
    // their higher terms are zero, which leaves exactly its 1 - C1 t and T2 t^2).
    const float ts2 = ts * ts;
    const float aDrag = fmaF(-ts, fmaF(ts, fmaF(ts, fmaF(ts, k.d4, k.d3), k.d2), k.c1), 1.0f);
    const float lDrag = ts2 * fmaF(ts, fmaF(ts, fmaF(ts, k.t5, k.t4), k.t3), k.t2);
    float e = fmaF(-k.bstarC4, ts, k.e0);  // e0 - B* C4 t
    float mp = mSec;
    if (!k.simple) {
        const float onePlusEtaCosM = fmaF(k.eta, fastCos(mSec), 1.0f);
        const float mCorr = k.xmCoef * fmaF(onePlusEtaCosM * onePlusEtaCosM, onePlusEtaCosM, k.negDelM0);
        const float corr = fmaF(k.omgCoef, ts, mCorr);
        mp = mSec + corr;
        w = w - corr;
        e = fmaF(-k.bstarC5, fastSin(mp) - k.sinM0, e);  // - B* C5 (sin M - sin M0)
    }
    const float a = k.a0 * aDrag * aDrag;
    // meanLongitude = mp + w + raan + n0 * lDrag, the parts already wrapped, so float is fine.
    const float l = fmaF(k.n0, lDrag, (mp + w) + raan);
    if (!(e > -0.001f)) return false;
    if (e < 1.0e-6f) e = 1.0e-6f;
    else if (e > 1.0f - 1.0e-6f) e = 1.0f - 1.0e-6f;

    // Long-period periodics and Kepler's equation.
    float sinW, cosW;
    fastSinCos(w, sinW, cosW);
    const float eCosW = e * cosW;
    const float temp11 = 1.0f / (a * fmaF(-e, e, 1.0f));
    const float lt = fmaF(temp11 * k.xlCoef, eCosW, l);
    const float eSinW = fmaF(e, sinW, temp11 * k.ayCoef);
    const float elsq = fmaF(eCosW, eCosW, eSinW * eSinW);
    if (!(elsq < 1.0f)) return false;
    const float u = wrapTwoPi(lt - raan);
    float epw = u, d = 0;
    float sinE, cosE, eCosE, eSinE;
    const float limit = 1.25f * __builtin_sqrtf(elsq);
    for (int i = 0;; ++i) {
        fastSinCos(epw, sinE, cosE);
        eCosE = fmaF(eCosW, cosE, eSinW * sinE);
        eSinE = fmaF(-eSinW, cosE, eCosW * sinE);
        const float f = (u - epw) + eSinE;
        // (the tenth evaluation is the last, as SGP4's ten iterations: its step isn't used)
        if (__builtin_fabsf(f) < 1.0e-6f || i == 9) break;
        const float fdot = 1.0f - eCosE;
        if (i == 0) {
            d = f / fdot;
            d = d > limit ? limit : (d < -limit ? -limit : d);
        } else {
            d = f / fmaF(0.5f * eSinE, d, fdot);
        }
        epw += d;
    }
    // Short-period periodics.
    const float temp21 = 1.0f - elsq;
    const float pl = a * temp21;
    if (!(pl >= 0.0f)) return false;
    const float r = a * (1.0f - eCosE);
    const float aOverR = a / r;
    const float betal = __builtin_sqrtf(temp21);
    const float temp33 = 1.0f / (1.0f + betal);
    const float q = eSinE * temp33;
    const float cosU = aOverR * fmaF(eSinW, q, cosE - eCosW);
    const float sinU = aOverR * fmaF(-eCosW, q, sinE - eSinW);
    const float sin2u = 2.0f * sinU * cosU;
    const float cos2u = fmaF(2.0f * cosU, cosU, -1.0f);
    const float invPl = 1.0f / pl;
    const float ck2p = kCk2F * invPl;
    const float ck2p2 = ck2p * invPl;
    const float rk = fmaF(r, fmaF(-(ck2p2 * betal), k.x3thm1x15, 1.0f), (ck2p * k.sinSqIx05) * cos2u);
    const float delta = (ck2p2 * k.x7thm1xm025) * sin2u;
    const float raanK = fmaF(ck2p2 * k.cosI0x15, sin2u, raan);
    const float incK = fmaF(ck2p2 * k.cosSinI0x15, cos2u, k.inc);
    // Orientation and position.
    float sinD, cosD, sinIk, cosIk, sinNk, cosNk;
    fastSinCos(delta, sinD, cosD);
    fastSinCos(incK, sinIk, cosIk);
    fastSinCos(raanK, sinNk, cosNk);
    const float sinUk = fmaF(sinU, cosD, cosU * sinD);
    const float cosUk = fmaF(-sinU, sinD, cosU * cosD);
    const float ux = fmaF(-(sinNk * cosIk), sinUk, cosNk * cosUk);
    const float uy = fmaF(cosNk * cosIk, sinUk, sinNk * cosUk);
    const float uz = sinIk * sinUk;
    if (!(rk >= 1.0f)) return false;  // decayed
    const float rKm = rk * kXkmperF;
    out = {rKm * ux, rKm * uy, rKm * uz};
    return true;
}

}  // namespace

bool FastOrbit::init(const Satellite& sat) {
    libsgp4::SGP4::NearEarthModel m;
    if (!sat.model_->GetNearEarthModel(m)) return false;
    m0_ = m.meanAnomaly0;
    w0_ = m.argPerigee0;
    raan0_ = m.raan0;
    mDot_ = m.meanAnomalyDot;
    wDot_ = m.argPerigeeDot;
    raanDot_ = m.raanDot;
    auto f = [](double x) { return static_cast<float>(x); };
    FastOrbitConsts& k = k_;
    k = FastOrbitConsts{};
    k.mDot = f(mDot_);
    k.wDot = f(wDot_);
    k.raanDot = f(raanDot_);
    k.raanDrag = f(m.raanDragCoeff);
    k.c1 = f(m.dragCoeff);
    k.bstarC4 = f(m.bstar * m.dragCoeff4);
    k.t2 = f(m.t2Coeff);
    k.a0 = f(m.recoveredSemiMajorAxis);
    k.e0 = f(m.eccentricity0);
    k.n0 = f(m.recoveredMeanMotion);
    k.xlCoef = f(m.xlCoeff);
    k.ayCoef = f(m.ayCoeff);
    k.inc = f(m.inclination);
    k.x3thm1x15 = f(1.5 * m.threeCosSqIncMinus1);
    k.sinSqIx05 = f(0.5 * m.sinSqInc);
    k.x7thm1xm025 = f(-0.25 * m.sevenCosSqIncMinus1);
    k.cosI0x15 = f(1.5 * m.cosInclination0);
    k.cosSinI0x15 = f(1.5 * m.cosInclination0 * m.sinInclination0);
    k.simple = m.simpleModel ? 1 : 0;
    if (!m.simpleModel) {
        k.d2 = f(m.d2Coeff);
        k.d3 = f(m.d3Coeff);
        k.d4 = f(m.d4Coeff);
        k.t3 = f(m.t3Coeff);
        k.t4 = f(m.t4Coeff);
        k.t5 = f(m.t5Coeff);
        k.eta = f(m.eta);
        k.omgCoef = f(m.argPerigeeDragCoeff);
        k.xmCoef = f(m.meanAnomalyDragCoeff);
        k.negDelM0 = f(-m.deltaMeanAnomaly0);
        k.bstarC5 = f(m.bstar * m.dragCoeff5);
        k.sinM0 = f(m.sinMeanAnomaly0);
    }
    startAt(0.0);
    return true;
}

bool FastOrbit::position(double tsince, Vec3f& out) const {
    // The growing angles (with the node's drag term) in double, then wrapped to float.
    const float mSec = wrapped(m0_ + mDot_ * tsince);
    const float w = wrapped(w0_ + wDot_ * tsince);
    const float raan = wrapped(raan0_ + raanDot_ * tsince + static_cast<double>(k_.raanDrag) * tsince * tsince);
    return propagate(k_, static_cast<float>(tsince), mSec, w, raan, out);
}

void FastOrbit::startAt(double tsince0) {
    startTs_ = tsince0;
    k_.ts0 = static_cast<float>(tsince0);
    k_.twoTs0 = 2.0f * k_.ts0;
    k_.startM = wrapped(m0_ + mDot_ * tsince0);
    k_.startW = wrapped(w0_ + wDot_ * tsince0);
    k_.startRaan = wrapped(raan0_ + raanDot_ * tsince0 + static_cast<double>(k_.raanDrag) * tsince0 * tsince0);
}

bool FastOrbit::positionFromC(float dt, Vec3f& out) const {
    // The angles' growth since the start in float: within two days the mean anomaly grows
    // about 190 radians, kept to about 1e-5 (0.1 km along the ISS's orbit, 0.02 s of a pass).
    const FastOrbitConsts& k = k_;
    const float ts = k.ts0 + dt;
    const float mSec = wrapTwoPi(fmaF(k.mDot, dt, k.startM));
    const float w = wrapTwoPi(fmaF(k.wDot, dt, k.startW));
    const float raan = wrapTwoPi(fmaF(k.raanDrag * dt, k.twoTs0 + dt, fmaF(k.raanDot, dt, k.startRaan)));
    return propagate(k, ts, mSec, w, raan, out);
}

bool FastOrbit::positionFrom(float dt, Vec3f& out) const {
#ifdef ASTRO_ASM
    if (useAsm) return astro_propagate_f(&k_, dt, &out.x) != 0;
#endif
    return positionFromC(dt, out);
}

FastSky::FastSky(const Observer& o, double jd0) : jd0_(jd0) {
    // GMST at jd0 in double (from the Julian Date); the observer's frame in float, a float
    // being half a metre at the Earth's radius (observerEcef's sums: WGS-84).
    k_.gmst0 = static_cast<float>(gmst(jd0));
    k_.rot = static_cast<float>(kEarthRotation);
    float sLat, cLat, sLon, cLon;
    fastSinCos(static_cast<float>(o.latDeg) * kDegF, sLat, cLat);
    fastSinCos(static_cast<float>(o.lonDeg) * kDegF, sLon, cLon);
    constexpr float e2 = static_cast<float>(kWgs84F * (2.0 - kWgs84F));
    const float n = static_cast<float>(kEarthRadiusKm) / __builtin_sqrtf(fmaF(-e2 * sLat, sLat, 1.0f));
    const float h = static_cast<float>(o.altM) / 1000.0f;
    const float nh = (n + h) * cLat;
    k_.nObsX = -(nh * cLon);
    k_.nObsY = -(nh * sLon);
    k_.nObsZ = -(fmaF(n, 1.0f - e2, h) * sLat);
    k_.e0 = -sLon;
    k_.e1 = cLon;
    k_.n0 = -(sLat * cLon);
    k_.n1 = -(sLat * sLon);
    k_.n2 = cLat;
    k_.u0 = cLat * cLon;
    k_.u1 = cLat * sLon;
    k_.u2 = sLat;
}

void FastSky::topocentric(const Vec3f& r, float seconds, float& e, float& n, float& u) const {
    float c, s;
    earthTurn(k_, seconds, s, c);
    enu(k_, s, c, r.x, r.y, r.z, e, n, u);
}

float FastSky::elevationC(const Vec3f& r, float seconds, float* rangeKm) const {
    float e, n, u;
    topocentric(r, seconds, e, n, u);
    const float range = rangeOf(e, n, u);
    if (rangeKm) *rangeKm = range;
    return fastAsin(u / range) * kRadToDegF;
}

// --- A pass's path ------------------------------------------------------------------------

int pathAtC(const FastPathConsts& k, float x, Vec3f& out) {
    // The four knots i..i+3 around x, x between i+1 and i+2 bar the ends; s from knot i+1.
    const float u = (x - k.t0) / k.h;
    const int i = std::min(std::max(static_cast<int>(floorF(u)) - 1, 0), static_cast<int>(k.n) - 3);
    if (!k.ready[i]) return 0;
    const Vec3f* p = &k.r[i];
    const float s = u - static_cast<float>(i + 1);
    // Lagrange's weights for knots at s = -1, 0, 1, 2.
    const float a = s + 1.0f, c = s - 1.0f, d = s - 2.0f;
    const float sc = s * c, ad = a * d;
    const float w0 = (sc * d) * (-1.0f / 6.0f), w1 = (ad * c) * 0.5f, w2 = (ad * s) * -0.5f, w3 = (sc * a) * (1.0f / 6.0f);
    out.x = fmaF(w3, p[3].x, fmaF(w2, p[2].x, fmaF(w1, p[1].x, w0 * p[0].x)));
    out.y = fmaF(w3, p[3].y, fmaF(w2, p[2].y, fmaF(w1, p[1].y, w0 * p[0].y)));
    out.z = fmaF(w3, p[3].z, fmaF(w2, p[2].z, fmaF(w1, p[1].z, w0 * p[0].z)));
    return 1;
}

// --- The visibility sample ----------------------------------------------------------------

float magnitudeFromCos(float stdMag, float rangeKm, float cosPhase) {
    if (std::isnan(stdMag)) return NAN;
    // F = sin phi + (pi - phi) cos phi (astro::magnitude's pi F), with sin phi = sqrt(1 - c^2)
    // and pi - phi = acos(-c); then stdMag + 5 log10(range / 1000) - 2.5 log10(F) as one
    // logarithm: stdMag - 2.5 log10(F 1e6 / range^2).
    const float c = __builtin_fminf(__builtin_fmaxf(cosPhase, -1.0f), 1.0f);
    const float f = fmaF(fastAcos(-c), c, __builtin_sqrtf(fmaF(-c, c, 1.0f)));
    if (!(f > 1e-9f)) return NAN;  // the unlit side, all but invisible
    constexpr float kMinus2p5OverLn10 = -1.08573620475812959f;
    return fmaF(kMinus2p5OverLn10, fastLn((f * 1.0e6f) / (rangeKm * rangeKm)), stdMag);
}

bool sunlitF(const Vec3f& r, const Vec3f& s) {
    const float along = fmaF(r.x, s.x, fmaF(r.y, s.y, r.z * s.z));
    if (along > 0) return true;  // on the Sun's side of the Earth
    const float x = fmaF(-s.x, along, r.x), y = fmaF(-s.y, along, r.y), z = fmaF(-s.z, along, r.z);
    return fmaF(x, x, fmaF(y, y, z * z)) > kEarthR2F;
}

int FastSky::seenC(const Vec3f& q, const FastPassConsts& v, float seconds, int level, float out[2]) const {
    const FastSkyConsts& k = k_;
    float s, c;
    earthTurn(k, seconds, s, c);
    // The satellite: elevation() exactly.
    float e, n, u;
    enu(k, s, c, q.x, q.y, q.z, e, n, u);
    const float range = rangeOf(e, n, u);
    const float sinEl = u / range;
    const float el = fastAsin(sinEl) * kRadToDegF;
    if (el < v.minEl) return 0;
    // The Sun, from the same turn of the Earth.
    float se, sn, su;
    enu(k, s, c, v.sunX, v.sunY, v.sunZ, se, sn, su);
    const float sunEl = fastAsin(su / rangeOf(se, sn, su)) * kRadToDegF;
    if (sunEl > v.sunMax || !sunlitF(q, {v.sunDirX, v.sunDirY, v.sunDirZ})) return 0;
    if (level < 1) return 1;
    // The phase angle at the satellite between the Sun and the observer: the observer's TEME
    // position (observerTeme()) less the satellite's, against the Sun's direction.
    const float tx = fmaF(-c, k.nObsX, s * k.nObsY) - q.x;
    const float ty = fmaF(-s, k.nObsX, -(c * k.nObsY)) - q.y;
    const float tz = -k.nObsZ - q.z;
    const float cosPhase = fmaF(tx, v.sunDirX, fmaF(ty, v.sunDirY, tz * v.sunDirZ)) / range;
    const float mag = magnitudeFromCos(v.stdMag, range, cosPhase);
    out[0] = mag;
    if (level < 2 || !v.judge || std::isnan(mag)) return 1;
    // The naked-eye margin (astro::skyLimit and astro::extinction). Twilight: with the Sun 6
    // degrees down only first-magnitude stars show, by 12 most of the bright constellations,
    // from 18 the sky is as dark as it gets; linear between.
    float limit = v.dark;
    if (sunEl > -18.0f) {
        const float twilight = sunEl >= -6.0f    ? 1.0f
                               : sunEl >= -12.0f ? fmaF(-6.0f - sunEl, 4.0f / 6.0f, 1.0f)
                                                 : fmaF(-12.0f - sunEl, 2.6f / 6.0f, 5.0f);
        limit = __builtin_fminf(limit, twilight);
    }
    // The Moon above the horizon takes moonK sin(its elevation) off.
    float me, mn, mu;
    enu(k, s, c, v.moonX, v.moonY, v.moonZ, me, mn, mu);
    if (mu > 0 && v.moonK > 0) limit = fmaF(-v.moonK, mu / rangeOf(me, mn, mu), limit);
    // Extinction, 0.25 magnitudes an extra airmass (Kasten and Young's): the elevation's sine
    // is up / range, (el + 6.07995)^-1.6364 is exp(-1.6364 ln(..)).
    constexpr float kSinHalfDeg = 8.72653549837393496e-3f;
    const bool low = el < 0.5f;
    const float elC = low ? 0.5f : el;
    const float sinC = low ? kSinHalfDeg : sinEl;
    const float pw = fastExp(-1.6364f * fastLn(elC + 6.07995f));
    const float airmass = 1.0f / fmaF(0.50572f, pw, sinC);
    const float ext = fmaF(0.25f, airmass, -0.25f);
    out[1] = limit - (mag + ext);
    return 1;
}

int FastSky::seen(const Vec3f& q, const FastPassConsts& v, float seconds, int level, float out[2]) const {
#ifdef ASTRO_ASM
    if (useAsm) return astro_seen_f(&k_, &v, &q.x, seconds, level, out);
#endif
    return seenC(q, v, seconds, level, out);
}

// --- The Sun and the Moon in float ---------------------------------------------------------

FastSunMoon::FastSunMoon(double jd0, bool withMoon) {
    const double t0 = (jd0 - 2451545.0) / 36525.0;
    // Each angle is A + B t, degrees, t in Julian centuries (astro.cpp's series): its value at
    // jd0 (wrapped) and its rate in radians a second.
    static const double kAB[kAngles][2] = {
        {280.460, 36000.771},        // the Sun's mean longitude
        {357.5291092, 35999.05034},  // and mean anomaly
        {218.32, 481267.881},        // the Moon's mean longitude, then its terms
        {134.9, 477198.85},  {259.2, -413335.38}, {235.7, 890534.23}, {269.9, 954397.70},
        {357.5, 35999.05},   {186.6, 966404.05},  {93.3, 483202.03},  {228.2, 960400.87},
        {318.3, 6003.18},    {217.6, -407332.20}};
    for (int i = 0; i < (withMoon ? kAngles : kMoonL); ++i) {
        at0_[i] = wrapped((kAB[i][0] + kAB[i][1] * t0) * kDeg);
        rate_[i] = static_cast<float>(kAB[i][1] * kDeg / (36525.0 * kSecondsPerDay));
    }
    fastSinCos(static_cast<float>((23.439291 - 0.0130042 * t0) * kDeg), sinEps_, cosEps_);
}

Vec3f FastSunMoon::sun(float s) const {
    float sm, cm;
    fastSinCos(fmaF(rate_[kSunM], s, at0_[kSunM]), sm, cm);
    const float s2 = sm + sm;
    const float sin2m = s2 * cm, cos2m = fmaF(-s2, sm, 1.0f);
    const float lon = fmaF(0.019994643f * kDegF, sin2m, fmaF(1.914666471f * kDegF, sm, fmaF(rate_[kSunL], s, at0_[kSunL])));
    float sl, cl;
    fastSinCos(lon, sl, cl);
    const float r = fmaF(-0.000139589f, cos2m, fmaF(-0.016708617f, cm, 1.000140612f)) * static_cast<float>(kAuKm);
    const float rs = r * sl;
    return {r * cl, rs * cosEps_, rs * sinEps_};
}

Vec3f FastSunMoon::moon(float s) const {
    auto angle = [&](int i) { return fmaF(rate_[i], s, at0_[i]); };
    float s1, c1, s2, c2, s3, c3, s4, c4, s5, s6, b1, b2, b3, b4, unused;
    fastSinCos(angle(kA1), s1, c1);
    fastSinCos(angle(kA2), s2, c2);
    fastSinCos(angle(kA3), s3, c3);
    fastSinCos(angle(kA4), s4, c4);
    fastSinCos(angle(kA5), s5, unused);
    fastSinCos(angle(kA6), s6, unused);
    fastSinCos(angle(kB1), b1, unused);
    fastSinCos(angle(kB2), b2, unused);
    fastSinCos(angle(kB3), b3, unused);
    fastSinCos(angle(kB4), b4, unused);
    float lambda = angle(kMoonL);
    lambda = fmaF(6.29f * kDegF, s1, lambda);
    lambda = fmaF(-1.27f * kDegF, s2, lambda);
    lambda = fmaF(0.66f * kDegF, s3, lambda);
    lambda = fmaF(0.21f * kDegF, s4, lambda);
    lambda = fmaF(-0.19f * kDegF, s5, lambda);
    lambda = fmaF(-0.11f * kDegF, s6, lambda);
    const float beta = fmaF(5.13f * kDegF, b1, fmaF(0.28f * kDegF, b2, fmaF(-0.28f * kDegF, b3, (-0.17f * kDegF) * b4)));
    const float parallax =
        fmaF(0.0518f * kDegF, c1, fmaF(0.0095f * kDegF, c2, fmaF(0.0078f * kDegF, c3, fmaF(0.0028f * kDegF, c4, 0.9508f * kDegF))));
    const float r = static_cast<float>(kEarthRadiusKm) / fastSin(parallax);
    float sl, cl, sb, cb;
    fastSinCos(lambda, sl, cl);
    fastSinCos(beta, sb, cb);
    const float x = cb * cl, y = cb * sl;
    return {r * x, r * fmaF(cosEps_, y, -(sinEps_ * sb)), r * fmaF(sinEps_, y, cosEps_ * sb)};
}

float FastSunMoon::moonLit(const Vec3f& sun, const Vec3f& m) {
    // The phase angle at the Moon, between the Sun and the Earth.
    const float sx = sun.x - m.x, sy = sun.y - m.y, sz = sun.z - m.z;
    const float d = -fmaF(sx, m.x, fmaF(sy, m.y, sz * m.z));
    const float c = d / (rangeOf(sx, sy, sz) * rangeOf(m.x, m.y, m.z));
    return fmaF(0.5f, __builtin_fminf(__builtin_fmaxf(c, -1.0f), 1.0f), 0.5f);
}

float FastSky::elevation(const Vec3f& r, float seconds, float* rangeKm) const {
#ifdef ASTRO_ASM
    if (useAsm) return astro_elevation_f(&k_, &r.x, seconds, rangeKm);
#endif
    return elevationC(r, seconds, rangeKm);
}

void FastSky::lookAt(const Vec3f& r, float seconds, float& azDeg, float& elDeg, float& rangeKm) const {
    // The same sums as elevation() (so the two agree to the bit), and the azimuth.
    float e, n, u;
    topocentric(r, seconds, e, n, u);
    rangeKm = __builtin_sqrtf(fmaF(e, e, fmaF(n, n, u * u)));
    elDeg = fastAsin(u / rangeKm) * kRadToDegF;
    const float az = fastAtan2(e, n) * kRadToDegF;
    azDeg = az < 0 ? az + 360.0f : az;
}

Vec3f FastSky::observerTeme(float seconds) const {
    const FastSkyConsts& k = k_;
    float c, s;
    fastSinCos(wrapTwoPi(fmaF(k.rot, seconds, k.gmst0)), s, c);
    // The observer is minus nObs.
    return {fmaF(-c, k.nObsX, s * k.nObsY), fmaF(-s, k.nObsX, -(c * k.nObsY)), -k.nObsZ};
}

}  // namespace astro
