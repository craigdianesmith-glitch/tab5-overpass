# Overpass — Visible Satellite Pass Tracker for M5Stack Tab5

> Working name "Overpass" (sibling to the **overhead** ADS-B firmware). Rename freely.
> This document is the hand-off spec for an agentic coding session. Read it fully before writing code.

---

## 1. Goal

A Tab5 firmware that:

1. Predicts **visible** satellite passes (satellite sunlit, observer's sky dark, above a minimum elevation) for the user's home location.
2. **Alerts** before each visible pass, with sounds of its own (synthesised on the device; §8).
3. Shows a **sky dome** (N/E/S/W compass, bright stars, constellation lines, Moon) with an **animated simulation** of the pass.
4. Tapping the satellite opens a **detail screen** with live and factual information.
5. From the detail screen, a **"Satellite's view"** button zooms out to a 3D globe (reusing overhead's 3D library) showing continents, the home point, the satellite's sub-point, ground track and coverage footprint.

Non-goals for v1: AR / IMU pointing, the full Starlink catalogue, logging, multiple observer locations.

---

## 2. Platform

- **Hardware:** M5Stack Tab5 — ESP32-P4 (dual-core RISC-V, 400 MHz, hardware FPU), ESP32-C6 for WiFi, 5" 1280×720 capacitive touch, PSRAM, SD card, speaker.
- **Toolchain:** PlatformIO + Arduino framework, **M5Unified / M5GFX**, **no LVGL** (same as overhead).
- **Concurrency:** FreeRTOS tasks, same pattern as overhead (network fetch off the UI thread).
- **Distribution:** published on M5Burner like overhead, so no baked-in credentials. WiFi and location are set on the device.

---

## 3. Reuse from overhead (do this first)

Overhead repo: `github.com/craigdianesmith-glitch/tab5-adsb-flight-tracker-cpp`

**Step 0 for the agent:** clone overhead read-only and **survey it**. Write a short `docs/REUSE.md` listing the actual files and classes for each item below. Do **not** assume names. Do **not** modify the overhead repo.

| Capability | Expected in overhead | Use in Overpass |
|---|---|---|
| WiFi scan on first boot, credentials in NVS | yes | as-is |
| Settings screen framework + NVS persistence | yes | extend with Overpass settings |
| Location setting (city search → lat/lon) | yes | as-is (add altitude if missing) |
| Background network fetch task | yes | adapt for CelesTrak |
| JSON parsing (whatever overhead uses) | yes | parse OMM JSON |
| 3D renderer / globe / camera | yes | satellite's-view screen |
| Alert sounds + playback | yes | pass alerts |
| Touch handling, buttons, sliders, fonts | yes | all screens |
| Time sync (NTP) + timezone | probably | required; see §6.1 |

**Approach for v1:** copy the needed modules into `lib/overhead_shared/` with a header comment noting the source commit hash. Extracting a proper shared library (git submodule) comes later, once both projects are stable.

---

## 4. Architecture

```
src/
  main.cpp                 boot, task creation, screen router
  app/
    ScreenRouter.*         screen stack, transitions, back navigation
    AppState.*             shared state (mutex-guarded): passes, catalogue, settings
  data/
    CatalogueFetcher.*     CelesTrak OMM JSON download → SD cache
    Catalogue.*            in-memory satellite list (elements + metadata)
    SatFacts.*             curated facts JSON loader (SD)
  astro/
    Time.*                 UTC ↔ JD, GMST
    Sgp4Wrapper.*          OMM elements → SGP4 init → TEME state at time t
    Frames.*               TEME → ECEF → topocentric (az/el/range)
    Sun.*  Moon.*          low-precision positions
    Visibility.*           Earth-shadow test, sky darkness, magnitude estimate
    PassPredictor.*        pass search + refinement
    StarCatalogue.*        compiled-in bright stars + constellation lines
  ui/
    PassListScreen.*  SkyDomeScreen.*  DetailScreen.*  GlobeScreen.*  SettingsScreen.*
    SkyProjection.*        alt/az ↔ screen XY
  app/Alerts.*             the alerts on the Tab5: sounds, banner, auto sky view (§8)
lib/alerts/                schedule, filters, quiet hours, idle rule, sound synthesis (host-tested)
lib/
  overhead_shared/         copied modules (see §3)
  sgp4/                    third-party SGP4 (see §5.2)
tools/                     host-side Python scripts that generate data headers
data/                      generated headers / SD seed files
test/                      PlatformIO native unit tests (host)
```

### Tasks

| Task | Core | Priority | Job |
|---|---|---|---|
| UI loop | 1 | high | input, drawing, ~30–60 fps |
| Net task | 0 | low | NTP, daily catalogue fetch |
| Predictor task | 0 | low | recompute passes on new data, location change, or every 6 h |
| Alert check | 1 (UI loop) | — | once a second on the UI loop: compares now with the schedule, plays the sound, shows the banner |

Shared state is guarded by a mutex. The predictor builds a new pass list off to the side and swaps the pointer in under the lock, so the UI never waits on maths.

---

## 5. Data sources

### 5.1 Orbital elements — CelesTrak GP (OMM JSON)

- Visual group (~150 bright objects, includes ISS, Tiangong, HST):
  `https://celestrak.org/NORAD/elements/gp.php?GROUP=visual&FORMAT=json`
- A single object (e.g. ISS):
  `https://celestrak.org/NORAD/elements/gp.php?CATNR=25544&FORMAT=json`
- **Use OMM JSON, not TLE.** NORAD catalogue numbers are passing 5 digits, which the TLE format can't represent.
- **Be a polite client.** Fetch at most **once per 24 h** (the data only updates every few hours), send a descriptive User-Agent (`Overpass-Tab5/<version>`), and use exponential backoff on failure. CelesTrak blocks abusive clients, and every device running the firmware hits them.
- Cache the raw JSON on SD (`/overpass/gp_visual.json`) with its fetch time. Boot from the cache when offline.
- Show the **element age** in the UI. Warn (amber) at >3 days and stale (red) at >7 days.
- Optional extra groups behind a setting (`stations`, `science`). Keep the default small.

### 5.2 SGP4 implementation

- Preferred: **Vallado's SGP4** (the reference implementation, `sgp4init` takes mean elements directly), which maps cleanly onto OMM fields: epoch, mean motion, eccentricity, inclination, RAAN, argument of perigee, mean anomaly, B*.
- Alternative: an Arduino/C++ port (e.g. `dnwrnr/sgp4`). These usually parse TLE text, so it would need a small adapter to feed elements directly.
- **Agent must check and record the licence** of whichever is chosen in `docs/LICENSES.md`. The firmware may be sold later.
- Mind the units: OMM mean motion is rev/day. SGP4 wants rad/min, and angles in radians.

### 5.3 Star catalogue (compiled in)

- Source: **Yale Bright Star Catalogue (BSC5)**, cut to **magnitude ≤ 4.5** (~900 stars).
- `tools/gen_stars.py`: download/parse BSC5 on the host → emit `data/stars.h` with `{ra_rad, dec_rad, mag, bv_index}` as `float`, plus a name table for ~40 brightest (Sirius, Vega, Capella, Polaris…).
- Colour stars from the B−V index (a bluish-white → orange ramp). Draw radius from magnitude.

### 5.4 Constellation lines

- Line data as pairs of star IDs (HIP or HR). Candidate source: **d3-celestial** data files (believed BSD-licensed, so verify). Avoid GPL sources unless the licence is acceptable for a commercial product.
- `tools/gen_constellations.py` → `data/constellations.h`, with line endpoints resolved to indices in `stars.h`.

### 5.5 Coastlines for the globe

- **Natural Earth 110m coastline** (public domain). `tools/gen_coastlines.py` simplifies it to fit memory and emits lat/lon polylines in `data/coastlines.h`.
- Check first whether overhead's 3D library already carries a land/terrain dataset, and reuse it if suitable.

### 5.6 Curated satellite facts (SD)

- `/overpass/sat_facts.json`, keyed by NORAD ID:
  ```json
  { "25544": { "name": "International Space Station", "launched": "1998-11-20",
               "operator": "NASA / Roscosmos / ESA / JAXA / CSA",
               "size": "109 m × 73 m", "mass_kg": 420000, "std_mag": -1.8,
               "facts": ["Crewed continuously since November 2000.",
                         "Orbits Earth about every 92 minutes."] } }
  ```
- Ship a seed file for ~20 popular objects. The facts must be **accurate and sourced**, so the agent should mark each one `"verify": true` until a human checks it.
- Fallback for objects not in the file: show only data derived from the elements (§7.3).

---

## 6. Astronomy maths

All on-device maths in `double` (the P4 has an FPU, and float precision isn't enough for SGP4/GMST).

### 6.1 Time
- NTP sync at boot and every 6 h. Refuse to predict (show "Waiting for time sync") until synced.
- Internally **UTC Julian Date**. Display in local time using POSIX TZ (default `GMT0BST,M3.5.0/1,M10.5.0`; reuse overhead's TZ setting if present).
- GMST from IAU 1982 formula (adequate).

### 6.2 Frames
- SGP4 output: TEME position/velocity (km, km/s).
- TEME → ECEF: rotate by GMST about Z (ignore polar motion).
- Observer: geodetic lat/lon/alt → ECEF via WGS-84.
- Topocentric SEZ/ENU → **azimuth** (from true north, clockwise), **elevation**, **range**, range-rate.

### 6.3 Sun and Moon
- Sun: low-precision Astronomical Almanac algorithm (~0.01°).
- Moon: low-precision (~0.3°) is fine. Draw it on the dome with its phase.

### 6.4 Visibility
A sample at time *t* is **visible** if all of:
1. Satellite elevation ≥ `minElevation` (default 10°).
2. Sun elevation at observer ≤ −6° (civil twilight; configurable −6/−9/−12).
3. Satellite is **sunlit**: cylindrical Earth-shadow model (enough for this; optional upgrade is a conical umbra/penumbra model).

### 6.5 Brightness estimate
```
phase angle φ = angle (sun – satellite – observer)
F(φ) = (1/π) · [ sin φ + (π − φ) · cos φ ]
mag  = std_mag − 15.75 + 2.5 · log10( range_km² / F(φ) )
```
- `std_mag` from `sat_facts.json`. If unknown, show "brightness unknown" (don't invent a value).
- Only treat a pass as alert-worthy if peak `mag ≤ maxMagnitude` (default 3.0), or always for objects on the favourites list (ISS, Tiangong by default).

### 6.6 Pass prediction
For each satellite, over a window of **now → now + 48 h**:
1. Coarse scan at 30 s steps (10 s for objects with period < 100 min near the horizon), computing elevation.
2. On a sign change of `(el − 0)`, bisect to ±1 s for **rise (AOS)** and **set (LOS)**.
3. Golden-section search between AOS and LOS for **max elevation**.
4. Within the pass, scan at 5 s steps for visibility. Record the **visible segment** start/end. It is often shorter than the pass, because the satellite enters or leaves Earth's shadow mid-pass, which the user sees as it "fading out".
5. Store a polyline of `(t, az, el, sunlit, mag)` at 5 s steps for drawing and simulation (≈100 points/pass).

```cpp
struct PassPoint { double jd; float az, el, mag; bool sunlit; };
struct Pass {
  uint32_t noradId;
  double aosJd, losJd, maxJd, visStartJd, visEndJd;
  float  maxEl, aosAz, losAz, peakMag;
  bool   visible;
  std::vector<PassPoint> track;   // in PSRAM
};
```
- Skip objects whose elements are >14 days old.
- Budget: the full 48 h run for ~150 objects should take **< 10 s** on the predictor task. Profile it and report.

---

## 7. Screens (1280 × 720 landscape)

Match overhead's visual language (fonts, colours, buttons). Dark theme with red-tinted "night mode" optional so it doesn't wreck dark adaptation outdoors.

### 7.1 Pass List (home)
- Top bar: location name, local time, element age badge, settings button (top-right, as in overhead).
- Next visible pass as a big card: satellite name, countdown, start time, direction ("NW → SE"), max elevation, peak brightness.
- Scrollable list of upcoming visible passes (48 h). Tap → Sky Dome for that pass.
- Toggle "visible only / all passes".

### 7.2 Sky Dome
- Circular all-sky chart filling the left ~720×720. Info panel on the right.
- **Projection:** azimuthal equidistant, zenith at centre, horizon at radius R: `r = R · (90° − el) / 90°`.
- **Orientation:** N at top, **E on the left**: the sky as seen *looking up* (standard sky-chart convention). Settings toggle for "E on right" (map-style). Big N/E/S/W labels and 30°/60° elevation rings.
- Layers (back → front): sky gradient keyed to sun elevation → constellation lines → stars → Moon (+ planets later) → pass track (solid where visible, dashed where in shadow or below the threshold) → satellite marker → labels.
- Stars at the **pass time**, not now (use the simulated time).
- **Simulation controls:** play/pause, speed (1×, 10×, 60×), scrub bar from AOS to LOS, "Live" button that snaps to real time when the pass is in progress.
- Satellite marker is a tap target (≥ 60 px hit area). Tap → Detail.
- **Zoom** (the user's choice, 28 Nov 2026; lib/sky/src/dome_view.h, docs/DECISIONS.md): **pinch**
  zooms the dome from 1x (the whole sky) to 4x, about the fingers; zoomed in, **one finger drags**
  to look around (at 1x a drag does nothing); a **double tap** is the whole sky again (1x, centred,
  following). The zoomed dome is the same chart magnified: the projection's radius times the zoom,
  the zenith moved so the part looked at is at the square's centre, which may go out until the
  horizon is 0.35 R from it (so the sky is never lost, and a low satellite is still centred).
  - **Follow:** while the pass plays (live, 10x, 60x, or scrubbed) the view keeps the satellite at
    its centre, exactly, frame after frame (no lag, no jitter); a drag stops it and a **Follow**
    button at the square's top right brings it back, the view gliding there in 0.4 s.
  - **Deeper stars:** the limit goes 0.625 magnitudes deeper a doubling (1.25 at 4x), to the
    catalogue's V 6.0, the stars' stamps moving half as much (faint pixels become crosses, the
    brighter discs a step bigger).
  - **Everything follows the zoom:** lines, rings, planets, the Moon (a little bigger), the pass's
    track (each 5 s piece cut in up to 4 so its curve and its shadow's dashes keep their look) and
    its labels; constellation names, rank 2 too from 2x and all from 3x.
  - **Where you are:** the horizon circle with N/E/S/W just outside it whenever it is in view (the
    letters round the square go while zoomed), fainter 15/45/75-degree rings and a cross at the
    zenith, and "2.5x  SSE, 40 deg up" (or "overhead") at the square's top left.
- **Live** is greyed outside the pass (outlined, grey words): "Live at 18:27" (its rise) before it,
  "Pass over" after; it becomes an ordinary button by itself as the pass rises, and a tap on it
  greyed does nothing.

### 7.3 Detail
- Header: name, NORAD ID, international designator, country/operator (from facts if present).
- **Live block** (updates 1 Hz, or follows simulation time if entered from a simulation): altitude, speed (km/s), range, az/el, sunlit/in shadow, estimated magnitude.
- **Orbit block** (from elements): inclination, period, apogee/perigee altitude, eccentricity, element epoch and age.
- **Facts block** from `sat_facts.json` (if present).
- Buttons: **"Satellite's view"** → Globe, **"Back to sky"**.

### 7.4 Globe — Satellite's View
- Reuse overhead's 3D renderer. Earth sphere with coastline polylines (graticule optional).
- Camera positioned at the satellite's ECEF position, looking at Earth's centre, with FOV that fits the visible Earth disc for that altitude. Pinch or slider to pull back.
- Draw: **home marker**, satellite **sub-point**, **ground track** (−1 orbit … +1 orbit), **coverage footprint** circle (horizon circle at 0° elevation), day/night terminator (nice-to-have).
- Animation follows the same simulation clock as the Sky Dome.

### 7.4a Finding a satellite (added 27 Nov 2026, the user's request)
- A search button on home (a lens, left of the settings cog): type part of a name or a
  catalogue number on the keyboard; matches list above it (names starting with it, then
  containing it, then catalogue numbers). With nothing typed it offers the ISS, Tiangong and
  Hubble. A match opens its Detail screen, and from there "Satellite's view" (7.4), so any
  satellite in the catalogue can be looked at from space, not only one making a pass.
- 7.4's view is pannable (the user's words): drag to look around from the satellite,
  pinch or a slider to pull back until the whole globe shows. Built M7, brought forward.

### 7.5 Settings (extend overhead's)
- WiFi, location, timezone (reused).
- Min elevation (5–30°), twilight threshold (−6/−9/−12°), max magnitude, favourites list.
- Alert lead times (multi-select: 15, 5, 1 min, and "at rise"), quiet hours, volume, mute, "Sky view on alerts": on
  Settings' Alerts page (built M5, §8). No sound choice: Overpass has its own two sounds.
- Data groups, manual "refresh now", element age display.
- Sky orientation (E left/right), night (red) mode.

### 7.6 Planner (added 27 Nov 2026, the user's request)
- Pick a night up to about a week ahead: dusk to dawn as a timeline, every visible pass a bar
  (its brightness, direction and the forecast cloud cover for its hour, from MET Norway).
- Filters: brightness, favourites only.
- Tap a pass: the Sky Dome for that pass, to play it through.
- "Remind me" pins a pass so it alerts even outside the automatic alert filters; unpin to undo.
- It says how far ahead it can be trusted: the elements' error grows by minutes a week out.
- Built after M4 (it uses the pass list's data). Weather: docs/DECISIONS.md.

### 7.7 Signature features (the user's choice, 27 Nov 2026)
To be as distinctive as overhead (its 3D landing view, synthesised engines, the ghost):
1. **Threads the stars.** The sky dome shows the pass against the real sky at its time, and
   says what it crosses: "passes between Vega and Deneb at 18:28:40", "rises in the WSW below
   Orion". For finding it, and for photographers.
2. **Watch it vanish.** The second the satellite enters the Earth's shadow (it fades out in
   mid-sky) is predicted, counted down on the pass card and the dome, and in the 3D views the
   Earth's shadow is drawn in space with the satellite flying into it.
3. **Sound and voice.** A soft synthesised tone that follows the pass (rising as it climbs,
   fading as it sets), a chime as it slips into shadow, and a spoken heads-up ("ISS rising in
   the west-south-west in two minutes, brightness minus one point nine"), in overhead's way
   (clips generated on the host, IMA ADPCM, no network).
Also offered and kept for later: what's below it (names under the ground track), orbital
sunrise in the view from outside.

---

## 8. Alerts

Built in M5 (28 Nov 2026); lib/alerts (pure, host-tested: test/test_alerts) and src/app/Alerts.*.

- **Schedule.** Rebuilt whenever the predictor publishes a new pass table (or the lead times or
  the brightness filter change), checked once a second on the UI loop. A pass is alerted if any of
  it is visible and its peak magnitude is at least as bright as Settings' "Brighter than mag"
  (default 3.0), or always for the favourites (ISS, Tiangong, Hubble: overpass_config.h). Unknown
  brightness: favourites only.
- **Lead times** (any of them): 15, 5 and 1 minutes before the pass can first be seen (its
  visible start), and "at rise" - that moment. Default: 5 min and at rise. An alert is keyed by
  `noradId + round(aosJd)` to the minute and the lead, matched within 2 minutes, and remembered
  across rebuilds, so a re-prediction never repeats one. One that is more than 90 s late (the
  schedule made after its time) is let go; if one pass has several due at once, only the latest
  lead sounds.
- **At each lead time:** the chime, and a banner across the top bar over whichever screen is up:
  "ISS (ZARYA) in 5 min" / "rising in the WSW, max 62°, mag -1.9" ("appears in the" when it comes
  out of the Earth's shadow already up). **At rise:** the brighter "now" sound, "ISS (ZARYA) - up
  now". The banner stays 20 s; a tap on it opens the pass's sky dome (or sends it to Live if that
  dome is up). It is painted into the screen's canvas only for its pushes (screen.h), so taking it
  down needs no redraw; the globe paints it into its own frames (screen::paintOverlay), and it sits
  above everything the sky dome draws into its pages.
- **Sky view on alerts** (Settings, on by default; the user's request): when an alert goes off with
  the Tab5 idle - on home or a globe, no finger on it and untouched for 60 s - it opens the pass's
  sky dome itself, as the tap does; with that pass's dome already up, the rise sends it to Live
  (unless touched in the last 10 s: a scrub). Anywhere else (Settings, WiFi, location or satellite
  search, details, credits) or touched lately: the banner and sound only.
- **Quiet hours** (default 23:00-07:00, whole hours, the location's time zone) and **mute** silence
  the sound only: the banner and the sky view still happen. Volume 0-100 % (M5.Speaker's master
  volume), with the two sounds to try on the Alerts page.
- **Sounds:** Overpass's own, synthesised at boot into PSRAM (lib/alerts/src/alert_sound.h): the
  chime two soft bell strikes a fifth apart (A5, E6; 0.85 s), the "now" a quick rising C major
  arpeggio in FM (1.1 s); 48 kHz mono, peak 0.7 of full scale, click-free attack, ending on 0.
  Nothing from overhead's sound engine (its licence is non-commercial), so no sync issue carried over.
- **Not built yet:** "Remind me" (§7.6: a pin forcing an alert for one pass) - the Planner's;
  the spoken heads-up (§7.7.3).

## 9. Performance and memory budgets

| Item | Budget |
|---|---|
| UI frame (Sky Dome animating) | ≤ 33 ms |
| Globe frame | ≤ 50 ms |
| Full 48 h prediction, visual group | < 10 s (background) |
| Stars + constellations (flash) | < 64 KB |
| Coastlines (flash) | < 256 KB |
| Pass tracks (PSRAM) | < 2 MB |

Precompute star unit vectors once. Per frame, only rotate by the sidereal angle (a single matrix).

---

## 10. Milestones (each ends with a working, flashable build)

**M0 — Survey and skeleton.** `docs/REUSE.md`, project builds, boots to an empty router with overhead's WiFi/location/settings working.

**M1 — ISS only, no UI polish.** Fetch ISS OMM, run SGP4, print next 48 h of passes (AOS/MAX/LOS, az/el, visible segment) to serial.
- *Acceptance:* matches **Heavens-Above** (or n2yo) for the configured location to **±10 s** on times and **±1°** on max elevation for at least 5 passes. Record the comparison in `docs/VALIDATION.md`.

**M2 — Host unit tests.** PlatformIO `native` env: SGP4 against Vallado's published test vectors, GMST, Sun position, the shadow test, the magnitude formula.

**M3 — Sky Dome.** Stars, constellations, compass, rings, pass track, simulation controls.

**M4 — Pass List + visual group + caching.** Full catalogue, SD cache, element-age badge, offline boot.

**M5 — Alerts.** Scheduler, sounds, toasts, quiet hours. (Built 28 Nov 2026, §8; plus the auto sky view.)

**M6 — Detail screen + facts file.**

**M7 — Globe / satellite's view.**

**M8 — Settings polish, night mode, M5Burner packaging.**

---

## 11. Test location

Use the location configured on the device. For host tests, use a generic Glasgow reference point (**55.8642° N, 4.2518° W, 40 m**) so no personal address goes into the repo.

---

## 12. Rules for the agent

- Don't touch the overhead repo. Copy modules and note the commit hash.
- No credentials, API keys or personal locations in the repo.
- Record every third-party source and its licence in `docs/LICENSES.md`.
- Satellite facts must be accurate. Anything not verified stays flagged `"verify": true`.
- Keep the maths in `astro/` free of Arduino/M5 dependencies so it compiles and tests on the host.
- Small, focused commits per milestone step. Flash and test on hardware at the end of each milestone.
- When something here is ambiguous, pick the simpler option, note it in `docs/DECISIONS.md`, and carry on.

---

## 13. Future ideas (not v1)

- **Point-at-sky mode** using the Tab5's IMU. It has no magnetometer, so north must be set by hand or by aligning with a known star.
- Starlink "train" detection soon after launches.
- Iridium-style flare and planet rendering.
- Shared `tab5-common` library for overhead + Overpass.
- PC/iPad port alongside overhead's.
