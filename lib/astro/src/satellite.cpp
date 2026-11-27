#include "satellite.h"

#include <SGP4.h>
#include <Tle.h>

#include <exception>

namespace astro {

Satellite::~Satellite() = default;

std::unique_ptr<Satellite> Satellite::fromCsv(const std::string& line, std::string* why) {
    try {
        const libsgp4::Tle tle = libsgp4::Tle::FromCsv(line);
        std::unique_ptr<Satellite> s(new Satellite());
        s->model_.reset(new libsgp4::SGP4(tle));
        s->norad_ = tle.NoradNumber();
        s->name_ = tle.Name();
        s->intl_ = tle.IntDesignator();
        s->epochJd_ = tle.Epoch().ToJulian();
        s->meanMotion_ = tle.MeanMotion();
        s->inclinationDeg_ = tle.Inclination(true);
        s->eccentricity_ = tle.Eccentricity();
        // Semi-major axis from the mean motion (Kepler's third law, mu = 398600.4418).
        const double n = s->meanMotion_ * kTwoPi / kSecondsPerDay;  // rad/s
        const double a = std::cbrt(398600.4418 / (n * n));
        s->perigeeKm_ = a * (1.0 - s->eccentricity_) - kEarthRadiusKm;
        s->apogeeKm_ = a * (1.0 + s->eccentricity_) - kEarthRadiusKm;
        return s;
    } catch (const std::exception& e) {
        if (why) *why = e.what();
        return nullptr;
    }
}

bool Satellite::at(double jd, Vec3& r, Vec3& v) const {
    try {
        const libsgp4::Eci eci = model_->FindPosition((jd - epochJd_) * 1440.0);
        const libsgp4::Vector p = eci.Position(), w = eci.Velocity();
        r = {p.x, p.y, p.z};
        v = {w.x, w.y, w.z};
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

}  // namespace astro
