# Decisions

Judgement calls made while building Overpass, newest first (DESIGN.md section 12: pick the
simpler option, note it here, carry on).

## 2026-11-27: Weather from MET Norway, for the planner (the user's idea)
- The user asked for a free weather lookup. Open-Meteo (overhead's geocoder) is free for
  non-commercial use only, and Overpass may be sold, so the forecast comes from MET Norway's
  Locationforecast 2.0 (api.met.no): free including commercial use, data under CC BY 4.0
  (credit "Weather data from MET Norway"), no key, worldwide hourly cloud cover in total and
  by layer. Its terms ask for an identifying User-Agent and at most one request per
  location per few minutes, honouring Expires/If-Modified-Since; Overpass fetches at most
  hourly. Only the location is sent, rounded to 2 decimals (about 1 km).
- Use: each pass in the planner and the pass list shows the forecast cloud cover for its
  hour; a setting can hold back alerts when the cloud is above a chosen amount. Not built
  yet: after M4 (it needs the pass list).

## 2026-11-27: A planner (the user's request), pencilled in
- Proposed to the user, awaiting their confirmation: a Planner screen for a chosen night up
  to about a week ahead, dusk to dawn as a timeline with every visible pass as a bar
  (brightness, direction, cloud), filters (brightness, favourites), tap a pass for the sky
  dome, and "Remind me" to pin a pass for an alert outside the automatic alert filters.
  Beyond a few days the elements' accuracy falls off (minutes of error for the ISS a week
  out), so the planner says how far ahead it is sure.

## 2026-11-27: No SD card needed
- The spare Tab5 has no SD card, and the data is small: the element cache (CelesTrak's
  visual group, about 23 KB of CSV) and the facts file go in a LittleFS partition in the
  Tab5's own flash ("storage", 1 MB). Coastlines (Natural Earth 1:110m), stars and
  constellation lines are compiled into the firmware. DESIGN.md 5.1 and 5.6's SD paths are
  replaced by the same names under LittleFS.

## 2026-11-27: The magnitude formula is normalised
- DESIGN.md 6.5's mag = std_mag - 15.75 + 2.5 log10(range^2 / F(phi)), with F the diffuse
  sphere's (sin phi + (pi - phi) cos phi) / pi, gives std_mag + 0.49 at the standard
  magnitude's own reference (1,000 km, phase 90 degrees). lib/astro uses
  mag = std_mag + 5 log10(range / 1000) - 2.5 log10(pi F(phi)), which gives std_mag there
  exactly. Against Heavens-Above for six ISS passes (std_mag -1.8): within 0.1 to 0.3, and
  0.9 on the lowest pass (their phase model differs). The unit test checks the reference
  point and the range and phase laws.

## 2026-11-27: CelesTrak's OMM as CSV, not JSON
- The same OMM fields as the JSON (checked field by field for the ISS), about half the size
  (the visual group: 156 objects, 23 KB), and read by lib/sgp4's own tested Tle::FromCsv at
  full precision with catalogue numbers past 99999. No JSON parser needed for elements.

## 2026-11-27: SGP4 is dnwrnr/sgp4 (Apache-2.0), not Vallado's code
- Vallado's reference C++ carries no licence statement ("companion code" to his book), and
  aholinch's port says its author doesn't own the original. dnwrnr/sgp4 is an independent
  C++ implementation under Apache-2.0, pinned at b915de6, vendored in lib/sgp4 (its
  CsvTleLoader left out). It throws C++ exceptions on decay and bad elements, caught in
  Satellite::at. Against Vallado's published results: near-Earth orbits within 2 mm,
  deep-space within 0.96 km (docs/VALIDATION.md).

## 2026-11-27: overhead's 3D renderer is not reused
- overhead's scene3d/view3d are tangled with about 20 overhead modules, and parts of them
  (and their assembly) are PolyForm Noncommercial, which would stop Overpass being sold.
  The satellite's-view globe (M7) gets a small renderer of its own. Only MIT modules are
  copied (docs/REUSE.md).

## 2026-11-27: lib/astro, not src/astro
- DESIGN.md 4 puts the maths in src/astro. It is in lib/astro so the host tests and tools
  build it as a library with no device code; it has no Arduino or M5 includes.
