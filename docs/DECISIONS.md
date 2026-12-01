# Decisions

Judgement calls made while building Overpass, newest first (DESIGN.md section 12: pick the
simpler option, note it here, carry on).

## 2026-11-28: The sky dome zooms (pinch, drag, follow), and a new sky is drawn over the page's last
The user's choice, confirmed: pinch 1x-4x, one finger looks around while zoomed, a double tap is
the whole sky again, the zoomed view follows the satellite while the pass plays (a drag stops it;
a Follow button - my addition, approved - brings it back), fainter stars as it zooms, everything
on the dome following the zoom, and cues to where in the sky the view is (DESIGN.md 7.2, "Zoom").
- **A magnified chart, not a new projection.** The zoomed dome is the same azimuthal equidistant
  chart, its radius times the zoom and its zenith moved so the part looked at sits at the square's
  centre: sky::viewDome(), so every projection on the dome (the kernels', domeProject for the
  planets, Moon, track and labels) follows the zoom unchanged. Rejected: re-centring the projection
  on the view's direction (less stretch near the horizon at 4x), because the kernels' horizon cut,
  their polynomial and the track all assume the zenith at the centre, and the chart's north-up,
  rings-round-the-zenith reading is what the user knows.
- **The assembly is unchanged.** DomeRenderer::setView takes the view's dome; a zoomed one is
  drawn in coordinates with the square's centre at (1024, 1024) (the kernels' Target base moved by
  that origin), so whatever is near the square fits the kernels' 1/16-pixel int16s however far off
  the zenith is (1,300 px at 4x looking at the horizon). What projects further off can wrap, so
  prepare() keeps only stars and line pieces with both ends in a window - the square and a margin
  as long as a 4-degree piece can be (0.075 R + 16 px) - inside which no wrapped value can land
  (test_sky draws zoomed domes with only the stars allowed: 1,087 stray pixels without the window,
  0 with it). The disc and the rings near the window are worked out again per view in float
  (each run of 16 ring pieces from its own cosine and sine, so every joint is one point), and
  15/45/75-degree rings and a zenith cross added. The constructor's dome keeps its geometry built
  once in double: 1x is pixel for pixel what it was (test_sky), at +0.5% instructions a frame
  (705k against 702k: the origin's adds). tools/sky_pie_check draws half its domes zoomed and
  moved anywhere the dome lets them: assembly and C bit for bit, the host's digest the P4's.
- **Stars, zoomed:** 0.625 mag deeper a doubling (1.25 at 4x) in the catalogue's 0.05 steps, the
  stamps' thresholds moving half as much. The catalogue ends at V 6.0, so on a Bortle 5 night (5.6)
  4x reaches all of it (+0.4 real); in twilight or moonlight the whole 1.25 shows. A deeper
  catalogue (V 7: some 15,000 stars, 120 KB) would break DESIGN.md 9's 64 KB; left. Zoomed, the
  stars are projected 256 at a time and only those in the window kept, so the renderer holds 73 KB
  of internal RAM at 4x and 103 KB at 2x against 84 KB at 1x (not 127 KB with every star of V 6).
- **The view's rules** (dome_view, host-tested): the zoom clamped to [1, 4] (within 1% of 1x is
  1x); the centre within min(1.6 (1 - 1/z), 1 - 0.35/z) horizon radii of the zenith - nothing at
  1x, and the horizon never nearer the centre than 0.35 R (104 px), so a satellite 10 degrees up
  is centred at 4x and the horizon's compass letter comes into view; a pinch keeps the sky under
  the fingers (following: zooms about the satellite); following puts the centre exactly on the
  satellite each frame (no easing, so no lag at 60x), with a 0.4 s cubic ease-out glide only when
  the Follow button starts it. The satellite is interpolated between the track's 5-second points
  by direction now, not by azimuth and elevation, which curl round the zenith on a high pass (up
  to 5 degrees at 1x; plainly wrong at 4x); the panel's position comes from the same.
- **A new sky drawn over the page's last** (DomeRenderer::drawOver, PageMemory). A moving zoomed
  view needs a new model every frame, and a whole frame's fill is 720 KB of PSRAM traffic, 11.5 ms
  on the Tab5 whatever the zoom (the model in tools/dome_prof, globe_prof's plugin, confirms).
  Each page now remembers the sky drawn into it (its stars, line pieces, rings and disc, in PSRAM)
  and the screen the boxes it drew over it (labels, track pieces, Moon, marker, zoom label): the
  next frame there paints the old stars and pieces in the sky's colour (those well inside the new
  disc; the rest by filling their boxes), moves the disc's edge where it moved, fills the screen's
  boxes, then draws the new sky (a band wholly inside the disc, as zoomed bands usually are, skips
  looking at the old pieces one by one). In the cache model (tools/dome_prof; its compute plus its
  PSRAM, a setView, prepare and draw of a moved view): 4x 8.6 ms (9.8 at a 60x step) against 14.1
  drawn whole, 2x 12.2 against 15.4, 1x 12.3 against 14.4 - the PSRAM 4.9-6.9 ms against 11.5, the
  compute up 1-2.7 ms (the old pieces drawn a second time). Same pixels as drawn whole: test_sky (135 frames in three layouts, junk over the pages
  passed back as repairs, the view creeping, jumping, zooming, back to 1x, colours changing) and
  tools/sky_pie_check `over` (288 frames, assembly against C and both against whole); mutations
  (no edge move, everything taken as inside, no repairs) are caught, and one that dropped the old
  disc's test was not - that test was redundant and went. 1x benefits too: its sky's new model
  every few seconds (the sky turning) is drawn over, not whole.
- **Frame time, estimated** (not yet measured: the [dome] log's second line now says how many new
  skies were drawn over and how many whole, the zoom and whether following): a moving zoomed frame
  is the sky above (8.6 ms at 4x, 12.2 at 2x; the model put the 1x whole draw 1.6 ms over the Tab5's
  11.5, so these may be high), the M5GFX overlays (2-4 ms drawn whole at 1x, fewer in view zoomed)
  and the panel and push (2.5 ms): about 13-15 ms at 4x and 16-18 at 2x, where the most stars and
  line pieces are in view; 1x's new sky every few seconds about 17 (20 before). A view that moves
  under half a pixel isn't drawn again, and following redraws at most every 33 ms: at live speed
  and 4x a few frames a second, at 60x 30. If the Tab5 says over 16 ms, next: the PPA filling the
  repair boxes (a DMA fill writes without reading a line first), or fewer stars projected at 2x.
- **Live** is greyed outside the pass ("Live at 18:27" before its rise, "Pass over" after, overhead's
  GREYED look), its state in the panel's button key so it changes by itself at AOS and LOS; a tap on
  it greyed does nothing. **The panel's status line** "lit, but the sky is too bright or it's too
  low" (46 letters, off the screen's edge at the end of a pass) is "lit, but in a bright sky or too
  low"; static_asserts now hold every panel line at its longest (zone names up to 7 letters) to the
  space between the panel's edge and the screen's.
- Tools: tools/dome_preview (the dome's square as the screen draws it, at any zoom, following a
  pass worked out from CelesTrak elements: the kernels' sky exactly, the M5GFX overlays imitated),
  tools/dome_prof (the sky layer's frame under the P4 cache model, whole or drawn over).

## 2026-11-27: The search's orbit and elevation in RV32 assembly (-DASTRO_ASM), the C made exact first
- The user's direction: assembly for the heavy lifting. FastOrbit::positionFrom (float SGP4)
  and FastSky::elevation are lib/astro/src/fast_orbit_p4.S on the Tab5; the C stays as their
  twin (positionFromC, elevationC), what the host runs and the reference. astro::useAsm =
  false switches to the C at run time.
- **The C changed first, so the assembly could match it bit for bit** (re-validated,
  docs/VALIDATION.md): newlib's asinf became fastAsin (Cephes asinf's polynomial, 2.4 ulp),
  fmodf a wrap by floor (wrapTwoPi: exact where fmodf is), fastSinCos's reduction rounds to
  the nearest quarter turn (lrintf) and takes pi/2 off in two fused parts, and positionFrom
  lost its four double-to-float conversions a call (soft double on the P4): everything it
  reads is float, in FastOrbitConsts, products of constants (B* C4, 1.5 (3 cos^2 i - 1), ...)
  made once in init(). The drag polynomials are Horner's rule; a / r one division, not two.
- **Contraction: neither flag, the C is written so it can't apply.** Every multiply-add is an
  explicit fused one (fmaF, one fmadd.s) and no other product feeds an addition, so GCC's
  -ffp-contract (fast by default, as the Tab5 builds) has nothing to fuse. Rejected:
  -ffp-contract=off for lib/astro (platformio.ini has no per-library flags; a global one would
  change lib/globe, lib/sky and src too) and matching whatever GCC contracts (it changes with
  the compiler). The check builds the C both ways (off and fast) and both match. A bonus: the
  host's C (x86, which has no fused multiply-add to contract into) is the P4's bit for bit
  given the same constants, so the host's validations are of the device's very arithmetic.
- The assembly is the C's operations in the C's order; what differs is scheduling (the three
  angle wraps, sin M with sin/cos w, and the orientation's three sin/cos run side by side, the
  sin/cos constants live in ft0-ft11, Kepler's first step apart so its limit's sqrt runs in a
  division's shadow) and three equivalents shown exact for every input: the quadrant switch as
  a branch-free swap of bits, floorF as fcvt.w.s round-down, the eccentricity clamp as
  fmax/fmin (e is never NaN there). tools/astro_asm_check: 0 differences (VALIDATION.md).
- Speed, RV32 under qemu (instructions a call): positionFrom 1,159 before, 533 the new C,
  519 the assembly; elevation 344, 139, 130. The assembly's gain is in cycles, not
  instructions: an in-order model with the P4's latencies (FP 4, fdiv/fsqrt 14, loads 2)
  gives positionFrom 1,706 cycles before, 871 the new C, 760 the assembly (2.1 us at 360 MHz),
  elevation 484, 252, 225 (0.6 us). To be measured on the Tab5 (##A).
- What's left of the search is mostly not these: over the visual group's 48 hours on RV32,
  861M instructions before, 621M now, of which the assembly is about a quarter and findPasses'
  own double arithmetic about half (each scan step's size, the seconds-to-minutes division,
  the conversions: soft double on the P4) - the next thing to make float.
- Predictor.cpp's start-up bench ([bench] float SGP4 ..) adds each result to a volatile double: a soft-double conversion
  and addition each call, much of its 9.9 and 6.1 us. A float sink measures the calls alone.

## 2026-11-27: Stars from the SAO Star Catalog (public domain)
- Checked at the coordinator's request before asking anyone for permission: NASA's SKY2000
  takes its bright stars' positions and V from Hipparcos and Tycho (ESA, non-commercial) and
  states no rights; USNO's UCAC4 fills its bright stars from Hipparcos/Tycho-2; the SAO Star
  Catalog (1966, sold by the US Government Printing Office with no copyright notice, NASA's
  records "Public Use Permitted", J2000 edition by NASA's ADC and the USNO) is public domain
  (docs/LICENSES.md, "Sky"). lib/sky/src/stars.inc is now SAO to V 6.0: 5,054 stars, 60 IAU
  names, 41.9 KB; 53.4 KB with the constellation lines (budget 64 KB).
- SAO has no B-V, so the tint comes from the spectral type (coarse; K and M as giants), and its
  V is to 0.1 mag on the older Harvard scale. Fine for the dome and the globe's backdrop. The
  NEC (better V, measured B-V) stays a possible upgrade if its compilers and CDS say yes.

## 2026-11-27: Facts pack: Wikidata compiled in, rocket bodies by their launch
- The facts behind a tapped satellite (DESIGN.md 5.6, 7.3) come from Wikidata only (CC0,
  docs/LICENSES.md) and are compiled into the firmware (lib/facts, 32.6 KB) rather than a
  sat_facts.json on LittleFS: they change little, and a table in flash needs no parsing. The
  "verify" flags of 5.6 are replaced by provenance: every row names its Wikidata item (source).
  tools/gen_facts.py rebuilds it from CelesTrak's visual CSV; rerun when the group changes.
- An object's item is the one whose COSPAR ID (P247) or NORAD number (P377) is the object's.
  A space-station module that is part of a station is described as the station (25544 = ISS,
  Q25271, not its Zarya module; 48274 = Tiangong, not Tianhe), with the module's launch.
- A rocket body ("R/B": 91 of the 156) almost never has an item of its own. It is described
  from the payload of the same launch (the same COSPAR launch number, lowest letter that is not
  a rocket body): "Upper stage of the Zenit-2 that launched Cosmos 1833 on 18 March 1987", the
  vehicle being the payload's P375, else the rocket named in the R/B's name (STAGE_NAMES, general
  knowledge). 82 have that line; 9 whose launch has no payload in Wikidata get "Upper stage of a
  Long March 2C rocket". Country is left empty for them: a vehicle's country of origin (Zenit-2:
  Soviet Union) is not the launching state of a 2004 launch.
- storyLine is one statement turned into a line: named after (P138), out of service since
  (P730/P582/P576, past), entered service on (P729), the station's tracked module, part of a
  programme. Only 9 objects have one; nothing is composed from outside Wikidata.
- Cross-section area for the size -> standard magnitude estimate, with a quality flag: from
  dimensions (7: length x diameter, or the two largest of length/width/height, an envelope that
  overestimates open structures: the ISS's 66.4 x 94.5 m is 6,275 m^2 of mostly truss and wings),
  from mass alone (26: a sphere at 300 kg/m^3, rough: AST SpaceMobile's BlueBirds, a 64 m^2 flat
  array, come out at 3.5 m^2), or none (123). Wikidata has no sizes for the upper stages, so the
  rocket bodies have none; gen_facts.py --stage-sizes takes a table of checked stage sizes
  (AreaStageTable), but none is shipped until the sizes are taken from a citable source.

## 2026-11-27: The sky (lib/sky): stars wait on a licence; lines carry their own stars; planets fitted to Horizons
- **No star catalogue yet.** None of the brief's candidates is clearly fit for a commercial app
  (docs/LICENSES.md, "Sky"): Hipparcos and Tycho-2 are CC BY-NC (ESA licenses commercial use
  on request), HEASARC says the Yale BSC5's copyright may still be Yale's and offers it for
  research only, and the best fit, the IAU WGSN's Naked Eye Catalogue, is an extract of SIMBAD
  with no licence on the file. Per the brief (stop rather than guess) lib/sky ships an empty
  star table, and tools/gen_stars.py (reading the NEC) writes the real one only with
  --licence-cleared. Cut to V 6.0 that would be 5,012 stars in 41 KB (8 bytes each: an int16
  J2000 unit vector, V x 20, B-V x 50), 53 KB with the lines, inside DESIGN.md 9's 64 KB; the
  tests for Sirius, Vega and Polaris pass against it and are skipped while the table is empty.
- **Constellation lines carry their own end points** (757 int16 J2000 unit vectors and 743
  index pairs, 11 KB) instead of indices into the star table, so they do not wait on the
  catalogue. When there is one, the line stars are drawn by the stars; without it the renderer
  can dot the end points (tools/render_sky.cpp does).
- **J2000 to date by IAU 1976 precession** (22 arcminutes by 2026), folded into the one float
  matrix a frame that turns every star into the observer's horizon frame. Nutation (under 20
  arcseconds), aberration (20), proper motion (Arcturus about 1 arcminute since 2000) and
  refraction are left out: a dome pixel is 16 arcminutes.
- **Planets within an arcminute, 1900-2100.** Standish's elements alone leave Jupiter 10.6 and
  Saturn 13.8 arcminutes out over 1900-2050 (22 by 2100). lib/sky/fit/fit_planets.py fits each
  body's longitude, latitude and distance with a quadratic and up to 24 sine/cosine terms in
  combinations of the mean anomalies (142 terms in all, float trigonometry on the device) to JPL
  Horizons. Against Horizons' geocentric positions every 20 days 1900-2100: worst 0.18'
  (Mercury), 0.46' (Venus), 0.56' (Mars), 0.88' (Jupiter), 0.81' (Saturn). Outside 1900-2100,
  Standish's 3000 BC - 3000 AD tables without corrections. Magnitudes (Mallama and Hilton 2018)
  agree with Horizons' to 0.002 (Saturn with its rings: 0.016); Mars is up to 0.13 off for want
  of the formula's rotation and season terms.
- **The dome's projection** avoids acos: zenith angle by a polynomial arctangent (A&S 4.4.49,
  2e-8 rad), so a star costs a square root, a division and about 40 flops.

## 2026-11-27: CelesTrak's usage policy, followed; its licence still to be asked
- celestrak.org/usage-policy.php (read 27 Nov 2026, updated 16 Nov) sets operational rules,
  not a licence: download data only when it's used and once per update (GP every 2 hours;
  Overpass fetches once a day), prefer CSV (Overpass does), request compression, and
  "M2M software should immediately stop querying when it receives any non-HTTP 200
  responses and report the results to a human"; after a 500 or 503, stop for at least 15
  minutes. The fetcher now stops on any answer but 200 until the user asks again (home's
  status line says so; Settings gets "Try again"), and waits 15 minutes (doubling) when
  there is no answer at all. Compression: not yet (23 KB a day).
- Nothing on CelesTrak's pages grants or forbids commercial use, redistribution or bundling,
  of the GP data or the SATCAT (its RCS field). Before Overpass is sold, the user is to ask
  Dr T.S. Kelso (CelesTrak) about a paid app whose devices each fetch the visual group once
  a day. Many devices behind one carrier NAT can look like one heavy user: the policy asks
  such users to cache through a proxy, which a commercial release may need to run.

## 2026-11-27: Visibility by naked eye from the user's sky (the user's words), Bortle class
- A pass counts as visible when its predicted peak magnitude beats the naked-eye limit there
  and then: the sky's Bortle class (the user: "Bortle yes") gives a limiting magnitude,
  adjusted for twilight, the Moon and the satellite's height (extinction). The class comes
  from a light-pollution map built from NASA/NOAA VIIRS night lights (public domain; the
  Falchi et al. atlas is CC BY-NC, so not usable), overridable in Settings.
- A satellite's standard magnitude comes from a curated, sourced list for the popular ones,
  else from its size (a grey sphere: -26.74 - 2.5 log10(albedo x area x phase / d^2)),
  marked approximate. Sizes from CelesTrak's SATCAT RCS wait on the licence question above.
- Built 27 Nov: lib/astro gained the Moon (Astronomical Almanac low-precision series: within
  0.1 degree of Meeus 47.a, lit fraction exact) and skyLimit()/extinction(); every visible pass
  gets bestMargin and nakedEye. Settings has the class (- and +, default 5) and home lists the
  naked-eye passes ("Show all": every sunlit pass in a dark sky). Until standard magnitudes are
  sourced, every satellite but the ISS (-1.8) uses a typical 4.0 for CelesTrak's visual group,
  shown with "~". Glasgow, Bortle 5, 48 hours: 249 naked-eye passes of 574 visible. On the
  Tab5 the judgement adds 1.7 s (in float; 5.4 s in double, which doubled the search).

## 2026-11-27: Pass list highlights, provisional until brightness is known
- CelesTrak's elements carry no brightness, so a pass's magnitude is known only for satellites
  with a standard magnitude (just the ISS so far, -1.8). 577 visible passes in 48 hours is too
  many to list. Until a source of standard magnitudes is chosen (one whose licence allows a
  commercial app: open question for the user), home's highlights are the favourites (ISS,
  Tiangong, Hubble) and any other visible pass climbing 30 degrees or more; "Show all" lists
  every visible pass. The alert filter (magnitude 3, DESIGN.md 6.5) waits on the same source.
