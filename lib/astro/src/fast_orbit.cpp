#include "fast_orbit.h"

#include <Globals.h>
#include <SGP4.h>

#include "fast_math.h"
#include "satellite.h"

namespace astro {

namespace {

const float kXkeF = static_cast<float>(libsgp4::kXKE);
const float kCk2F = static_cast<float>(libsgp4::kCK2);
const float kXkmperF = static_cast<float>(libsgp4::kXKMPER);
constexpr float kTwoPiF = static_cast<float>(kTwoPi);

// An angle summed in double, wrapped to [0, 2 pi) before it becomes float.
inline float wrapped(double a) {
    a = std::fmod(a, kTwoPi);
    return static_cast<float>(a < 0 ? a + kTwoPi : a);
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
    n0_ = m.recoveredMeanMotion;
    inc_ = static_cast<float>(m.inclination);
    e0_ = static_cast<float>(m.eccentricity0);
    bstar_ = static_cast<float>(m.bstar);
    a0_ = static_cast<float>(m.recoveredSemiMajorAxis);
    simple_ = m.simpleModel;
    cosI0_ = static_cast<float>(m.cosInclination0);
    sinI0_ = static_cast<float>(m.sinInclination0);
    eta_ = static_cast<float>(m.eta);
    t2_ = static_cast<float>(m.t2Coeff);
    sinSqI_ = static_cast<float>(m.sinSqInc);
    x3thm1_ = static_cast<float>(m.threeCosSqIncMinus1);
    x7thm1_ = static_cast<float>(m.sevenCosSqIncMinus1);
    ayCoef_ = static_cast<float>(m.ayCoeff);
    xlCoef_ = static_cast<float>(m.xlCoeff);
    raanDrag_ = static_cast<float>(m.raanDragCoeff);
    c1_ = static_cast<float>(m.dragCoeff);
    c4_ = static_cast<float>(m.dragCoeff4);
    c5_ = static_cast<float>(m.dragCoeff5);
    omgCoef_ = static_cast<float>(m.argPerigeeDragCoeff);
    xmCoef_ = static_cast<float>(m.meanAnomalyDragCoeff);
    delM0_ = static_cast<float>(m.deltaMeanAnomaly0);
    sinM0_ = static_cast<float>(m.sinMeanAnomaly0);
    d2_ = static_cast<float>(m.d2Coeff);
    d3_ = static_cast<float>(m.d3Coeff);
    d4_ = static_cast<float>(m.d4Coeff);
    t3_ = static_cast<float>(m.t3Coeff);
    t4_ = static_cast<float>(m.t4Coeff);
    t5_ = static_cast<float>(m.t5Coeff);
    return true;
}

bool FastOrbit::position(double tsince, Vec3f& out) const {
    // The growing angles (with the node's drag term) in double, then wrapped to float.
    const float mSec = wrapped(m0_ + mDot_ * tsince);
    const float w = wrapped(w0_ + wDot_ * tsince);
    const float raan = wrapped(raan0_ + raanDot_ * tsince + static_cast<double>(raanDrag_) * tsince * tsince);
    return propagate(static_cast<float>(tsince), mSec, w, raan, out);
}

void FastOrbit::startAt(double tsince0) {
    startTs_ = tsince0;
    startM_ = wrapped(m0_ + mDot_ * tsince0);
    startW_ = wrapped(w0_ + wDot_ * tsince0);
    startRaan_ = wrapped(raan0_ + raanDot_ * tsince0 + static_cast<double>(raanDrag_) * tsince0 * tsince0);
}

bool FastOrbit::positionFrom(float dt, Vec3f& out) const {
    // The angles' growth since the start in float: within two days the mean anomaly grows
    // about 190 radians, kept to about 1e-5 (0.1 km along the ISS's orbit, 0.02 s of a pass).
    const float ts = static_cast<float>(startTs_) + dt;
    const float ts0 = static_cast<float>(startTs_);
    const float mSec = fmodf(startM_ + static_cast<float>(mDot_) * dt, kTwoPiF);
    const float w = fmodf(startW_ + static_cast<float>(wDot_) * dt, kTwoPiF);
    const float raan = fmodf(startRaan_ + static_cast<float>(raanDot_) * dt + raanDrag_ * dt * (2.0f * ts0 + dt), kTwoPiF);
    return propagate(ts, mSec < 0 ? mSec + kTwoPiF : mSec, w < 0 ? w + kTwoPiF : w, raan < 0 ? raan + kTwoPiF : raan, out);
}

bool FastOrbit::propagate(float ts, float mSec, float w, float raan, Vec3f& out) const {
    // Secular gravity and drag (FindPositionSGP4), the growing angles given.
    const float ts2 = ts * ts;
    float mp = mSec;
    float aDrag = 1.0f - c1_ * ts;
    float eDrag = bstar_ * c4_ * ts;
    float lDrag = t2_ * ts2;
    if (!simple_) {
        const float wCorr = omgCoef_ * ts;
        const float onePlusEtaCosM = 1.0f + eta_ * fastCos(mSec);
        const float mCorr = xmCoef_ * (onePlusEtaCosM * onePlusEtaCosM * onePlusEtaCosM - delM0_);
        const float corr = wCorr + mCorr;
        mp += corr;
        w -= corr;
        const float ts3 = ts2 * ts, ts4 = ts * ts3;
        aDrag = aDrag - d2_ * ts2 - d3_ * ts3 - d4_ * ts4;
        eDrag += bstar_ * c5_ * (fastSin(mp) - sinM0_);
        lDrag += t3_ * ts3 + ts4 * (t4_ + ts * t5_);
    }
    const float a = a0_ * aDrag * aDrag;
    float e = e0_ - eDrag;
    // meanLongitude = mp + w + raan + n0 * lDrag, the parts already wrapped, so float is fine.
    const float l = mp + w + raan + static_cast<float>(n0_) * lDrag;
    if (!(e > -0.001f)) return false;
    if (e < 1.0e-6f) e = 1.0e-6f;
    else if (e > 1.0f - 1.0e-6f) e = 1.0f - 1.0e-6f;

    // Long-period periodics and Kepler's equation (CalculateFinalPositionVelocity).
    const float sqrtA = sqrtf(a);
    float sinW, cosW;
    fastSinCos(w, sinW, cosW);
    const float eCosW = e * cosW;
    const float temp11 = 1.0f / (a * (1.0f - e * e));
    const float xll = temp11 * xlCoef_ * eCosW;
    const float lt = l + xll;
    const float eSinW = e * sinW + temp11 * ayCoef_;
    const float elsq = eCosW * eCosW + eSinW * eSinW;
    if (!(elsq < 1.0f)) return false;
    float u = fmodf(lt - raan, kTwoPiF);
    float epw = u;
    float sinE = 0, cosE = 0, eCosE = 0, eSinE = 0;
    const float limit = 1.25f * sqrtf(elsq);
    for (int i = 0; i < 10; ++i) {
        fastSinCos(epw, sinE, cosE);
        eCosE = eCosW * cosE + eSinW * sinE;
        eSinE = eCosW * sinE - eSinW * cosE;
        const float f = u - epw + eSinE;
        if (std::fabs(f) < 1.0e-6f) break;
        const float fdot = 1.0f - eCosE;
        float d = f / fdot;
        if (i == 0) d = d > limit ? limit : (d < -limit ? -limit : d);
        else d = f / (fdot + 0.5f * eSinE * d);
        epw += d;
    }
    // Short-period periodics.
    const float temp21 = 1.0f - elsq;
    const float pl = a * temp21;
    if (!(pl >= 0.0f)) return false;
    const float r = a * (1.0f - eCosE);
    const float invR = 1.0f / r;
    const float aOverR = a * invR;
    const float betal = sqrtf(temp21);
    const float temp33 = 1.0f / (1.0f + betal);
    const float cosU = aOverR * (cosE - eCosW + eSinW * eSinE * temp33);
    const float sinU = aOverR * (sinE - eSinW - eCosW * eSinE * temp33);
    const float sin2u = 2.0f * sinU * cosU;
    const float cos2u = 2.0f * cosU * cosU - 1.0f;
    const float invPl = 1.0f / pl;
    const float ck2p = kCk2F * invPl;
    const float ck2p2 = ck2p * invPl;
    const float rk = r * (1.0f - 1.5f * ck2p2 * betal * x3thm1_) + 0.5f * ck2p * sinSqI_ * cos2u;
    const float delta = -0.25f * ck2p2 * x7thm1_ * sin2u;
    const float raanK = raan + 1.5f * ck2p2 * cosI0_ * sin2u;
    const float incK = inc_ + 1.5f * ck2p2 * cosI0_ * sinI0_ * cos2u;
    // Orientation and position.
    float sinD, cosD;
    fastSinCos(delta, sinD, cosD);
    const float sinUk = sinU * cosD + cosU * sinD;
    const float cosUk = cosU * cosD - sinU * sinD;
    float sinIk, cosIk;
    fastSinCos(incK, sinIk, cosIk);
    float sinNk, cosNk;
    fastSinCos(raanK, sinNk, cosNk);
    const float xmx = -sinNk * cosIk, xmy = cosNk * cosIk;
    const float ux = xmx * sinUk + cosNk * cosUk;
    const float uy = xmy * sinUk + sinNk * cosUk;
    const float uz = sinIk * sinUk;
    if (!(rk >= 1.0f)) return false;  // decayed
    const float k = rk * kXkmperF;
    out = {k * ux, k * uy, k * uz};
    (void)sqrtA;
    return true;
}

FastSky::FastSky(const Observer& o, double jd0) : jd0_(jd0) {
    gmst0_ = static_cast<float>(gmst(jd0));
    const Vec3 p = observerEcef(o);
    obs_ = {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
    sinLat_ = static_cast<float>(std::sin(o.latDeg * kDeg));
    cosLat_ = static_cast<float>(std::cos(o.latDeg * kDeg));
    sinLon_ = static_cast<float>(std::sin(o.lonDeg * kDeg));
    cosLon_ = static_cast<float>(std::cos(o.lonDeg * kDeg));
}

void FastSky::topocentric(const Vec3f& r, float seconds, float& e, float& n, float& u) const {
    // The Earth turns at the sidereal rate from GMST at jd0 (within a few days, the rate's own
    // drift is microseconds).
    const float g = fmodf(gmst0_ + static_cast<float>(kEarthRotation) * seconds, kTwoPiF);
    float c, s;
    fastSinCos(g, s, c);
    const float x = c * r.x + s * r.y - obs_.x;
    const float y = -s * r.x + c * r.y - obs_.y;
    const float z = r.z - obs_.z;
    e = -sinLon_ * x + cosLon_ * y;
    n = -sinLat_ * cosLon_ * x - sinLat_ * sinLon_ * y + cosLat_ * z;
    u = cosLat_ * cosLon_ * x + cosLat_ * sinLon_ * y + sinLat_ * z;
}

float FastSky::elevation(const Vec3f& r, float seconds, float* rangeKm) const {
    float e, n, u;
    topocentric(r, seconds, e, n, u);
    const float range = sqrtf(e * e + n * n + u * u);
    if (rangeKm) *rangeKm = range;
    return asinf(u / range) * static_cast<float>(1.0 / kDeg);
}

void FastSky::lookAt(const Vec3f& r, float seconds, float& azDeg, float& elDeg, float& rangeKm) const {
    float e, n, u;
    topocentric(r, seconds, e, n, u);
    rangeKm = sqrtf(e * e + n * n + u * u);
    elDeg = asinf(u / rangeKm) * static_cast<float>(1.0 / kDeg);
    float az = atan2f(e, n) * static_cast<float>(1.0 / kDeg);
    azDeg = az < 0 ? az + 360.0f : az;
}

Vec3f FastSky::observerTeme(float seconds) const {
    const float g = fmodf(gmst0_ + static_cast<float>(kEarthRotation) * seconds, kTwoPiF);
    float c, s;
    fastSinCos(g, s, c);
    return {c * obs_.x - s * obs_.y, s * obs_.x + c * obs_.y, obs_.z};
}

}  // namespace astro
