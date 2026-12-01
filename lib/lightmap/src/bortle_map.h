#pragma once

// The light-pollution map: a place's Bortle class, 1 (darkest) to 9 (inner city), estimated
// from NASA Black Marble 2016's night lights by tools/gen_bortle.py (its docstring has the
// model and how far to trust it: a class either way). 0.1 degree cells; compiled in, about
// 250 KB of flash. Out-of-range coordinates are clamped (latitude) or wrapped (longitude).
namespace lightmap {

int bortleAt(double lat, double lon);

}  // namespace lightmap