- The predictor hands its table to the UI as a shared, read-only PassTable swapped in under
  the state mutex; rows hold their names inline, so the table is one PSRAM block.

## 2026-11-27: The pass search runs in float on the Tab5 (7.5 s, was 693 s)
- Measured on the Tab5 (ESP32-P4 at 360 MHz): its FPU is single precision, so double is done
  in software: a double SGP4 step 407 us, a double look 240 us, sin() 19.5 us, sinf() 1.1 us.
  The double search took 693 s for the visual group's 48 hours (budget: 10 s).
- lib/astro/src/fast_orbit: SGP4's near-Earth model copied into float (FastOrbit), started
  from the double model's own constants (lib/sgp4 gained GetNearEarthModel, marked as an
  Overpass addition), and the observer's frame in float (FastSky). After startAt(), every
  call is float: 20.5 us a step and 6.6 us an elevation on the Tab5. Against the double
  model over 3 days: 0.38 km at worst (0.05 s along the orbit), elevations within 0.004
  degrees. Deep-space orbits (none in the visual group) keep the double search.
- The search (findPasses) reports passes that reach the minimum elevation only ("all passes"
  means all those, lit or not): lower ones can't be visible by the definition in 6.4, and
  skipping them lets it step a third of the shortest such pass near the horizon (the ISS's
  at 5 degrees lasts 6.7 minutes). Rises, sets and the visible part's edges by regula falsi,
  the peak by golden section within a step of the highest sample, visibility checked every
  10 s between the minimum-elevation crossings (a sliver under 10 s can be missed), and a
  daytime pass is never checked (the Sun moves under 4 degrees in a pass). The 5-second
  track is made only when asked for (a pass the user opens).
- The double search stays as findPassesReference, for the host's checks: against it over
  the visual group, every one of 1,684 passes reaching 10 degrees is found, rises and sets
  within 0.5 s, the peak within 1.1 s and 0.065 degrees, the visible part within 1.9 s.
- On the Tab5: 7.5 s for 156 satellites, 48 hours, 1,697 passes (577 visible).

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

## 2026-11-27: A planner (the user's request, confirmed)
- Confirmed by the user on 27 Nov 2026 as proposed: a Planner screen for a chosen night up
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

## 2026-11-27: The globe (M7): its lens, its shading, and a view from outside
(Appended at the end rather than at the top, as this was written alongside other work.)
- **A stereographic lens, not a flat perspective one.** From the ISS the Earth fills 140
  degrees of the sky. A flat (rectilinear) lens that fits that is a 159-degree wide angle: the
  edges are stretched several times over, and panning 30 degrees smeared Ireland to three times
  its width. A stereographic lens (2F tan(theta/2) from the centre) keeps shapes (it is
  conformal), draws the Earth's outline as a circle wherever the view is turned, gives the
  ground under the satellite twice the scale, and agrees with a flat lens for distant views
  (high orbits, the eye pulled back). The camera maths, touch and tests all use it.
- **Zoom** pulls the eye back along the satellite's radial line, and the lens narrows as it
  goes so the disc shrinks only to 60% of its zoom-1 size (a fixed lens would leave a dot).
- **Shading on a grid.** Shading every pixel of the disc costs about 230 P4 instructions a
  pixel (ray, land lookup, light). The Earth is shaded by rays every 4 pixels (every 2 when the
  disc is small; Style::maxEarthSamples decides) and each pixel blended from its block's four
  corners with an ordered dither: indistinguishable from per-pixel shading at 1280x720, a 16th
  of the rays, and the limb comes out antialiased. A flat-block mode (Style::blend false) halves
  the cost again for finger drags.
- **Land and sea** come from a 1-bit cube map of Natural Earth's land (6 x 256 x 256, 48 KB),
  blended between cells: no trigonometry per pixel. Coastlines are stored as int16 unit
  vectors (6 bytes a vertex) for the same reason.
- **A view from outside (the user's request, 27 Nov):** ViewMode::Chase puts the eye about
  380 km behind and above the satellite (zoom moves it out), looking at a small flat-shaded
  model of it (a body and two Sun-tracking wings, dark in the Earth's shadow) with the Earth
  turning below. Dragging takes the eye round the satellite. Coastlines, terminator, home, track
  and footprint are drawn by the same code in both modes.
- **Simulated time:** the scene is rebuilt with buildScene() at the simulated time every
  frame, not interpolated: the ground track sits on a fixed time grid and only its new end
  points are computed (one SGP4 call per 31 s of simulated time for the ISS, so two a second
  at 60x), so a rebuild is one SGP4 call for the satellite plus the Sun.

## 2026-11-27: The globe's pixel blends in PIE assembly (-DGLOBE_PIE)
- On the Tab5, expandRow565 (the block blend, dither and RGB565 pack) and lerpColumns are PIE
  assembly (lib/globe/src/globe_kernels_pie.S), four blocks of 32-bit lanes at a time; the C
  stays as their twin (expandRow565C, lerpColumnsC) and is what the host and the native tests
  run. The assembly is the C's sums exactly - 32-bit lanes, arithmetic shifts and masks, no lane
  that overflows where the C's ints don't - so its output is the C's bit for bit for every
  input, not just the renderer's, and it leans on none of the PIE manual's open questions.
- tools/globe_pie_check/run.sh checks it on the PC under qemu with the P4's PIE (rows of every
  width, odd starts, both block sizes and byte orders, extreme values; whole frames of both
  views), and COUNT=1 counts instructions: the satellite's view's Earth 19.0M -> 11.2M a frame,
  the view from outside 28.0M -> 15.8M.
- The assembly needs 16-byte aligned frame rows (the C does the blocks before the first aligned
  one, and every row of a frame that never is); the Tab5's frames are 64-byte aligned.
  globe::kernels::usePie = false switches to the C at run time.

## 2026-11-27: The globe's shading, background fill and line pixels in assembly too
(Appended at the end, beside the PIE entry above, as it was written alongside other work.)
- The user's direction: assembly for the heavy lifting. On the Tab5 the ray shading
  (shadeSpan) is scalar floating-point assembly (lib/globe/src/globe_kernels_fpu.S), the
  background fill (fill565) PIE, and the overlay's line pixels (lineSpan, which drawLine now
  hands its pixels to after clipping and set-up) floating-point assembly. Their C stays as the
  twin and reference (shadeSpanC, fill565C, lineSpanC), what the host runs; the existing
  globe::kernels::usePie = false sends all five kernels to the C, so ##K's PIE-against-C check
  of the Earth covers the shading and the fill (not the lines: ##K draws no overlay).
- **Bit for bit by spelling the floating point out.** globe_kernels.cpp is built with
  fp-contract off by a pragma in the file (no build flag, so [env:tab5], [env:native] and the
  qemu harness all get it), and fuses a multiply into an add only where it writes fma_()
  (__builtin_fmaf: fmadd.s on the P4, correctly rounded fmaf on a PC). The assembly is the same
  operations in the same order, sqrt and divide are single correctly rounded instructions
  everywhere, and there is no library call (no atan2, asin or floor in the loops), so nothing
  needed a polynomial of our own. Choosing the fusions in the source rather than reproducing
  GCC's own choices keeps the assembly's dozens of fused multiply-adds and makes the host's
  output the P4's too: test_globe's shading_gives_the_p4s_bits shades four rows of a real
  frame (hex-float parameters, test/test_globe/shade_kat.h) on the host and expects the hash
  the P4's C and its assembly both give under qemu. The rewrite of the C (colours scaled by 64
  up front, which rounding preserves exactly; a few sums regrouped) changes 0-5 pixels of a
  1280x720 frame by one RGB565 step against the old C (24 host renders, both views, four
  times of day); the line kernel's C changed none of them.
