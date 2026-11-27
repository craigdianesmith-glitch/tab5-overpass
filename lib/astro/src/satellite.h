// One satellite's orbit: CelesTrak's general perturbations elements (OMM, one CSV line, as
// CelesTrak serves them with FORMAT=csv) run through SGP4 (lib/sgp4, Apache-2.0).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "astro.h"

namespace libsgp4 {
class SGP4;
}

namespace astro {

class FastOrbit;

class Satellite {
public:
    // From one data line of CelesTrak's OMM CSV (17 fields, the header line excluded).
    // Returns null, with `why` filled in, when the line can't be used.
    static std::unique_ptr<Satellite> fromCsv(const std::string& line, std::string* why = nullptr);
    ~Satellite();

    uint32_t norad() const { return norad_; }
    const std::string& name() const { return name_; }
    const std::string& intlDesignator() const { return intl_; }
    double epochJd() const { return epochJd_; }
    double periodMinutes() const { return 1440.0 / meanMotion_; }
    double inclinationDeg() const { return inclinationDeg_; }
    double eccentricity() const { return eccentricity_; }
    double perigeeKm() const { return perigeeKm_; }
    double apogeeKm() const { return apogeeKm_; }

    // Position and velocity in TEME (km, km/s) at a UTC Julian Date. False when SGP4 can't
    // (the satellite has decayed by then, or its elements give nonsense so far out).
    bool at(double jd, Vec3& r, Vec3& v) const;

private:
    friend class FastOrbit;
    Satellite() = default;
    std::unique_ptr<libsgp4::SGP4> model_;
    uint32_t norad_ = 0;
    std::string name_, intl_;
    double epochJd_ = 0, meanMotion_ = 0, inclinationDeg_ = 0, eccentricity_ = 0;
    double perigeeKm_ = 0, apogeeKm_ = 0;
};

}  // namespace astro
