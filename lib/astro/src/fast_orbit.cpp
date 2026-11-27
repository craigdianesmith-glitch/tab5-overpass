#include "fast_orbit.h"

#include <Globals.h>
#include <SGP4.h>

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
#undef ASTRO_AT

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
    const Vec3 p = observerEcef(o);
    const double sLat = std::sin(o.latDeg * kDeg), cLat = std::cos(o.latDeg * kDeg);
    const double sLon = std::sin(o.lonDeg * kDeg), cLon = std::cos(o.lonDeg * kDeg);
    auto f = [](double x) { return static_cast<float>(x); };
    k_.gmst0 = f(gmst(jd0));
    k_.rot = f(kEarthRotation);
    k_.nObsX = f(-p.x);
    k_.nObsY = f(-p.y);
    k_.nObsZ = f(-p.z);
    k_.e0 = f(-sLon);
    k_.e1 = f(cLon);
    k_.n0 = f(-sLat * cLon);
    k_.n1 = f(-sLat * sLon);
    k_.n2 = f(cLat);
    k_.u0 = f(cLat * cLon);
    k_.u1 = f(cLat * sLon);
    k_.u2 = f(sLat);
}

void FastSky::topocentric(const Vec3f& r, float seconds, float& e, float& n, float& u) const {
    // The Earth turns at the sidereal rate from GMST at jd0 (within a few days, the rate's own
    // drift is microseconds).
    const FastSkyConsts& k = k_;
    float c, s;
    fastSinCos(wrapTwoPi(fmaF(k.rot, seconds, k.gmst0)), s, c);
    const float x = fmaF(c, r.x, fmaF(s, r.y, k.nObsX));
    const float y = fmaF(c, r.y, fmaF(-s, r.x, k.nObsY));
    const float z = r.z + k.nObsZ;
    e = fmaF(k.e1, y, k.e0 * x);
    n = fmaF(k.n2, z, fmaF(k.n1, y, k.n0 * x));
    u = fmaF(k.u2, z, fmaF(k.u1, y, k.u0 * x));
}

float FastSky::elevationC(const Vec3f& r, float seconds, float* rangeKm) const {
    float e, n, u;
    topocentric(r, seconds, e, n, u);
    const float range = __builtin_sqrtf(fmaF(e, e, fmaF(n, n, u * u)));
    if (rangeKm) *rangeKm = range;
    return fastAsin(u / range) * kRadToDegF;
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
    float az = atan2f(e, n) * kRadToDegF;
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