- The shading runs two rays at a time so that each one's 3-4 cycle FPU chains (Tab5 bench:
  fadd 4, fmul and fmadd 3, fdiv 6, fsqrt 7) are filled with the other's work. The land mask's
  face scale comes from max|P| so its divide starts before the face is known; the colour comes
  from tables at no land and all land (built by makeK with the shading's own fma), so only
  coastal rays do the integer blend and their colours; a pair with one ray off the Earth is
  shaded as two Earth rays with the other's glow written over it.
- tools/globe_pie_check (qemu with the P4's PIE): check shade (40,000 random spans of 0-322
  rays, cameras 1.0005-12 radii out, any orientation, every fifth with colours and constants
  far outside the renderer's), check fill (every length to 1292, every alignment), check line
  (50,000 random lines on random frames, edges, strides and byte orders), check kat, and the
  19 whole frames of both views: 0 values differ, under both readings of the PIE manual's open
  questions. Mutations of the assembly (the mixed pair, coasts, the word edge, the glow, a
  footprint flag, the lines' frame edge and full-strength test) are each caught.
- Instructions a frame under qemu (COUNT=1), the 1280x720 frame as the Tab5 draws it:
  the satellite's view's Earth 11.34M -> 8.06M, the view from outside 16.03M -> 11.55M; whole
  frames 14.38M -> 10.21M and 19.32M -> 13.80M. Shading 6.21M -> 3.81M (266 -> 163 a ray), fill
  1.16M -> 0.21M, lines 1.94M -> 0.92M. A latency model of the P4 (the figures above, one
  instruction a cycle) puts the cycles saved at about 4.2M a frame for the satellite's Earth
  (5.8 ms a core) and 5.6M for the view from outside (7.8 ms a core), and 1.4-1.5M (about 4 ms)
  for the overlay. The device decides: PSRAM misses on the frame's writes are untouched.

## 2026-11-27: The sky dome drawn by its own kernels, in assembly, straight into the panel's page (-DSKY_ASM)
(Appended at the end, as it was written alongside other work.)
- The user's direction (assembly for the heavy lifting) for the dome, which took 41.5-53 ms a
  frame in M5GFX. lib/sky/src/sky_kernels.{h,cpp} and sky_kernels_p4.S: the stars and the
  constellation lines' points projected (FPU, two points at a time), the square's background and
  the sky's disc filled (PIE, 16-byte stores), the lines and rings drawn and the stars stamped
  (scalar), each with its C twin as the reference and what the host runs; DomeRenderer puts
  them together (prepare() once a frame, draw() any part). sky::useAsm = false sends every
  kernel to the C at run time.
- **Into the panel's page, by two strides.** Pixel (x, y) of the landscape screen is
  base[x xStride + y yStride] (the Tab5 the usual way up: base = page + 1279 * 720, -720, +1;
  turned: page + 719, +720, -1; a row-major canvas: buffer, 1, width), native RGB565 (a byte swap
  for M5Canvas's order is there for the stars and done to the other colours by DomeRenderer).
  The fill runs down screen columns, which are the page's rows; the work is sorted into bands
  of 32 screen columns (32 page rows, 38 KB), each filled and then drawn on while it is in the
  cache, so the lines, rings and stars cost few PSRAM misses of their own.
- **A projection with no square root, division or arctangent.** For a unit vector the dome's
  pixels per unit of horizontal distance is acos(z) / sqrt(1 - z^2) times 2R / pi, a smooth
  function of the altitude's sine z alone on [0, 1]: a degree-6 Chebyshev interpolant (within
  3e-6) with the radius and the 1/16-pixel scale folded in, the dome's orientation folded into
  the matrix's rows. Within 0.006 px of domeProject (which the planets, the Moon and the labels
  still use) over the whole catalogue, six frames and domes (test_sky).
- **The lines' great circles cut once, not each frame.** Each segment is cut into pieces of 4
  degrees or less when the renderer is made (2,144 int16 points for 743 segments), so a frame
  projects points like stars instead of an acos, a normalisation and an atan per piece. A piece
  that crosses the horizon is cut where it crosses it: the lines now reach the horizon's ring,
  where they used to stop up to 4 degrees short.
- **Its own pixel rules, matched bit for bit by the assembly (not M5GFX's):** a line between
  1/16-pixel end points is its end pixels and one pixel per column (or row) at the centre's
  height, so it moves smoothly as the sky turns; the disc is the pixels whose centres are within
  the radius; the rings (horizon, 30 and 60 degrees up, now at their exact radii) are polygons of
  6-pixel pieces drawn by the line kernel; the stars keep SkyDomeScreen's stamps (a disc of
  radius 2-4 by magnitude, a cross, a pixel), with the faint ones' mix into the sky in 32nds
  rather than float (one RGB565 step at most). Side by side with SkyDomeScreen's M5GFX drawing
  (tools/sky_pie_check/run.sh WORK render) the two look the same.
- **Bit for bit as lib/globe and lib/astro do it:** sky_kernels.cpp sets fp-contract off by a
  pragma and fuses only where it writes fma_(); every operation in the assembly is the C's in
  the same order. tools/sky_pie_check (qemu with the P4's PIE; C built with contraction off and
  on, both readings of the PIE manual's open questions): 180 frames' stars and points and random
  int16 vectors with their edge cases (every coordinate the same), 4,000 fills in pages of every
  shape both ways up, 6,000 cases of segments and 3,000 of stars in random clips of both page
  layouts and a row-major canvas, and 48 whole domes on random screens: 0 pixels differ, and a
  dome drawn in odd slices is the same as drawn whole. The host's C gives the P4's digest of 40
  domes. Mutations (a coefficient's register, the line's centre, the fill's tail, a blend
  weight) are each caught.
- Instructions a frame under qemu (COUNT=1; Glasgow, 28 Nov 18:00 UTC, the 600 x 600 square):
  Bortle 5 (1,967 stars brighter than 5.2, 920 above the horizon, 693 line pieces) C 3.66M ->
  assembly 0.70M: the fill 2.85M -> 0.14M, all of draw() 3.24M -> 0.40M, the stars' projection
  122k -> 67k (34 a star), prepare() 0.43M -> 0.31M (0.17M of it the C that sorts into bands);
  a dark sky (3,186 stars, 1,530 up) 3.83M -> 0.82M. SkyDomeScreen's own sums with plain pixel
  writes (no M5GFX) were 4.22M.
- On the Tab5 it should be bound by the PSRAM, not the instructions (0.7M, about 2-2.5 ms): the
  square is 720 KB, 11,250 cache lines written once, about 7 ms on one core if each costs a
  ~230-cycle line fill (misses don't overlap), about half that drawn as two halves on both
  cores (draw() is const and any slicing gives the same pixels). To be measured.
- The renderer holds 84 KB at Bortle 5, 101 KB in a dark sky, through allocation functions it
  is given (malloc by default): internal RAM saves its own PSRAM misses (under a millisecond).

## The sky dome's frame on the Tab5: memory, not arithmetic, is the floor (27 Nov 2026)
Measured (50-frame means, page mode, Glasgow, Bortle 5): the sky kernels' draw of the 600 x 600
square is 11.5 ms on one core, almost all of it PSRAM traffic (each 64-byte line read in, then
written back: about 1.4 MB a frame). Tried and dropped, both measured: (1) the square split
between the two cores - 11.4 ms, no gain (the cores' PSRAM misses don't overlap); (2) a clean
background kept once in the page's layout and copied in by the PPA, unturned, while the CPU
works - 18.7 ms (the DMA moves the same 1.4 MB at the same bandwidth). So the way forward is to
touch fewer pixels a frame - erase only what the page had drawn on it two frames ago (stars,
lines, labels, the track) instead of clearing the square - not to move them faster.

## 2026-11-27: The whole prediction in float, the visibility sample and the path in assembly
(Appended at the end, as it was written alongside other work.)
- Measured on the Tab5: the full prediction (156 satellites, 48 h, brightness and the naked
  eye, Bortle 5) took 6,153 ms (+189 ms for 50 tracks), the search without brightness 1,968
  ms. Under qemu (tools/astro_asm_check `bench predict`, less `bench parse`) the prediction was
  1,061M instructions: two thirds soft double (`__muldf3` alone 375M) - per pass the Sun and
  Moon in double (moonPosition three times, about 70 software sines), per sample newlib's
  acosf, log10f and powf (its powf and logf work in double), and the search's own seconds,
  steps and conversions in double. Now 143M (assembly on; 157M the C), the search alone
  585M -> 128M.
- **Float, from one start.** FastSunMoon: astro.cpp's own Sun and Moon series in float, each
  angle's value at the window's start worked out once in double and its growth in float
  (within 7.5e-5 degrees and 4e-7 of the distance of the double ones). The search runs in
  float seconds from the window's start (1/64 s three days on); each event's Julian Date is
  worked out once. FastSky's observer frame and the step sizes are float too.
- **Brightness without libm.** The magnitude straight from the phase angle's cosine c: F =
  acos(-c) c + sqrt(1 - c^2) and one logarithm, stdMag - 2.5 log10(F 1e6 / range^2); the
  extinction's power as exp(-1.6364 ln(el + 6.08)); the elevation's sine is up / range.
  fastAcos, fastLn, fastExp and fastAtan2 are Cephes's float polynomials (public domain, as
  the sines already used): 3e-7 rad, 1.2e-7, 1.5e-7, 3e-7. Against astro.cpp's double
  magnitude(), skyLimit() and extinction(): within 0.0008 magnitudes.
- **One visibility sample** (FastSky::seen): the satellite, the Sun, the Moon and the
  observer from one turn of the Earth; whether it is seen, then its magnitude, then the
  naked-eye margin, only as far as asked.
- **The path through a pass.** Everything asked about a pass once found (its edges, peak,
  visibility every 10 s, shadow every 15 s, the track) takes its positions from PassPath:
  the float model every 60 s or less, each knot worked out when first wanted, cubic
  (Lagrange) interpolation between. Against double SGP4 over the visual group's 48 hours it
  is as close as each position worked out outright (0.21 km at worst, 0.042 km rms, both: the
  float model's own error); at 90 s and 120 s the rms grows (0.044, 0.055), so 60. Where the
  model refuses a knot (an orbit decaying), the model's own position. Model positions 295k ->
  100k (62k scan, 38k knots).
- **The scan steps further on the Earth's far side.** Beside the elevation's bound, a second:
  the satellite's direction from the Earth's centre is at angle psi from the observer's
  geodetic up and can be up only while psi < acos(h0 / r) (h0 the observer's height along up,
  r at most apogee + 50 km); psi turns at most at v / r + the Earth's rate (taken 1.2 times the
  perigee's, 2 degrees kept in hand). Scan samples 94k -> 62k.
- **Every pass reaching the minimum is refined, by a bound, not a guess.** The old test (the
  highest sample within 2 degrees of the minimum) assumed a flat top; a 200 km orbit peaks
  11 degrees above its samples 137 s apart. Now also refined when psi could have come within
  acos((h0 / r) cos m) - m of the up (m the minimum elevation) between two samples, from their
  psi and its fastest rate. Invented orbits from tools/astro_asm_check's generator, random
  observers and settings, 3 x 600 satellites, every reference pass reaching the minimum found
  (3,971, 4,026, 4,312); the old search missed 14, 19 and 6. The visual group's results are
  unchanged by it (575 more passes refined, none kept).
- **Assembly** (fast_orbit_p4.S, -DASTRO_ASM, astro::useAsm): FastSky::seen as astro_seen_f
  (the satellite's and the Sun's east-north-up chains interleaved from the one turn of the
  Earth, then only as far as the C goes) and the path's interpolation as astro_path_f, beside
  the existing astro_propagate_f and astro_elevation_f. The C is written as before so that no
  compiler can contract it (explicit fmaF, no product feeding an addition); the assembly is its
  operations in its order, bit for bit (docs/VALIDATION.md). An in-order model with the P4's
  latencies puts the sample at 20% fewer cycles than its C, the path 16%.
- **Tried and left in C: the scan's step in assembly** (astro_scan_f, with its calls to the
  SGP4 step and the elevation). Bit for bit, but 1% fewer instructions and 0.5% fewer modelled
  cycles: the step is one chain of dependent divisions, a sine and an arccosine, which GCC's
  code already runs back to back.
- **Where the time goes now** (instructions under qemu, the whole prediction): the SGP4 step
  50M (35%), the visibility sample 17M, the path 16M, the scan and the rest of findPasses 16M,
  the elevation 15M; soft double 8M (each satellite's start: the float model's constants,
  FastSunMoon's angles, GMST; the Julian Dates). The in-order model (FP 4 cycles, divide and square root 14, loads 2,
  one instruction a cycle) gives 218M cycles, 0.61 s at 360 MHz; it put the old bare search at
  2.22 s where the Tab5 measured 1.97 s, so about 0.54 s on the Tab5. (The old full prediction
  measured 2.15 cycles an instruction where the model said 1.32: if that was the soft double's
  own cost, 0.54 s stands; if the predictor task lost the core to others, up to about 1 s.)

## 2026-11-28: The globe's Earth texture: a warped cube map, 4 bytes a texel, 6.4 MB
- **What:** real colour (NASA Blue Marble NG, August 2004), relief lit by the real Sun (NOAA
  ETOPO 2022) and city lights on the night side (NASA Black Marble 2016), all public domain or
  CC0 (LICENSES.md). Format in docs/EARTH_TEXTURE.md; made by tools/gen_earth.py, looked at with
  tools/preview_earth.py beside today's flat colours.
- **Shape:** the land mask's cube faces and axes, each warped by s = x (1.2 - 0.2 x^2) (texel
  area within 1.6 times across a face instead of 5.2, no division), 512 texels a face plus a
  1-texel border sampled from the sphere (seamless bilinear without leaving the face), and a
  128 level for views from afar. One aligned uint32 a texel: RGB565 colour (ocean baked from the
  flat style's blue by depth), an 8-bit relief code into a 256-entry table of (slope along a,
  slope along b, land), 8-bit lights. 6,754,496 bytes.
- **Relief as a slope, not a height:** the device lights it with sun . t in 4 flops using the
  face's axes; a height would need the warped grid's metric per ray. Slopes shown as 5.67 m^0.75
  (m the true slope at texel scale) so that both the Highlands and the Himalaya read and flat
  land stays flat.
- **August, one month:** June and July carry the monsoon's haze over India, September the first
  Arctic snow.
- **Not decided here:** where it lives (it needs its own partition, or the app partition;
  EARTH_TEXTURE.md 9) and the device's fetch and shading (estimated at ~150 operations a ray
  for the full bilinear version, ~110 lean; to be measured).

## 2026-11-28: The globe's frame: its space left alone, its overlay drawn band by band, a block row in one call
(Appended at the end, as it was written alongside other work.)
- **Where the time went** (tools/globe_prof: the Tab5's page frame, 720 x 1280 turned, counted
  under qemu with a model of the P4's caches and its in-order latencies; the chase view, 60x):
  the Earth 14.3M cycles of work shared by the two cores (the rays' shading 7.3M, the blend 5.5M
  of which 2M was the C round the PIE: lerpColumns' and expandRow565's edges and tables, six calls
  a pixel row; the grid rows' padding 0.7M) and the overlay 2.8M on one core - but beside them
  every one of the frame's 28,800 64-byte lines read in from the PSRAM and written back each frame
  (~10.3M cycles, the two cores' misses never overlapping), and the overlay's lines read in again
  (6,400) because the frame had left the cache by then. Compute 19.9 ms a core plus memory 28.7
  ms is the 49.9 ms the Tab5 measured for the Earth: the PSRAM was the larger half.
- **Kept: the page's plain space is not written again** (globe::PageMemory). For each of a page's
  rows, which 64-byte pieces held only the space colour when the page was last drawn; the Earth
  pass fills only the space that wasn't, and notes what is space now; the overlay and GlobeScreen's
  words and buttons (markDrawn) note what they draw over; anything else writing into the pages
  (screen::pageWrites(): a flush of the canvas into all of them, pagesBegin()'s copy) makes
  GlobeScreen forget all three. Space lines filled a frame: chase 12,456 -> 4,315, satellite's view
  18,480 -> 6,683 (what is left: stars, the words, the bar's buttons over space).
- **Kept: the overlay as a list, drawn into each band right after its Earth**
  (globe::buildOverlay, drawOverlay). renderOverlay()'s geometry - the stars, the sphere's lines,
  the markers, the satellite - is worked out once into items (the line kernel's set-up, circles,
  polygons), binned by 48-row band; each core draws a band's items right after that band's Earth,
  while its 69 KB are in the cache, clipped to the band's rows (LineSpan has a band of rows now;
  the line kernel clamps each column to it, which also drops its per-pixel bounds test). The bands
  are taken by whichever core is free (an atomic counter), so core 1 makes the list while core 0
  starts; a band drawn before the list is ready has its overlay drawn once it is. Each pixel gets
  the same blends in the same order, so it is renderOverlay()'s picture exactly. Overlay lines read
  from the PSRAM: 6,400 -> ~300. A list too short (a view pulled far back, 3,600 lines) falls back
  to renderOverlay() after the bands.
- **Kept: a block row in one PIE call** (kernels::blockRow4, globe_rows4_pie, S = 4, frames up to
  736 wide - the pages): the columns of all four pixel rows at once (row r + 1's is row r's plus
  64 (bot - top): the same whole numbers, 16 x 16 multiplies and adds that never near 2^31), then
  each row's quads of blocks as globe_expand4_pie, from them. Its C twin is lerpColumnsC then
  expandRow565C, row by row. The blend 5.5M -> 4.5M cycles. The grid rows' padding now writes only
  what is outside a row's rays (0.7M -> 0).
- **Bit for bit:** 120 frames (both views, two satellites, five times, zooms 1-12, both turns,
  both byte orders, odd sizes and strides, every style switch) give the same hashes as before on
  the PC and on the P4 under qemu with the PIE on and off; drawn band by band (bands of 12-96 rows
  in random order) and with the page memory over runs of frames (three pages in turn, words drawn
  over them and moved, a page drawn over behind its back) they are the same frames again (840 more
  on each). tools/globe_pie_check: check rows4 (40,000 block rows, any int16 grid values, every
  width to 736, any alignment and stride, 1-4 rows: 22,000 through the assembly), check line with
  bands of rows, and the Tab5's page frames among check frames: 0 differ under both readings of
  the PIE manual. Mutations caught: the page memory's marks, its masks (both ends), a star's box,
  the bins (two), the block row's lerp (two), its tab and work steps, the line kernel's band clamp
  (three). test_globe: overlay_drawn_in_bands_is_the_same_picture, page_memory_keeps_the_picture.
  ##K now compares the whole frame (Earth and overlay) in both the canvas's layout and a page's.
- **The frame now** (one-core sums; the PSRAM time is the frame's either way): chase compute 17.1M
  -> 15.8M cycles, PSRAM 12.7M -> 7.4M (35.4 -> 20.6 ms); the satellite's view 12.0M -> 11.7M and
  12.4M -> 6.3M (34.5 -> 17.6 ms). Instructions (globe_pie_check COUNT=1, a page frame with its
  memory): chase 30.6M in C, 13.7M with the assembly; the satellite's view 21.2M, 10.0M. On the
  Tab5, by the model that matched today's 49.9 ms: the chase view's Earth and lines about 44 ms
  where they took about 60 (frame ~67 -> ~51 ms); the satellite's view about 35 ms where ~52.
  To be measured.
- **Memory:** EarthScratch 15.4 -> 17.4 KB (two, internal RAM, now with a PSRAM fallback); the
  overlay's list 165 KB and the three page memories 15 KB in PSRAM (counted in the model: +0.7 ms).
- **Tried and dropped:** splitting renderOverlay across the cores by clipping each to its rows
  (both would repeat all the geometry, and the overlay would still read the frame back from the
  PSRAM); one mask cached a row in the marks (a page's 1440-byte rows alternate between two
  phases: two passes instead); 64-bit masks (32 suffice to 960 pixels; half the bookkeeping, now
  ~0.6M cycles against ~5M of PSRAM time saved). Left alone: the shading (7.3M, the largest
  compute; its land lookup goes for the texture, EARTH_TEXTURE.md); the expand's quads (CPI 1.01,
  eight PIE registers leave no room for the dither in registers).
- **Next, not tried here:** the bar's buttons are drawn and their space refilled every frame (~3k
  lines over space in the satellite's view, ~3 ms); the PPA's fill (~5 ns a pixel, no read) or
  the cache's preload for the rest; the Earth texture's fetch in the satellite's view at zoom 3-4
  with level 0 misses ~28,000 lines a frame (~18 ms; level 1 ~2,500), so level 1 once rays are
  more than about a texel apart.

## 2026-11-28: The Earth texture on the device: its fetch and shading in assembly, bit for bit
(Appended at the end, as it was written alongside other work.)
- **What:** `Style::earth` (earth.bin as mapped, or a copy) gives the globe the texture's colour,
  its relief lit by the Sun, the night side's lights and the Sun's glint on water, as
  tools/preview_earth.py draws them (EARTH_TEXTURE.md 6.1 says exactly how). nullptr - no file, or
  a header this code doesn't read - is the flat look, the same bits as before: the 120 golden
  frames (both views, two satellites, zooms 1-12, every layout and style switch) hash the same on
  the PC and on the P4's C and assembly under qemu as at f695f10.
- **Kept: a kernel of its own** (shadeTexK in C, globe_shade_tex_fpu in scalar FPU assembly),
  not a branch in the flat one: the flat kernel is untouched. Its geometry, terminator, limb and
  glow are the flat kernel's, two rays at a time; then each ray's fetch and shading on its own
  (TEXTAIL), the integer work (the texels' place, the colour's blend) filling the floating point's
  waits: CPI 1.0-1.1 on every hot block in the in-order model, so what is left is instructions.
  Registers: the loop's constants reloaded each pair so fs3-fs10 can carry the rays' state; s9 and
  s10 hold 0x10001 and the relief table once a mixed pair's glow waits on the stack instead.
- **Kept: the colour's blend in one register:** `(c * 0x10001) & 0x07E0F81F` (G R B apart),
  weighted by 5-bit bilinear weights and summed (31 * 32 and 63 * 32 fit their fields), each field
  then to float: 32nds of a step, so the texels' dither averages out. The relief's and land's table
  entries blended in float with the same weights; the lights' codes as integers. Five bits of
  fraction suit all three (the warp's constants scaled to 32nds).
- **Kept: only what shows:** day (k = 1) skips the night colours and the lights, night (k = 0) the
  slope and the day blend, open water (all four codes 255) the table altogether, a lights quad of
  zeros the light. The C takes the same branches, so they are the definition, not shortcuts.
- **Kept: the glint cheap:** the reflected ray's cosine to the Sun from the row's A, R and F dotted
  with the Sun once a span (`dsi = (As + Rs u - Fs u^2) / |d|`, `sqi = 2 sqrt(D1) / |d|`), the 16th
  power out of line above the threshold only: 0.86M -> 0.55M cycles a chase frame.
- **Kept: the level per frame** from the rays' spacing on the ground nearest the eye: level 1 past
  one level-0 texel (Style::earthLevelTexels): at zoom 2 and 3, level 0 would cost 9.2 and 17.7 ms
  of PSRAM misses a frame against level 1's 1.2 and 1.6. And the lights at 3 times the gain on
  level 1 (Style::farLightsGain): its "square of the mean square root" makes a lone town 256 times
  fainter, and the night side dimmed visibly as a pinch crossed the switch. preview_earth.py keeps 1.
- **Kept: the lines fade by day** over the texture (coastlines to 0.2 of their alpha, the
  graticule to 0.5) by the shading's own terminator at each piece's middle: the 1:110m outline is
  crude against the imagery's coasts by day; at night it is what shows where the land is.
- **Kept: the source chosen at run time:** a PSRAM copy made on the first globe visit (timed in
  the log) is the default; ##X cycles PSRAM copy / flash in place / none, ##Y the switches, both
  logged with the [globe] timing lines; ##K compares C and assembly with the texture on.
- **Bit for bit:** tools/globe_pie_check shadetex (40,000 random spans: any camera, the synthetic
  textures of test/test_globe/synth_earth.h - plausible ones and wild ones, any texel word and any
  relief table, its water entry too - and the real earth.bin; every switch combination, odd
  looks), kat (flat and textured), frames (68: flat, synthetic and real, both views and levels,
  every layout): 0 differ, under both readings of the PIE manual. 32 mutations of the assembly
  (places, weights, faces, the warp, each colour path, the glint's pieces and threshold, the lights,
  the mixed pair's glow on the stack): all caught; two more were equivalent (the slope worked out
  at night, unused; a discarded mixed-pair slot's glint inputs). test_globe: the textured KAT (the P4's hash on the PC), every pixel written
  and bands agreeing with the texture, the flat look for five kinds of bad header, the level by the
  rays' spacing, each switch changing only its side of the terminator.
- **The cost** (tools/globe_prof, one-core cycles; EARTH_TEXTURE.md 7): the chase frame's shading
  7.33M -> 12.28M (+6.9 ms on two cores) and 1,727 texture lines (+1.1 ms from the PSRAM copy, +3.1
  from the flash if a flash line is 2.8 PSRAM lines); the satellite's view 4.64M -> 7.59M (+4.1 ms)
  and 2,785 lines (+1.8 / +5.0 ms). Of that: the bare texture +2.75M / +1.61M, relief +0.58M /
  +0.30M, lights +1.07M / +0.57M, glint +0.55M / +0.48M. By the model that matched the Tab5's flat
  chase frame: the chase about 58-60 ms (target ~55), the satellite's view's Earth and lines about
  52 ms (target ~50). Over: the bare texture alone is +4.9 ms in the chase. To be measured.
- **Tried and dropped:** the spread by shift and or (a multiply by 0x10001 is one instruction a
  texel less); the glint's d.sun from d (3 loads and 3 flops a ray; the row's constants: 2 flops)
  and its 16th power for every ray; keeping the four texels for the next ray (two rays share them
  only 22-32% of the time in either view: not worth eleven registers or the stack); a nearest-texel
  slope (blocky where the chase magnifies the texture ten times); a texture format with the colour
  pre-spread (6 bytes a texel: past the partition).
- **Next, not tried:** the bar's buttons refilled over space every frame (~3 ms in the satellite's
  view, 28 Nov's note) would pay for most of the texture there; the night side's colour from the
  nearest texel (its share is 6-9% of the day colour) would save about 18 instructions a night ray.

## 28 Nov 2026: the Earth texture on the Tab5, measured

The spare Tab5, ISS, "From outside" at 60x, the same session (##X cycles the source):

| Earth from | Frame | Earth and lines |
|---|---|---|
| none (flat colours) | 52 ms | 44 ms |
| the PSRAM copy | 56-57 ms | 48-49 ms |
| the flash, in place | 62 ms | 54 ms |

So the texture reads from its PSRAM copy (the default), +5 ms a frame against flat. ##Y's
four switch settings (all, no glint, no glint or lights, colour only) all measured within
about 1.5 ms of each other (55-57 ms), inside the run-to-run spread: relief, lights and
glint all stay on. ##K with the texture: 0 of 921,600 pixels differ, both views, canvas and
page layouts. Satellite view Earth and lines ~50 ms (##K). Screenshots checked: the ocean's
fine pattern is the ordered dither over ETOPO's seabed shading, no seams.

## 2026-11-28: Live clouds: NOAA's hourly infrared mosaic, a cloudiness cube on the Earth's faces
Phase A (design and host prototype; docs/CLOUDS.md, tools/clouds_fetch.py,
tools/preview_clouds.py). Nothing on the device yet.
- **Infrared, not true colour.** Only a geostationary IR composite is "the clouds now" over the
  whole Earth, night included, without swath seams; true colour (VIIRS/MODIS through GIBS) is a
  day old and day-side only. The cost: IR sees cold, not white, so the ground's own temperature
  has to be estimated (below), and night fog and low stratus show faintly or not at all.
- **NOAA GMGSI through nowCOAST's WMS, EUMETView's geostationary ring as the fallback.** GMGSI is
  hourly and under an hour late (EUMETView's 3-hourly, ~3 h late), has more contrast at the same
  size, and is a US government product with open terms (attribution requested); its Meteosat
  and Himawari parts are credited (EUMETSAT's Core image products are CC BY 4.0; JMA allows
  commercial use with credit). GIBS's geostationary layers have no Meteosat (Europe missing).
  Rejected: AWS NODD's NetCDF (7.3 MB, HDF5: a relay's input, not the device's).
- **PNG, not JPEG:** the server's JPEG is progressive (the P4's hardware decoder can't) and its
  blocks would show in the thresholds; a small inflate (PNGdec or lodepng, permissive) is
  enough for 8-bit grey.
- **Cloudiness against a local clear-surface estimate, land and sea apart, high ground taken to
  sea level.** A fixed threshold marked Australia's noon desert clear and its sea cloudy (a
  halo), and Tibet one big cloud; one estimate for land and sea together did the halo; no
  height correction did Tibet; a tight latitude cap on land left Mongolia's winter inversion
  as cloud (land's cap is 60 grey, sea's 28). The constants are clouds_fetch.py's, tuned on the
  28 Nov 02:00 frame by eye against the IR and Himawari's visible; to be revisited on other
  seasons.
- **Stored as cloudiness with headroom (0-2), not opacity:** past "opaque" the value still says
  how cold (high) the top is, which gives opaque decks a brightness and, with one sample towards
  the Sun, relief. Two 256-entry tables turn it into opacity and brightness, so the look is tuned
  on the device without new data.
- **On the Earth texture's cube (same faces, warp, border), 512 or 1024 a face, level 1 128.**
  At 512 the shading reuses the Earth fetch's indices and weights (~14 instructions); 1024 is
  visibly sharper from the ISS (clouds get edges) for ~14 more and 4.7 MB more PSRAM, and needs
  the face-by-face build (CLOUDS.md 4.5) to keep the transient memory under 2 MB. The device
  step decides on the PSRAM budget.
- **The shadow and relief sample is optional but the look:** without it cloud decks are a flat
  white sheet. ~75 instructions a ray; Style::cloudShadows.
- **Near the limb, level 1** (edge > 0.8): level 0 aliased the clouds' contrast into stairs there.
- **Night:** a faint blue-grey (0.15, 0.165, 0.20), city lights 35% through. Clouds stay lit
  ~2 degrees past the ground's terminator and take a sunset tint; a stronger tint went brown.
- **Offline:** the last map from a flash partition with its age; faded past 6 hours, off past 24.

## 28 Nov 2026: the Earth's second look - richer colours, the haze at the rim, the texture per pixel

The Tab5 showed the first look grey-blue, hazy over the whole disc and soft (the ocean (59, 103,
144) on the screen where the texture holds (30, 72, 112)). Three changes, approved together:
- **Kept: the colours regraded** (tools/gen_earth.py; earth.bin's format and version unchanged, the
  relief and lights bytes the same, every colour new: it has to be written to the Tab5's `earth`
  partition again). Land: saturation 1.3 about the luminance (was 0.92), the luminance to 0.2 (1.12
  Y / 0.2)^1.1, eased above 0.45 towards 0.78 and each channel above 0.6 towards 0.86 (sRGB 228 and
  238: snow, ice and salt never clip; deserts keep their colour). Ocean: (30, 104, 150) at 0 m,
  (18, 70, 128) at 1,000 m, (10, 44, 100) at 5,000 m (was 44, 101, 138 / 36, 85, 127 / 26, 64,
  104), ETOPO's depth as before. Texture's land median luminance the same (67), its saturation
  0.44 -> 0.71; the sea's 0.73 -> 0.87.
- **Kept: the texels sharpened** (an unsharp mask of 0.8, 3 x 3 binomial, each level on its own
  grid, the ring past the border feeding it): bilinear magnification ten times over in the view
  from outside softens every edge; data only, no cost on the Tab5. 0.5 and 1.0 compared: 1.0
  crisper but haloes round snow; 0.03% of land texels reach 255 in a channel (edges of snow).
- **Kept: a hashed dither** for the RGB565 rounding in place of the 4 x 4 ordered one: magnified,
  the ordered pattern was a regular mesh across the ocean (visible in the Tab5's screenshots);
  the hash reads as a faint mottle. No dither banded the slow ocean gradients.
- **Kept: the haze at the rim** (the textured kernel only; the flat look is bit for bit as
  before: the 120 golden frames hash the same on the PC, the P4's C and its assembly). The haze
  edge^12 / 2 and the darkening (1 - 0.25 edge^4) where the flat colours have edge^3 / 2 and
  (1 - 0.3 edge^2): the disc's middle clear, the rim bright as before. edge^3, ^8 and ^16 (with
  0.3, 0.15 and 0.2 darkening) compared on the ISS's view and from outside: ^8 still veiled the
  outer third, ^16 left the view from outside clear to the horizon (unlike the real one).
  TexParams::haze and limbDark. +2 multiplies a ray.
- **Kept: the texture's lightness per pixel** (EARTH_TEXTURE.md 6.2; kernels::detailBlocks, C and
  scalar RV32 assembly bit for bit, globe_kernels_detail.S). Where a block's texels are smaller
  than Style::earthDetailPx (2) pixels, its pixels are drawn again: the blend plus (the texture's
  green bilinear at the pixel - the rays' green blended) times the rays' share of the texture,
  into green and half into red and blue. The rays hand it each its place, green, face and share
  (TexRay, written by the shading kernel). Prototyped first on the PC against every-pixel shading
  (mean error over the pixels that differ, 4 scenes): per-pixel colour bilinear 1.9-3.5, the
  same in luminance only 2.5-3.9 (looks the same: kept, a quarter of the work), green as the
  luminance the same again, against 3.2-5.5 without; nearest texels and linear along one axis
  (2.6-4.6) blocky; per 2 x 2 pixels (2.6-4.4) blocky at the rim.
- **The cost, and why 2 pixels** (tools/globe_prof, the page frames, compute / 2 + PSRAM +
  texture, EARTH_TEXTURE.md 7.1): before -> after, the Earth and lines, from outside / the
  satellite's view: at dusk (the frames of all the earlier entries) 59.0 -> 63.5 and 39.0 -> 45.6
  ms; at noon (80 minutes on, every block by day: the worst) 54.7 -> 64.0 and 37.3 -> 47.3 ms, so
  +9.3 and +10.0 ms against the budget of about +10. At 4 pixels (every texel the rays miss) noon
  is +18.2 and +19.2 ms (2.5: +11.3, +12.3; 3: +13.6, +14.7). The limb and TexRay are +1.3 / +0.7 ms
  of it. At 2 pixels the rim's blockiness goes (most of what was visible); the band of 2-4 pixel
  texels inside it stays the rays'. The scalar kernel is about 58 instructions a pixel (75 cycles
  with a block row's set-up); a block's test about 25 instructions over every block on the Earth.
- **Bit for bit:** tools/globe_pie_check detail (40,000 calls: random blocks on the synthetic
  textures, plausible and wild, and the real earth.bin; any place, green and share; the columns
  in both layouts, the renderer's values and extremes, about a third of the pixels clamped; 1-4
  rows from any row; both byte orders), shadetex with and without TexRay (each field compared),
  rows4 (and the columns blockRow4 leaves, which detail reads), kat (the textured hash now with
  the TexRay: 0x03dbd799), frames (82: 14 more with the detail everywhere, at 8 px and off, in
  pages and wide frames, synthetic and real): 0 differ under both readings of the PIE manual.
  Mutations: 17 of the new assembly (the detail's shifts, clamp, swap, row and texel steps, the
  TexRay's place, share, footprint, face and the mixed pair's none, the haze's power and
  darkening): all caught. test_globe: the detail with no share is the blend exactly (pages' and
  wide frames' columns), only its own blocks change; only the rim at 4 px in the ISS's view, the
  day side only from far out.
- **Memory:** EarthScratch 17.4 -> 23.7 KB (each ray's TexRay, 8 bytes, for 322 columns in two
  rows; 16 blocks' set-up): two of them in internal RAM, as before with the PSRAM fallback.
- **Tried and dropped:** nearest texels below 1 or 2 pixels and bilinear above (saves under 5%:
  most blocks' texels are 1-4 pixels); a per-row set-up precomputed in C (as much C as asm saved);
  the per-ray share's multiplies at the end of the ray (20 cycles of waiting: moved into the
  colour's shadow, 1.37M -> 0.94M cycles).
- **Next, not tried:** the detail's arithmetic in PIE (the scalar gathers the four texels; the
  lerps, the detail and the pack eight pixels at a time, or the detail folded into blockRow4's
  blend): perhaps half the cycles, which would pay for 4 pixels. On the Tab5: the look in both
  views by day and night, the frame times by ##X/##Y, and whether 2 pixels is enough.

## 2026-11-28: Live clouds, phase B: the device's data side (lib/clouds, CloudData)
docs/CLOUDS.md 10 has what was built and the measurements. Not yet shaded: lib/globe gets the
map's pointer next.
- **512 a face (with level 1, 128), from a 2048 x 1024 PNG.** 1.69 MB a map against 6.4 MB at
  1024; two maps are held (the one in use and the one being built), so 1024 would need 12.8 MB
  beside the Earth's 6.4 MB copy and the frame buffers. 1024 stays an option (the face-by-face
  build, CLOUDS.md 4.5).
- **Our own inflate, not PNGdec or lodepng.** About 300 lines, no licence to carry, and shaped for
  the job: a grey PNG is inflated straight into the image buffer (one filter byte a row more)
  and unfiltered down in place, so the decode needs 10 KB of scratch and copies nothing; other
  colour types (EUMETView's RGB) through a 64 KB window. Checked on synthetic PNGs of every
  colour type, filter and block type (Pillow's grey), on broken ones, and on the real frames.
- **The cloudiness rounded to 8 bits before the cube's samples; 11-bit fixed-point bilinear.**
  The image is turned into its cloudiness in place (2 MB, not 8 for floats); the cost is that 8%
  of texels are 1 out from clouds_fetch.py's float result (invisible: one step in 255 of
  cloudiness). The test's tolerance is stated in test/test_clouds.
- **lib/globe's land mask included a second time** (48 KB of flash) rather than through
  landCoverage(): the Python's land test is a float bilinear, the kernel's an 8-bit fixed point
  one, and the float one matches it but for one pixel in two million. lib/globe is untouched.
- **The elevation grid as 259 KB of const bytes** (tools/gen_cloud_elev.py; a 605 KB .inc): read
  in place from the flash, no copy.
- **The build on the net task, not a task of its own.** It runs between the net task's jobs
  (priority 1, core 0, under the globe's worker at 2), yields a tick every 50 ms for the idle
  task, and holds the WiFi for nothing (the radio's turn is held only for each request). About
  3.7 s a build on the P4, estimated (CLOUDS.md 10): to be measured.
- **A double buffer and one atomic pointer; a retired buffer is reused only 5 s after the swap**
  (in practice an hour later), so the renderer never sees a map change under it.
- **The flash cache: the map itself, its CRC in the header** (bytes 52-55, which clouds_fetch.py
  leaves 0), 8 sectors a second while the globe is off screen, the header's sector erased first
  and written last; at most every 3 hours of frame time. The partition is 0x1A0000 at 0xDC0000;
  640 KB of the flash is still free.
- **The schedule as plain C++ (clouds::Schedule), host-tested.** Failures count once a check
  (retries that run into the next hour don't count again); a source offering only a frame over
  3 hours old counts as failed, so the fallback comes in when NOAA's mosaic stalls as well as
  when it can't be reached; the PNG is asked for with TIME= the frame the 2 x 1 check saw.
- **Not tried yet:** PIE assembly for the cube's bilinear and the cloudiness pass (the C is about
  33 instructions a sample, 6.5 M samples), the polar faces' 8-fold symmetry. Worth it if the
  Tab5's build time (step 6 of CLOUDS.md 10's checks) hurts the globe.

## 2026-11-28: Live clouds, phase C: shaded over the Earth texture, in C and assembly bit for bit
docs/CLOUDS.md 11 has what was built, the costs and the checks. The Tab5 was away: everything here
is modelled and checked under qemu.
- **In the textured kernel, on the texture's own fetch.** The cloud map's level with the texture
  level's N is indexed by the texture fetch's place and 5-bit weights (4 bytes, 7 integer
  operations; in the assembly a cloud byte is at its texture word's address / 4 + a per-face delta).
  Opacity and brightness from one table of 256 (opacity, brightness) pairs, filled once before any
  core draws. After the ground's colour and the glint, before the lights (dimmed to 1 - 0.65 A) and
  the limb, as tools/preview_clouds.py draws them.
- **Kept: three kernels from one macro** (SHADETEX: the texture alone, + clouds, + shadows), not
  run-time branches in one: the texture-only kernel is the same instructions as before (checked by
  disassembly), so no clouds costs nothing, and each cloud kernel carries only what it uses.
- **Kept: the far rays by their spacing on the ground, not by edge > 0.8.** CLOUDS.md 6.3's rule
  fits the satellite's view's rim but took most of the view from outside to level 1 and blurred its
  middle distance, where the rays are still close on the ground. `tn^2 > K (1 - edge)`, K per frame
  from Style::cloudFarTexels (1.5): the same clean rim in the satellite's view (1, 1.5 and 2 texels
  compared; 3 shows stairs), level 0 out to the last stretch before the horizon from outside. Two
  multiplies a ray, and the tails' test is a flag.
- **Kept: no opacity below v 5** (the table's entries 0: under half a percent, a veil no one sees):
  a third or more of the rays then skip the cloud's colour.
- **Kept: two shortcuts that are the formula's own values**: the Sun high on the cloud (sd past where
  kc, the brightness and the warmth all saturate, with 0.01 in sd to spare) and the tops unlit (kc's
  t not above 0). -1.2 ms from outside at noon; the known-answer hash unchanged by each.
- **Kept: the ground's share for the per-pixel detail times 1 - A**, so a cloud isn't sharpened into
  ground detail (blocks under thick cloud fail the detail's test: the detail gets cheaper with
  clouds, -1.0M to -1.5M cycles at noon).
- **Kept: the shadows and relief as Style::cloudShadows, off by default.** They are the look of
  CLOUDS.md 6.2 (decks with texture at a low Sun, shadows beside the clouds), but +4.5 to +9 ms a
  frame by the model (a second face, divide and warp a lit ray). ##L turns them on to see them on
  the Tab5. The offset is H / sd while H <= M sd, else M (the prototype's min(H / sd, M / sin z) but
  for the sin z there, which saves a square root).
- **Kept: the cloud map taken once a frame, before its bands start**; past 6 hours it fades (opacity
  to 0.4 at 24 hours), past 24 none; the label "Clouds 02:00 UTC, NOAA" ("7 h old" past 3 hours,
  amber past 6) under the satellite's lines when clouds are drawn. Settings' "Live clouds" (GLOBE,
  on by default) off also stops the fetches and the cache writes. ##L: on, shadows, off.
- **Kept: GlobeScreen's two landscape frames (3.7 MB) only when needed** - no page mode, or ##K's
  canvas-layout check (taken and given back) - not from the globe's first visit on. The PSRAM's big
  buffers with the globe open in page mode: the Earth's copy 6.75 MB, the clouds 3.64 MB held (two
  maps and the land bits; +3.0 MB while a map is built, 6.6 MB at the peak), the three DPI pages 5.53
  MB, the screen's canvas 1.84 MB: 17.8 MB of the 32 (20.8 during a build), against 21.5 (24.4) with
  the frames held as before.
- **The cost** (tools/globe_prof, the page frames; the Earth and lines on the Tab5 by the model):
  from outside 63.5 -> 70.6 ms at dusk, 64.0 -> 67.0 at noon; the satellite's view 45.6 -> 48.2 and
  47.3 -> 47.8; with the shadows 78.4, 75.8, 52.4, 52.3. Over the budget at dusk from outside: there
  most cloudy rays are in the twilight band and take the whole formula (about 52 instructions).
- **Bit for bit:** tools/globe_pie_check with the real texture and map, both readings of the PIE
  manual: shadetex 60,000 spans (three in four with clouds, half of those with shadows; synthetic
  maps plausible and wild, the real one; any far rule, gain and odd look), kat (the clouds' hash
  0x5ac6e58c on the PC's C, the P4's C and the assembly), frames (the 82 without clouds hash as
  before; 82 more with them): 0 differ. 90 mutations of the new assembly: 87 caught, 3 equivalent by
  construction (two early-outs where the table is 0 anyway; kc = 0 down the between-path). One
  survivor showed the high-Sun shortcut's cb = ((1 - min) + min) TB was 1 TB for every look:
  TexParams gained cloudDiffuseMax (1 by default, the same bits) so that the odd looks reach it, and
  it is caught.
- **Tried and dropped:** edge > 0.8 for the far rays (above); the opacity's gain folded into the
  table (it would need a table built per frame, by one core, before the bands).
- **Next, not tried:** the cloud's light by sd from a per-frame table (about -1.5 ms at dusk from
  outside); the per-pixel detail's arithmetic in PIE (no 32 x 32 vector multiply: (g - y) m split
  into 16-bit halves; the gather stays scalar); 1024 a face (CLOUDS.md 4.5).

## 28 Nov 2026: two independent reviews of e594a24^..0833021

Device side (page mode, bands, PageMemory, EarthData, CloudData) and maths side (lib/globe,
lib/clouds, gen_earth.py, the specs), each by a reviewer that hadn't seen the work. Neither
found a crash, memory corruption, out-of-bounds write or race; the maths review ran ~3,500
random frames under ASan/UBSan with bounds asserts on every texel fetch, qemu C-vs-assembly
on new seeds, and 60,000 mutated PNGs. Fixed (eb5d46b and the commit after): the flip redraw,
a 1.8 MB sprite made every frame by setColorDepth(), the rotation probe's stray dots, page
mode after the PPA is given up, the Earth texture's SHA-256 checked on its copy, the cloud
cache held for the dome and backing off after a failed write, ##D/E/F with no pass; the far
level's 48 brightest light texels capped at code 155 so 0.9 x farLightsGain (2.7) can't clip
them (earth.bin payload 5cb18ad2..., level 0 unchanged); texLevel refuses a warp whose
C0 + C1 isn't 1 (or isn't finite); two doc errors (the relief's sign, the 4096 land mask).
Left: the globe's non-page fallback can hold the PPA mutex across a flip (2 s time-out, then
the CPU pushes for the rest of the boot) - only without page mode.

## 28 Nov 2026: the night believable, the clouds' twilight from a table, the shading's set-up once a band
The Tab5 was away: everything here is modelled (tools/globe_prof) and checked under qemu.
- **Kept: a dark night with the texture** (EARTH_TEXTURE.md 6.3 has the values; the flat colours are
  bit for bit as before: test_globe's golden frames, render_globe's flat frame byte-identical). The
  night side was a grey-blue wash on the Tab5 (sea (26, 42, 56), clouds (40, 45, 55)): the flat
  colours' night, the day colour's trace, the footprint's full lift and a light cloud deck under the
  towns. Now a moonless navy sea ((5, 12, 27) on the screen), charcoal land a shade above it with a
  faint trace of the day's colours (deserts, snow and coasts read), the rim and the glow past it at
  0.06 of their day light (0.22, 0.18), the footprint's outline at half its alpha by night (with the
  texture; Style::footprintNightAlpha), clouds at night faint and cool (0.048, 0.054, 0.074), the
  towns' light 50% through them (35%), and the clouds lit a little further past the ground's
  terminator (0.055 in sd, 0.04) so the twilight decks keep their warm tan against the darker night.
  Previews before/after: the scratchpad's night/ folder (glasgow_night, cairo_night, tokyo_night,
  europe_dusk, chase_night, chase_dusk, glasgow_noon; tools/render_globe gained chase_night and
  chase_dusk). Tuned by eye with a host-only hook (globe.cpp, -DGLOBE_TUNE: GT_* in the environment).
- **Kept: the lights' curve ql (0.15 + 0.85 ql)** in place of ql^2 (+3 instructions a lit ray): the
  fainter towns lifted. 0.35 lit the whole of France as a veil from outside. "Roll off, never clip":
  the curve lifts level 1's capped code 155 from 0.369 to 0.406, so level 1's gain is held to 2.47
  (not 2.7) to keep its lg at 1 (test_globe: every texel at its brightest, green within the lights'
  colour at full scale on both levels).
- **Tried and dropped: the footprint's lift by k** (full by day, a quarter by night): branchless it
  was +6 instructions on every footprint ray (+0.4 ms at noon from outside); with a branch on full day,
  +0.36M cycles at dusk. Kept: the textured look's lift a quarter of the flat one's always (constants,
  no cost); its x1.07 still marks the footprint by day (chase_scotland, chase_alps compared).
- **Kept: the clouds' light by the Sun's height from a table** (CLOUDS.md 11.7; kernels::CloudLight):
  P = kc D X and N = (1 - kc) night at the middle of 512 steps across the twilight band, cc = cb P + N;
  the ray's place t = sd scale + off also decides the high-Sun and night shortcuts (no csdHi or kc
  test). A twilight cloudy ray ~52 -> 27 instructions, a night one 21 -> 16. 128 and 256 steps showed
  faint bands across a twilight deck from outside (2.2 and 1.1 of 255 off the formula), 512 (0.55) is
  as smooth as the formula; linear interpolation of 128 would have cost 14 of the 26 instructions
  saved. One table for all bands (16 KB, internal RAM), made when the look changes (its constants'
  bits the key: in practice once): globe::prepareEarth() before a frame's bands (GlobeScreen calls it,
  single-threaded), renderEarth() itself when one band is drawn at a time. Per-scratch tables were
  the other way (no new API) but 2 x 16 KB of internal RAM.
- **Found by tools/globe_pie_check: the shadows' sample on its old test.** It was taken where kc's t
  > 0 while the colour now tests the table's place: on a boundary ray the assembly's relief read the
  sample of the ray before (3 values in 3.6M rays, real texture and map, shadows on). Both now test
  t > 0 (C and assembly), so the lit colours always have their own sample.
- **Kept: the shading's set-up once a band** (kernels::ShadePrep, prepareShade, shadeRow): makeK and
  makeTexK (some 800 instructions) were made for every span; now once a band, each span setting only
  its row's and its own fields (A, eA, v2, u0, du, the glint's A.sun). The same bits (test_globe:
  shade_row_is_shade_span, flat, textured and clouds; the frames' hashes unchanged). -0.26M cycles a
  frame from outside (-0.4 ms on the Tab5), -0.13M in the satellite's view.
- **The cost** (tools/globe_prof, page frames, the Earth and lines on the Tab5 by the model; clouds the
  28 Nov 02:00 NOAA map at 512): before -> after, no clouds / clouds:

  | | from outside | satellite's view |
  |---|---|---|
  | dusk | 63.5 -> 63.4 / 70.7 -> 68.8 | 45.6 -> 45.5 / 48.2 -> 47.3 |
  | noon | 64.0 -> 63.8 / 67.1 -> 66.8 | 47.3 -> 47.2 / 47.8 -> 47.8 |
  | night (12 min on, over the Gulf) | 60.2 -> 60.1 / 65.1 -> 64.6 | 40.5 -> 40.5 / 43.4 -> 43.2 |

  The clouds' extra from outside at dusk 7.2 -> 5.4 ms (-1.8, the 1.5 hoped for); the night look's
  lights' curve +0.1 to +0.3 ms, paid for by the set-up's -0.4.
- **Bit for bit:** tools/globe_pie_check with the real texture and map, both readings of the PIE
  manual: shadetex 60,000 spans (odd looks now also vary every night knob; the clouds' table made for
  each look, any terminator), kat (textured 0x04eaf4b5, clouds 0xef6a268c: C on the PC, the P4's C and
  the assembly; the flat 0x91282c44 unchanged), frames 164: 0 differ. Mutations of the new assembly: 34
  tried (the table's place and its scale and offset, the decision's two compares each way round, the
  entry's index, rounding and address and each of its six loads, cc, the night colour, the lights'
  curve, the shadows' new test, the new offsets): 32 caught, 2 differ only when the place is exactly 0
  or exactly 512 (fle for flt at either end), which 60,000 random spans never met. test_globe: shade_row_is_shade_span, cloud_light_matches_the_formula (within 0.6 of 255
  for every brightness; made once a look), textured_night_is_dark_and_its_lights_roll_off.
- **Looked at, not done (next):** globe_line_fpu (the lines' pixels) runs at CPI 1.70 - 1.66M cycles
  from outside, 1.0M in the satellite's view - its per-pixel float chain (fadd, fmin, fsub, flt; fmadd,
  fcvt) waits ~18 cycles a pixel: computing the next pixel's alpha under this one's blend would save
  perhaps 0.5M cycles (~0.7 ms); earthDetail's block tests in C (1.2-1.5M cycles, ~25 instructions a
  block over every block on the Earth); the clouds' opacity gain folded into a per-look copy of their
  table (3 instructions a cloudy ray, the same bits).

## 28 Nov 2026: the bar's buttons and Back as the page's covers (globe::setCovers)
GlobeScreen marked its buttons in the page memory and painted them whole every frame, so the Earth
pass refilled the space under them and the canvas drew them again: about 2,400 64-byte lines for the
paint and 2,400 for the refill a frame in the satellite's view, which tools/globe_prof (marking
generous boxes, drawing nothing) had never shown. Now (lib/globe PageMemory, GlobeScreen):
- **Kept: covers.** The owner declares its opaque buttons before the bands - rounded rectangles
  exactly as M5GFX's fillRoundRect fills them (test_globe's cover_columns_are_m5gfx_round_rects
  checks every radius 0-31 against its loop, copied verbatim), each with a key for its look (index
  and on/off). One cover a frame row: a turned page's row is a screen column, so a bar side by side
  is fine; an unturned frame refuses the bar and the owner draws as before. The frame never changes a
  cover's pixels: space is filled only either side of it (`clean` now means the pixels outside the
  row's cover are space, so the pieces across a button's edge aren't refilled every frame); the
  Earth's blocks wholly under it are not drawn, those cut by its edges drawn with its pixels saved
  and put back (4- and 2-pixel block rows, the quick style, the texture's detail); the overlay's
  stars, circles and polygons skip its pixels, its lines (the assembly kernel) have the pixels they
  can reach saved and put back (2 pixels' margin; a save that overflows marks the row for a repaint).
  The owner paints a cover again only over the screen columns the page doesn't hold (its own words
  over it through markDrawn - the Home label across the bar -, a new key, a cover moved, come or gone,
  a forget), through the canvas's clip: M5GFX's fillRoundRect and drawString (Font0) write exactly
  their unclipped pixels inside a clip and nothing outside (read in the pinned source).
- **The cost** (tools/globe_prof now paints Back and the bar into the page: BAR cover | repaint; the
  same page hash both ways in all 12 frames): Earth and lines, the bar repainted -> covers, with the
  day's other changes in both: the satellite's view 48.1 -> 43.2 (dusk), 49.8 -> 44.9 (noon), 43.0
  -> 38.4 (night) ms without clouds, 49.8 -> 45.0, 50.3 -> 45.5, 45.8 -> 41.1 with them; from outside
  67.2 -> 63.8, 67.5 -> 63.8, 63.8 -> 60.1 and 72.6 -> 69.2, 70.6 -> 66.9, 68.3 -> 64.6. In the
  satellite's view the bar now costs no line at all; from outside the Earth's lines at the buttons'
  edges are still written. Leaving out the blocks wholly under a button is about 1 ms of it from
  outside (64.8 -> 63.9). Compute about flat (+0.35 ms from outside).
- **Tried and dropped:** marking a whole box for repaint whenever a line touched a button (from
  outside 250-550 of the 1,054 button columns were repainted every frame); the lines' save in double
  precision (software on the P4: twice the compute); covers with 2r = w or h (M5GFX's corners overlap
  there: refused).
- **Bit for bit:** test_globe covers_keep_the_picture (60 frames over three pages against the same
  frames drawn the old way: both views, the Earth under the bar and not, stars, quick and full styles,
  steps 0/2/3/4, the texture's detail, random bands, the overlay banded and whole, keys toggling, the
  Home label across the bar, a forget, turn 1 to 3 with the memory kept, covers gone and moved; frames
  with the buttons unchanged repaint exactly the label's columns, a repeated frame nothing),
  covers_keep_the_picture_unturned; 13 mutations of the library's cover code, all caught (the two
  resets in setCovers back each other up: either alone is not caught, both are). globe_pie_check's
  frames are drawn without page memory and hash as before.
- **Memory:** each page memory +3.3 KB of PSRAM; on the P4 drawSpaceAndEarth's frame 2,544 bytes and
  drawItem's 1,312 (the worker's and the loop task's stacks are 8 KB: the deepest path, the whole
  overlay's fallback on the loop task, about 3.8 KB inside lib/globe).
- **On the Tab5:** the buttons' corners and edges from outside with the Earth under the bar, the Home
  label crossing the bar, a tap on a speed or a view, the Tab5 turned over; a `##S` screenshot against
  a frame drawn the old way; the `[globe]` timings; the two tasks' stack high-water marks.

## 28 Nov 2026: the lines' pixels pipelined (globe_line_fpu)
The line kernel (the overlay's coastlines, graticule, footprint and track) ran at CPI 1.70 in the
model: each pixel's float chain (j + 1, fmin, fmax, fsub, the cov > 0 test; fmadd, fcvt) waited about
18 cycles with nothing to fill it, columns of two or three pixels each.
- **Kept: a column's two or three pixels at once, the next column's set-up under their blends**
  (.Lb2, .Lb3; the general columns - an end pixel at a = 0, one pixel, more than three, the line's end
  - hand theirs to the same body, an end at a = 0 swapped for an inside pixel or a dummy on the stack,
  so no pixel the C leaves alone is written); the empty columns before the first with pixels walked by
  a light loop, the line ended at the first empty one after them (yc is monotonic in i: the columns
  with pixels are one run); two copies, with min(a, 32) for lines whose inside pixels reach 32 (the
  satellite's marker at alpha 1) and without. The old pixel-by-pixel loop stays for frames kept high
  byte first and for non-finite or negative inputs. Every other road to lineSpanC's values is argued
  in the routine's header (the clamps before the floor, the end pixels' cov, inside pixels at cov 1,
  blend565 at 32 = the colour over all 2^32 pairs, the cov > 0 test implied by alpha >= 0).
- **The cost** (tools/globe_prof, globe_line_fpu): from outside 1.66M -> 0.79M cycles at dusk, 0.89M
  -> 0.43M at noon; the satellite's view 1.35M -> 0.68M and 1.00M -> 0.53M; CPI 1.70 -> 1.05-1.08: the
  Earth and lines -0.7 to -1.2 ms. A two-pixel column is 52 cycles (51 instructions), three 64.
- **Bit for bit:** globe_pie_check's line check gained odd inputs (alpha32 and hw at and past their
  bounds, NaN and infinities in y0, xoff and slope, slopes past 2^31 a column) and a wrapper that
  watches the callee-saved registers (a forgotten fs0 restore once showed only as the check's random
  stream going wrong); seeds 5, 1, 0x9e3779b9, 77 and 12345 at 200,000 lines each, both readings of
  the PIE manual, the frames with the real texture and map: 0 differ, the profile's frame hashes
  unchanged. Mutations: 59, 58 caught (53 by pixels, 4 of those only by the register watch, 5 by a
  crash); the survivor blends inside pixels at a = 0, which blend565 leaves as they were.
- **Left:** frames kept high byte first (the canvas layout without page mode) still take the old loop;
  the check compares memory, so a write of an unchanged pixel would not show - the "never write what
  the C leaves" rule rests on the code's argument.

## 28 Nov 2026: the day's frame, all four together (tools/globe_prof, page frames, the bar painted)
Earth and lines on the Tab5 by the model, ms. Before: b59f8db with Back and the bar painted as
GlobeScreen painted them (the old harness drew no bar; its cost added from the repaint run). After:
the night, the clouds' light table, the shading's set-up once a band, the covers and the line kernel.

| | satellite's view, no clouds / clouds | from outside, no clouds / clouds |
|---|---|---|
| dusk | 48.2 -> 42.3 / 50.7 -> 44.0 | 67.3 -> 62.6 / 74.5 -> 68.0 |
| noon | 49.9 -> 44.3 / 50.3 -> 44.9 | 67.7 -> 63.2 / 70.9 -> 66.3 |
| night | 43.0 -> 37.6 / 46.0 -> 40.4 | 63.9 -> 59.3 / 68.8 -> 63.8 |

globe_pie_check on the merged tree: PASS, both readings (kat 0x91282c44 / 0x04eaf4b5 / 0xef6a268c, 164
frames 0 differ); test_globe 96 of 97 (1 skipped); pio run -e tab5: firmware.bin 2,844,784 bytes.

## 28 Nov 2026: country names on the globe (Settings' "Country names"), Overhead's place names ported
A switch in Settings (GLOBE, under Live clouds; NVS `names`, **off by default**) writes the countries'
names on the Earth in both views. The method is **Overhead's place names, ported** (the user's own
code, MIT: overhead-cpp's tools/gen_names.py, src/names.cpp, include/names.h and radar_screen.cpp's
drawNameLetters(), all in its MIT part - none of their first lines names PolyForm): its table, its
rules and its look, adapted to a globe that moves under the names every frame.
- **The table:** tools/gen_countries.py (Overhead's generator: the same name cleaning, two-line
  layouts, multi-part countries on the part with most room) writes lib/globe/src/countries.inc from
  **Natural Earth 1:10m admin-0 map units, v5.1.2, public domain, its default point of view** for
  disputed areas (W. Sahara, Kosovo, Somaliland, N. Cyprus and Taiwan are named as Natural Earth draws
  them). 288 names, in capitals as Overhead writes them, Natural Earth's short NAME: "DEM. REP.
  CONGO", "BOSNIA AND HERZ.", and the United Kingdom's four nations apart (ENGLAND, SCOTLAND, WALES,
  N. IRELAND, as the map units have them and Overhead keeps them); Belgium, Serbia, Somalia, Georgia
  and Iraq rejoined (Overhead's UNSPLIT). Each at the middle of the biggest name-shaped box inside its
  outline, with the box's size as the km a pixel of the name at size 1 can stand for (Overhead's nm,
  times 1.852). About 7 KB of flash. `--kinds country,sea,region,lake,county` writes Overhead's other
  kinds too; the globe shows countries only yet.
