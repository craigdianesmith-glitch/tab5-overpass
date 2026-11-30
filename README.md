# Overpass

A visible-satellite-pass tracker for the M5Stack Tab5, a sibling of the overhead ADS-B
firmware. It predicts when bright satellites (the ISS, Tiangong, Hubble and others) cross
the observer's dark sky in sunlight, alerts before each pass, and shows the pass on a sky
dome. The design is docs/DESIGN.md; milestones are in its section 10.

- `lib/astro/`: the astronomy (time, frames, Sun, shadow, brightness, pass search). No
  Arduino code: it builds and is tested on the host.
- `lib/sgp4/`: SGP4 (dnwrnr/sgp4, Apache-2.0, pinned; see docs/LICENSES.md).
- `tools/predict.cpp`: the predictor on the host, for checking against other software.
- `tools/check_skyfield.py`: compares it pass by pass with Skyfield (docs/VALIDATION.md).

Build the host tool: `g++ -O2 -std=c++17 -Ilib/sgp4/src -Ilib/astro/src lib/sgp4/src/*.cpp lib/astro/src/*.cpp tools/predict.cpp -o build/predict`

## Licence

Overpass's own code is under the PolyForm Noncommercial License 1.0.0 (LICENSE): free to use,
study and change for any non-commercial purpose. `lib/sgp4/` keeps its Apache License 2.0 and
`lib/overhead_shared/` its MIT licence; the data sources and the other libraries, and their
licences, are listed in docs/LICENSES.md and on the device under Settings > Credits.
