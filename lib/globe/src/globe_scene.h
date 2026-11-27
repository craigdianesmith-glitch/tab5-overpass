// Filling a globe::Scene from lib/astro: the satellite (SGP4, TEME to ECEF), the Sun, the
// observer and the ground track, in double precision, then stored as floats for render().
#pragma once

#include "astro.h"
#include "globe.h"
#include "satellite.h"

namespace globe {

// The satellite, Sun, home and ground track at `jd`. The track's points sit on a fixed grid
// of times (2 periods / 360 apart), so as time moves on only the new points at its ends are
// worked out (about one SGP4 call every 30 s of real time for the ISS); a jump in time or a
// different satellite rebuilds it (361 SGP4 calls). Pass home.latDeg = NAN for no home.
// Returns false when the satellite's position at jd is unknown (s.satValid false).
bool buildScene(const astro::Satellite& sat, const astro::Observer& home, double jd, Scene& s);

}  // namespace globe