- **Kept from Overhead:** FILL 0.8 of the room, whole sizes 2 to 3 (MAX_SIZE for a country), the
  letters' spacing 2 a size and their spread up to 2 more as the room grows, NAME_PAD 8 between
  names, EDGE_PAD 4, NUDGE_PAD 6 above or below when the spot is taken, the pull in from across the
  edge (now the Earth's outline), the bigger first, the reserved rectangles.
- **For the globe** (lib/globe/src/globe_names.cpp, pure C++, host-tested): the room becomes pixels
  through the camera's scale at the spot - the screen pixels a km east and a km north take, **the
  smaller of the two**, so the squeeze towards the limb and the horizon shrinks a name with its land
  (the smaller singular value, east and north sheared together, lost Ireland and France from the ISS
  over Glasgow). Far side culled; a spot whose ground faces the eye at under cos 0.30 (73 degrees) is
  not named, and one named stays to cos 0.22. **A name comes in once its whole box is 1.5 of its size-1
  pixels** (at size 2, a third past its box at most), not Overhead's 2 / 0.8 = 2.5: the globe never
  comes closer than the satellite, and from the ISS (1.9 km a pixel under it) Overhead's rule named only
  Germany and France in Europe - over Glasgow not Scotland or Ireland, with 1.6 to 1.8 - where Overhead,
  closer in, would show regions; there are no borders on the globe for a name to run over.
- **Stable as the satellite moves:** a name shown the frame before is kept until its room falls under
  0.88 of what it came in with; keeps its size until the room is 0.25 past either end of that size's
  band, and its spread until that is a pixel past either end of its own (the spread moves nine times
  as fast as the room); keeps its place (its spot, above, below or pulled in) or goes - it never hops;
  names shown the frame before are placed before any newcomer, so a newcomer never pushes one off; a
  name gone stays gone 24 frames; a newcomer comes in only 32 pixels inside the screen's sides (one at
  the side the ground was leaving by was gone the next frame). test_names drives the ISS's track a
  second at a time for ten minutes over Europe and North Africa, both views: no name goes and comes back
  within 20 frames, none changes size or spacing back within 20, none moves more than 12 pixels a frame.
- **The look:** Overhead writes its names faintly, under everything, on plain background only; over
  the textured, clouded globe that wouldn't read. Here Overhead's letters - Font0's 5 x 7 glyphs at a
  whole size with its spacing, M5GFX's glcdfont.h included at build time - are light (0xf4f1e8 by day,
  0x9aa6b2 at night, blended across the terminator's 6 degrees) with an opaque 1-pixel outline of the
  space colour (an 85% blend read the same and cost a read a pixel), over the lines and markers and
  under the screen's words. They keep off Back and the bar's buttons (the page's covers), the top-left
  words, "Home" and "Below ..." with their markers, and the satellite (its marker, or the model from
  outside: 0.15 rad of the lens, its 5.7 sizes at 0.025 of its distance).
- **Drawn in the bands:** GlobeScreen places the names on core 1 right after the overlay's list, before
  releasing it; each band then gets its names right after its overlay, on whichever core draws it,
  while the band is in the cache (globe::drawNames over rows [y0, y1): every pixel written once, the
  page's memory told of each name's box in the band's rows only, so the two cores never touch the same
  row). With no list (a view pulled far back), into the whole frame after the overlay.
- **Cost on the P4** (qemu-pie with libinsn, the bench in Font0, the ISS's frames over Germany with the
  bar reserved; instructions a frame): placing 27,600 in the satellite's view (8.6 names), 34,800 from
  outside (7.9), 61,100 at zoom 4 (the whole disc's candidates); placing and drawing 212,000, 178,000
  and 113,000 - about 0.6 ms of one core at CPI 1 at 360 MHz, the drawing shared by both cores' bands.
  The first frame also turns the 288 spots into directions (once).
- **Which show** (tools/render_globe --names 1): from the ISS over Glasgow at noon SCOTLAND, ENGLAND,
  IRELAND, FRANCE; over Germany at dusk GERMANY, FRANCE (size 3), POLAND, ITALY, AUSTRIA; over Cairo at
  night EGYPT, SYRIA; from outside over France at night FRANCE, ITALY, ENGLAND; at zoom 4 over the
  Mediterranean LIBYA, SUDAN, IRAN; at zoom 12 over Japan RUSSIA, CHINA, over Africa none (no country
  there has the room on a 400-pixel globe). Belgium from 200 km straight over it, not from the ISS.
- **Settings:** the left column drawn closer to make room - the slider 14 pixels up, the time zone's
  box 22 shorter (its lines 16, 50, 76, 102 down), the two globe switches 60 tall, About as before.
  Not yet seen on the panel.
- **To check on the Tab5:** the Settings column's spacing; the names' legibility at arm's length (size
  2 is 12 x 16 pixels a letter); their dimness at night; no flicker at Live, 10x and 60x and while a
  finger pans; the log's "country names N us" (the placing; the drawing is in the Earth's time).

## 28 Nov 2026: Overhead's WiFi watchdog ported, slimmed, on the net task (user-approved)
The Tab5's WiFi can die silently (esp-hosted-mcu #243: WiFi.status() stays WL_CONNECTED, every
lookup fails with DNS -54, until a restart). hosted_rx_rescue.c is the fix; this is the net, for
whatever else leaves the link stuck. Ported from overhead-cpp's src/wifi_watch.cpp (MIT, release-1.6.0
@ bf5b201) as lib/overhead_shared/src/wifi_watch.{h,cpp}, replacing the wifi_link shim; what was kept
and dropped is in REUSE.md's row.
- **Its health signal is Overpass's own fetches.** Overhead's is its ADS-B feed's every-30s polls;
  Overpass fetches hours apart, so every request counts (`wifiwatch::noteFetch(code, who)`): CelesTrak,
  the clouds, the place search, and NTP's answers (an answer is the internet reached). Classified as
  overhead's adsb_client.cpp does: any HTTP status is an answer; HTTPClient's refused (DNS, TCP or TLS),
  read timeout and lost are network failures; out of memory counts for nothing. **Two in a row over a
  minute**, not three, then the router's TCP test before anything is done: if the router answers, the
  trouble is beyond it and the WiFi is left alone, said once. The 10 s link check by the C6's RSSI is
  unchanged and is what finds the #243 stall itself (its request goes unanswered).
- **The decisions lifted out, pure**, into lib/wifi_ladder (overhead's decide(), takeStep()'s timing,
  actionWaitUntil(), restartAfterMs(), verifyRestartWifiMs(), noteOutcome()), so test/test_wifi_ladder
  can check the ladder's escalation, spacing, ends and millis()' wrap on the host. Same logic and
  numbers; the device file keeps the requests, steps and log lines.
- **One owner of rejoining.** NetTask's keepWifi() (backoff 10 s to 5 min) is for a link the Tab5 knows
  is down; the watchdog for one it believes is up. While the watchdog has an episode, keepWifi() waits
  without starting its backoff (`mending()`). Overhead lets both run; here a step that leaves the link
  plainly down (not stopped, not taken back without an address) is handed back to keepWifi() 20 s after
  the step (`HANDOVER_MS`), rather than at the step's judging, which can be up to 15 minutes off. Both
  run on the net task, so their requests never overlap.
- **Never blocks the UI or the globe.** It runs on the net task (core 0, priority 1) after the fetches,
  every pass (1 s); every wait in it is a vTaskDelay or a select() with a timeout, never a spin. The
  AppState lock is taken only for the copies (uiOwnsWifi, credentials). The UI loop does a volatile
  read a pass for the restart, which it makes itself (the C6's power cut through the IO expander, on the
  same core and task as M5.update()'s I2C): not while the WiFi screen is open or within a minute of a
  touch; one at a quiet moment also waits for ten minutes untouched and no globe or sky dome up. The
  globe and dome are closed first, then "Restarting to bring the WiFi back" for 1.5 s.
- **Overhead's card lock dropped:** Overpass's flash writes are LittleFS's (power-safe), the clouds'
  cache (CRC-checked on read) and NVS on the UI loop itself.
- **The WiFi screen:** stands everything down (uiOwnsWifi), and `radioFree()` stays the shim's counter of
  RadioTurns (only the net task takes them). Opening it from Settings with a request to the C6 gone
  unanswered restarts first and reopens it after the boot, as overhead.
- **The bench** ("##!" and one character, not RELEASE_BUILD; main.cpp's list): overhead's s x X d D r z Z
  m M 1 2 3 4 0, plus f, a test connection (a name lookup and TCP to nowcoast.noaa.gov:443, closed
  without a request) for the fetches' count, as Overpass's real fetches are too rare to wait for.
  CelesTrak is never used for it.
- **Run on the Tab5, 28 Nov 2026 (d5f59ae + e60f3e5):** `##!s` all well; `##!x` (the C6 told to leave,
  the Tab5 not told) caught in 18 s, step 1 rejoined in 2.0 s, "recovered" 47 s after it began;
  `##!2` stopped, started and rejoined in 6.3 s; `##!z` (the #243 stall made) caught in 8 s, step 2
  unanswered, the restart with the C6's power cut asked 18 s in, back on the network 9 s after the
  restart and "a fetch answers again" 9 s later; `##!m` with a 15 s flood ping (1,494 x 1,400 bytes,
  none lost): "[mem] ... given PSRAM instead", no episode. No line names the network.

## 28 Nov 2026: no flash cache for the clouds; a fetch at the start instead

- **Seen on the Tab5:** the pass table flickered for about two minutes after leaving the globe. The
  log showed the cloud cache being written then (`cached frame ... in the flash (129759 ms)`), and the
  flicker stopped when it ended. Each 4 KB sector erase stalls the DPI panel's vsync interrupt, which
  isn't cache-safe in the prebuilt framework, so the panel drops refreshes; 412 sectors make two
  minutes of it. Holding the writes off while the globe and dome were up only moved the flicker to
  whatever screen came next.
- **Chosen:** no cache. The map is fetched once at the start (`clouds::Schedule`, `startAsked`) as
  well as hourly while the globe is in use, so it is ready when the globe opens. Cost: an 0.8 MB
  download and a ~5 s build on core 0 at each start; no clouds after a restart with no network.
  Gain: no flicker, and 1.7 MB less flash erased every three hours.
- **Not chosen:** making the DPI interrupt cache-safe (`CONFIG_LCD_DPI_ISR_IRAM_SAFE`) needs the
  framework's libraries rebuilt; writing the cache in one burst still flickers, only for less long.
- **Still writing flash:** Settings (NVS, a few bytes when changed) and the daily CelesTrak element
  cache (LittleFS). Both are short; watch for a flicker when the elements are saved.

## 28 Nov 2026: pass alerts (M5), with the automatic sky view (user-approved)

- **Where it runs:** the schedule (lib/alerts, plain C++, host-tested) is checked once a second on
  the UI loop (main.cpp checkAlerts()), not on a task: nothing new on core 0, no spin anywhere, and
  AppState's lock taken only to copy the table pointer and the settings. The speaker's task
  (M5Unified's, priority 2) is pinned to core 1; it waits on the I2S DMA. M5.begin() only configures
  the Tab5's speaker (ES8388 codec, amplifier enable on the IO expander); passalerts::begin() starts
  it (M5.Speaker.begin()) at boot. The amplifier then stays on.
- **The filter** is DESIGN 6.5's: visible, and peak magnitude <= Settings' max (default 3.0,
  stepped -3.0 to 6.0 by 0.5 on the Alerts page; the "maxmag" key already loaded since M0, now
  saved), or a favourite (ISS, Tiangong, Hubble, moved to overpass_config.h so the pass list and the
  alerts share them). Not the naked-eye judgement the pass list uses: the user's spec said the
  magnitude setting. Unknown brightness: favourites only.
- **Lead times count to the visible start**, not the geometric rise ("ISS in 5 min" means you can
  see it in 5 minutes); "at rise" is that moment. The countdown in the banner is worked out when it
  fires (a 5-minute alert sounded 40 s late says "in 4 min").
- **De-dup:** keyed by norad + round(aosJd * 1440) + lead, matched within 2 minutes (the rounding can
  tip between runs), the fired list kept across rebuilds for two days. More than 90 s late: let go.
  Several due for one pass (late schedule, clock jump): one sound, the latest lead.
- **Quiet hours and mute silence the sound only** (provisional): the banner and the automatic sky
  view still happen - they are silent, and someone up at 01:00 watching for the ISS wants them; in a
  Glasgow summer most dark passes fall inside 23:00-07:00. Whole hours (two steppers), the
  location's zone (clock_zone's timeZoneLocal, with its summer time).
- **Auto sky view idle rule** (alerts::autoSkyView): home or a globe, no finger down, untouched for
  60 s -> open the dome. The pass's own dome at its rise -> Live, unless touched in the last 10 s
  (a shorter guard: someone watching that dome wants Live, only not mid-scrub). Every other screen
  is "busy". Another pass's dome: left alone.
- **The banner over every screen:** screen.h's overlay, changed so it is painted into the canvas only
  for the push and the screen's pixels put back after (screen.cpp keeps them in PSRAM, ~80 KB): the
  canvas always holds the screen alone, so taking the banner down is one flush of its rect - no
  screen needs a redraw function, and none loses its state (the WiFi screen, a half-typed search).
  It sits in the top bar (x 440-1132, y 4-62): clear of Back and home's lens and cog, and above the
  sky dome's page-drawn parts (y >= 66), so in page mode it is flushed into every page once and
  survives the dome's frames. The globe draws whole frames into its pages, so it paints the banner
  itself (screen::paintOverlay, three lines in GlobeScreen.cpp) and tells its page memory. A
  screenshot (##S) draws the banner into the canvas for the dump.
- **Sounds synthesised, nothing copied:** overhead's sound engine and recordings are PolyForm
  Noncommercial and Overpass may be sold, so the two sounds are made from scratch in
  lib/alerts/src/alert_sound.cpp (bell partials, 2-op FM), at boot, 48 kHz (M5Unified's output rate:
  no resampling), peak 0.7 of full scale. Listen on a PC: tools/alert_wavs.cpp writes chime.wav and
  rise.wav. No credit needed (CreditsScreen and LICENSES unchanged).
- **Deferred:** "Remind me" (DESIGN 7.6): needs a pin on a pass row or the dome, and the dome is being
  reworked by another helper; the schedule's filter is where a pinned pass would join.
- **Dev:** `##J` (a synthetic pass 70 s off: 1-minute alert in 10 s, rise in 70 s) and `##U` (the
  schedule) in development builds.


## 28 Nov 2026: alerts on the Tab5; the defaults and three fixes

- **Run on a real pass** (ISS, 16:49 GMT, mag -1.9): the 5-minute chime and banner at 16:44:51, the
  sky dome opened by itself (home, untouched for 2 minutes); the rise sound at 16:49:51 and the dome
  to Live.
- **The default brightness limit is 1.0, not 3.0** (the user's choice): at 3.0 the schedule held 147
  alerts for 48 hours, about three an hour, mostly rocket bodies and Starlinks. Favourites (ISS,
  Tiangong, Hubble) alert whatever their brightness. Changeable on the Alerts page.
- **The sounds are made from a sine table** with a decay factor a sample: made with sinf and expf a
  sample they held the boot up 4.5 s. The samples differ from before by at most 13 in 32,767.
- **The start's cloud fetch waits for the first pass table:** alongside the first prediction it broke
  off three times in four (a read timeout at about 30 KB).

## 2026-11-30: The Bortle class from the light-pollution map, set by each new location
- As decided on 27 Nov (VIIRS night lights, public domain; not Falchi's atlas, CC BY-NC): the class
  comes from NASA Black Marble 2016, the image the globe's night side already uses (licence:
  LICENSES.md), through tools/gen_bortle.py into lib/lightmap (0.1 degree cells as the time zones,
  246 KB of runs). The image is a display image, saturated in cities, so the class is modelled:
  linear light (gamma 2.2), each light's glow spread 250 km by Walker's law with 100 km
  extinction, the zenith's brightness from it, the class from the usual SQM bands. Fitted to 31
  sites of known class: 21 exact, 9 one off, Hong Kong two off (7; Central's glow spread over the
  harbour). Gamma 1-3, extinction 50-200 km and a 0.05 degree grid did no better. An estimate, a
  class either way, and 2016's (LED changes since are not in it).
- The user's choice: each new location sets the class from the map; Settings' - and + override it
  until the next location, and the screen says which ("by map", "by hand"). Saved as NVS
  "bortlemap"; a map class is worked out again at each boot. A class saved by hand before the map
  came in is kept (as "by hand") until the next location; one never saved is the map's.
- Tested natively (test/test_lightmap: the table whole, the sites within a class, a move from
  city to dark site, the edges); test/test_zones likewise pins a location's time zone and clock.

## 2026-11-30: Platform 55.03.313 (Arduino-ESP32 3.3.13, ESP-IDF 5.5.6), for ESP-Hosted 2.13.1
- M5Stack's reply on M5Tab5-UserDemo #20 (2 Nov): the stall's upstream fix needs both ends - ESP-Hosted
  2.13.1 on the P4 (its receive buffers allocated up front) and a C6 that reports its transmit queue
  (M5Burner's "Tab5 ESP32-C6 Wi-Fi SDIO", C6 2.12.6; the factory 1.4.1 does not). Untested by them
  under memory pressure. 3.3.13's P4 libraries carry ESP-Hosted 2.13.1 (their versions.txt); 4.0.0
  does too, but is a major version, left for after the release.
- On the Tab5, C6 still 1.4.1: builds (3.13 MB), native tests as before, boots, joins, predicts
  (656 ms), fetches the clouds. hosted_rx_rescue.c stays: with a 1.4.1 C6 it is still the only fix,
  and with 2.12.6 the net under the upstream one. To do: the C6 to 2.12.6, then `##!m` (the rescue's
  "[mem] ... given PSRAM instead" should no longer come) and the soak. LICENSES.md's platform
  licence note was checked against 55.03.312-1.
- 30 Nov, later: the C6 upgraded to 2.12.6 by M5Burner's "Tab5 ESP-Hosted Firmware Upgrade" (v1.0.0, an
  updater put on the P4 that updates the C6 over SDIO), then the whole 16 MB flash written back from a
  backup read just before (app, NVS, Earth texture). `##!s`: ESP-Hosted 2.13.1 on the Tab5, 2.12.6 on
  the C6; joined, -53 dBm, fetches answered; prediction 665 ms, Bortle 8.
- The soak walks the world (30 Nov): `##W` (development builds; main.cpp devWalk) makes the next of five
  places the location through the Location screen's own path (applyLocation: the map's class, saved,
  the passes again) - Galloway Forest, New York, Mumbai, Auckland, NamibRand - then back to where it
  began (its class kept if set by hand); `##w` goes back at once. tools/soak.py sends `##W` each round
  and `##w` at the end, and its summary checks each place's class against the map's, its zone's name
  and clock against UTC, and the prediction after it. On the Tab5, one walk: 6 steps, 0 wrong.
- The release build's -fmacro-prefix-map flags quoted: unquoted, a project path with a space ("Voice
  Chat") split them and `pio run -e release` failed.

## 30 Nov 2026: the 6-hour soak, and two fixes from it

The soak on 55.03.313 (ESP-Hosted 2.13.1, C6 2.12.6), 13:44 to 19:44: no restarts, no WiFi watchdog
steps, 19 predictions (432-682 ms), the walk's 17 steps all right. The least-ever PSRAM of 0 KB and
internal 41,768 bytes date from the stall test's UDP flood before it, in the same boot (the rescue
gave ESP-Hosted's receive buffers PSRAM until it ran out); through the soak itself PSRAM never went
below 5.1 MB free.
- Clouds: 8 "no room for the download". NOAA answers HTTP/1.0 with no length, so the fetch asked for
  4 MB at once, and with the globe's satellite view open the PSRAM is 5.1 MB free with its largest
  block 2.4 MB. A first fix (the largest block, not 4 MB) was flashed untested that night; on 1 Dec
  ##Q (development builds: the PSRAM squeezed to that state, then a whole fetch) showed each need
  failing in turn - the download, then the decode's 2 MB beside it, then the second map's buffer,
  made only at the second build. The fix: both maps' buffers made at the first fetch and kept (the
  steady state the same, as the second build made it anyway), the PNG downloaded into the one the
  renderer isn't using (decoded before the cube is written there; 1.69 MB, room for NOAA's 0.8 MB
  and EUMETView's 1.5 MB, a fuller answer refused), so the decode's 2 MB is the only ask a fetch
  makes. ##Q then: 3.3 MB free, largest 2.4 MB (harsher than the soak), fetched and built.
- tools/soak.py's walk check read the first prediction after a step; a run the round's ##P had
  started a second before finishes after the move with the old class, and the move's own run
  replaces it 2-3 s later. It reads the last one before the next step now.

## 1 Dec 2026: the 2-hour soak with ##Q, and the clouds' scratch in the idle map

The 2-hour soak (01:12-03:12, ##Q each round with the satellite view up): no restarts, no WiFi
watchdog steps, the walk right, both hourly fetches built - but ##Q 1 of 6: past the download and
the decode, then "no room for the cloudiness pass" (or "for the erosion"), its 0.6 MB of scratch.
So lib/clouds' mem() now takes its scratch from the back map buffer while that is idle - after
the PNG during the decode, all of it during the cloudiness pass, off before the cube is written
there - and from the PSRAM past that (bump only; freed with the phase). ##Q then 4 of 4 (3.3 MB
free, largest 2.4 MB), the PSRAM back to 5,185 KB after each.
The soak summary's "least-ever internal heap still falling" in that run: 157,008 to 150,112, one
step each at 30 and 80 min, while the current free stayed 177-180 KB throughout - a deeper
momentary low (a TLS handshake beside a fetch), not a leak.

## 1 Dec 2026: release build 1.0.0

`pio run -e release` after the confirming soak (03:19-05:19: no restarts, ##Q 6 of 6, walk right):
Overpass-Tab5/1.0.0, platform 55.03.313. Flash 3,108,784 bytes (18.5%), RAM 83,400 (16.3%).
No development commands in it (no ##P, ##W, ##Q, walk or squeeze strings; the two "##!" byte runs
are table data) and no local paths. SHA-256:
- firmware.bin          0296afa04cf3afd3d269ae39f9f1897c8a7018081c9b82087f952810bd2543f4
- firmware.factory.bin  0153ae70b1d436092025902ac55658cb145ce1f2b10f9ae3abd9f001026f23ef (whole image, at 0x0)
- bootloader.bin        c641f095b544c699fa369c202504d2a15d041757a53c8c6672b7b0e4ce990986
- partitions.bin        8f2ba2a0a5d6f75b7ac2c68f6629dc5889a95ce8c6857253c8c6a527e9bfbc23

## 1 Dec 2026: the release image whole, the manual

- The release image is the app and the globe's Earth texture in one file, written at 0x0
  (tools/make_release_image.py: firmware.factory.bin, 0xFF to 0x5E0000, then the texture). The
  texture lives in its own partition and is not in the app image (EARTH_TEXTURE.md 9), so the
  3.3 MB factory image alone would have given every other Tab5 a flat-coloured globe. The texture
  was taken from the 30 Nov backup's earth partition (the one the Tab5 had run since). Image
  16,690,368 bytes, SHA-256 22796cb81f121d286b2ec2c73134770d72c4379e32b08d24a71f7ae0491c8dfe;
  written whole at 0x0 on the Tab5, it started as a new install should (the splash's Earth from the
  texture, the WiFi screen) and ran once WiFi and location were set. The Tab5 was left on that
  image's own app (0296afa0...).
- The user manual (docs/manual/manual.html, in Overhead's manual's layout) printed to
  docs/manual/Overpass-v1.0.0-User-Manual.pdf by tools/html2pdf.swift (macOS WebKit: no Chrome
  here), its screenshots taken by tools/screenshot.py (##S, in every build) - the network names and
  the IP address blurred. For the screenshots, development commands ##R (Find a satellite with
  COSMOS typed), ##N (the Alerts page) and ##M (the satellite's view at 60x); not in the release
  build, whose app is unchanged by them.
- The LGPL source offer: the repository made public (github.com/craigdianesmith-glitch/tab5-overpass,
  as LICENSE names), tagged v1.0.0, and the source zip attached to the release.
