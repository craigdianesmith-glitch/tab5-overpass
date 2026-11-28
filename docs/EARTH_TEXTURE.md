# The Earth texture

Colour, relief and night lights for the globe (lib/globe), replacing the flat land/ocean colours
of the land mask. This file is the format's specification: the C and assembly fetches are
written against it. Made by `tools/gen_earth.py`; looked at with `tools/preview_earth.py`;
sources and licences in LICENSES.md ("Earth texture"); the decision in DECISIONS.md (28 Nov
2026). Phase A (this) is the data and the look; the device's fetch and shading are the next step.

## 1. In one table

| | |
|---|---|
| File | `earth.bin`, 6,754,496 bytes (6.44 MiB): an 8 KB header, then the levels |
| Map | a cube map, gen_coastlines.py's faces and axes, each face warped to near-equal area |
| Level 0 | 512 x 512 texels a face plus a 1-texel border (514 x 514 stored), 6,340,704 bytes; texels 15-21 km |
| Level 1 | 128 x 128 a face plus border (130 x 130), 405,600 bytes; texels 60-83 km, for distant views |
| Texel | 4 bytes, one aligned `uint32_t`: RGB565 day colour, relief code (8 bits), lights (8 bits) |
| Relief | the code indexes a 256-entry table of (alpha, beta, land, 0) floats: the shown slope in the face's axes, and land 1 / water 0 |
| Fetch | one division (the one landCoverage has today), 8 flops for the warp, 4 word loads; bilinear colour + relief + lights about 140 operations a ray, a lean variant about 60 (section 7) |
| Header | `earth_format.h` (generated beside earth.bin) holds the constants and the relief table |

## 2. Why this shape

- **4 bytes aligned, not 3.** One `lw` gets everything a texel has, and the four bilinear texels
  are two pairs of adjacent words. Three bytes would need either three byte loads or planes; two
  planes (16-bit colour, 8-bit extra) touch fewer cache lines, but leave 8 bits for both relief
  and lights, which is too few for either (section 5). The budget (~6 MB) fits 512 a face at 4
  bytes; level 1 adds 0.4 MB.
- **512 a face.** At the ISS's height (zoom 1) the device's rays (S = 4, about 20,000 a frame)
  are 7 km apart on the ground at the disc's centre, 16 km two-thirds of the way out, and 30-200 km
  along the radius in the last tenth before the limb; a level-0 texel is 15-21 km. The texture
  is magnified up to about 2.7 times over most of the disc and minified only in the
  foreshortened ring at the limb (where the atmosphere's haze covers it). The disc's middle is
  texel-limited (section 11).
- **The warp** (section 4): `s = x (1.2 - 0.2 x^2)` on each face coordinate. A plain cube map's
  texels are 5.2 times larger in area at a face's centre than at its corners (24.9 km against
  11.7 km); with the warp 1.6 times (20.7 km against 14.7 km), so the same 512 texels look 20%
  sharper where it matters. Cost: 4 flops a coordinate, no division (the inverse, an atan, is
  never needed on the device: the generator inverts the cubic).
- **A border instead of seam logic.** Each face stores one extra ring of texels just past its
  edge, sampled from the sphere there (they show what lies on the neighbouring face). The
  bilinear fetch then never leaves the face it chose and needs no clamp; across an edge the two
  faces interpolate between true samples, so seams show only as interpolation differences.
- **Ocean colour is baked**, from the flat style's ocean blue darkened with depth (ETOPO's
  bathymetry): the mood stays, and the sea's shelves show.
- **Relief as a lit slope, not a height.** The texel stores the surface's slope; the device
  lights it with the real Sun in 4 flops (section 6). A height field would need the face's
  metric per ray to turn differences into slopes (the warped cube's grid is not orthogonal off
  the axes).

## 3. Sources (LICENSES.md has the terms)

- **Colour: NASA Blue Marble Next Generation, base map, August 2004**, 5400 x 2700 (1/15 degree,
  7.4 km), the version without baked-in topography or bathymetry (the device lights the relief
  itself). August rather than a blend: June and July carry the monsoon's haze over India; from
  September snow starts in Canada and Siberia (compared side by side for April, June to
  October). August is snow-free across the northern mid-latitudes, keeps the snow on high
  mountains (which helps them read), and India and the Amazon are clear. Averaging months adds
  little but blur; MONTHS in gen_earth.py averages in linear light if more are listed.
- **Relief, depth and water: NOAA ETOPO 2022, 60 arc-second, surface elevation** (ice surface,
  not bedrock), 21600 x 10800 float metres (EGM2008), averaged 2 x 2 on reading (3.7 km).
- **Night lights: NASA Black Marble 2016, grayscale, 3 km** (13500 x 6750): lights only, no
  background, already tone-mapped to 0-255; averaged 2 x 2 on reading (6 km).

All three are pixel-centred grids from (-180, 90) in geodetic latitude. A texel's direction
(geocentric, the globe's frame) is turned into geodetic latitude as gen_coastlines.py does, so
the texture lines up with the coastline polylines: against Natural Earth 1:110m's land, the
texture's land fraction agrees best at zero shift (checked in 0.1-degree steps, at 28,585 points
near coasts; the 12% of those points that disagree are 1:110m's simplification, not an offset).

## 4. The cube map and the fetch

### 4.1 Faces and axes (gen_coastlines.py's, landCoverage's)
Face f: 0 +X, 1 -X, 2 +Y, 3 -Y, 4 +Z, 5 -Z. For a unit vector n, the face is the axis of the
largest |component| (ties: x before y before z, as landCoverage), m that magnitude, and

| face | a | b |
|---|---|---|
| 0, 1 (+-X) | n.y | n.z |
| 2, 3 (+-Y) | n.x | n.z |
| 4, 5 (+-Z) | n.x | n.y |

`x = a / m`, `y = b / m`, both in [-1, 1]. (The negative faces are not mirrored: a and b are
the raw components, as in the land mask.)

### 4.2 Warp
`s = x (C0 + C1 x^2)`, `t = y (C0 + C1 y^2)`, C0 = 1.2, C1 = -0.2 (`kWarpC0`, `kWarpC1`).
Monotonic on [-1.1, 1.1], s(+-1) = +-1.

### 4.3 Texels
A level with N texels a face edge stores (N + 2) x (N + 2) texels a face (`stride` = N + 2),
row-major: row j along b, column i along a, both increasing with the coordinate. Stored index i
is centred at `s = (2 i - 1) / N - 1`, i = 0 .. N + 1; i = 0 and i = N + 1 are the border, just
past the face's edge.

Texel (f, j, i) of level L is the `uint32_t` at byte `offset[L] + 4 (f stride^2 + j stride + i)`
from the file's start (`kOffset0` = 8192, `kOffset1` = 6,348,896).

### 4.4 The fetch, step by step
```
p = s * (N/2) + (N/2 + 0.5)          // in [0.5, N + 0.5]: texel centres at integers
i0 = floor(p), fu = p - i0           // i0 in [0, N], so i0 + 1 <= N + 1: no clamp
(same for t: j0, fv)
w00 = T[f][j0][i0], w01 = T[f][j0][i0+1], w10 = T[f][j0+1][i0], w11 = T[f][j0+1][i0+1]
value = bilinear(w.., fu, fv)        // per field: section 5 says which fields interpolate how
```
In fixed point, as landCoverage does: fold the 256 into the constants and convert once,

```
K0 = 256 C0 N/2,  K1 = 256 C1 N/2,  Koff = 256 (N/2 + 0.5)
r  = 1 / m                           // the one division (landCoverage has it already)
x  = a r;  q = fma(K1, x x, K0);  iu = (int) fma(x, q, Koff)     // 4 flops + fcvt
i0 = iu >> 8,  tx = iu & 255  (and the same for b: j0, ty)
addr = base[L][f] + 4 (j0 stride + i0);  words at addr, addr + 4, addr + 4 stride, addr + 4 stride + 4
```
Level 0: K0 = 78643.2, K1 = -13107.2, Koff = 65664, stride 514. Level 1: K0 = 19660.8,
K1 = -3276.8, Koff = 16512, stride 130. iu stays below 2^24, so the float is exact enough;
no fmin/fmax is needed (m is never 0 and |x| <= 1 up to rounding, which keeps i0 <= N).

## 5. The texel

`uint32_t`, little-endian:

| bits | byte | field |
|---|---|---|
| 0-15 | 0-1 | day colour, RGB565 (R 11-15, G 5-10, B 0-4), display (sRGB) values |
| 16-23 | 2 | relief code |
| 24-31 | 3 | lights code |

**Colour.** Land: Blue Marble, graded in linear light (saturation 0.92, exposure 0.95, a
shoulder `x / (1 + 0.55 x)` so that deserts and ice do not swamp the lines drawn over them).
Water: the ocean colour by depth, (44, 101, 138) at 0 m through the flat style's oceanDay
(36, 85, 127) at 1,000 m to (26, 64, 104) at 5,000 m and deeper. A texel's colour is the mean
of its samples (4 x 4 a texel on level 0, 16 x 16 on level 1) in linear light, coasts mixed,
then RGB565 with a 4 x 4 ordered dither across texels (so that smooth ocean gradients do not
band; the bilinear fetch averages the dither out). Interpolate bilinearly.

**Water.** A sample is water where Blue Marble shows water (its flat ocean blue, dark blue lakes
and shallows) or, where ETOPO puts the ground below sea level, a dark murky sea (river plumes,
the Yellow Sea, the northern Caspian). Land below sea level (Qattara, the Dutch polders, the
Caspian lowlands) is bright or green in Blue Marble and stays land; lakes are water, ice
shelves land. A texel is water when more than half its samples are.

**Relief code** (byte 2). 255 (`kWater`): water, flat. Otherwise land, and the code indexes the
relief table (`kRelief`, also at byte 128 of the file): 256 entries of four floats
(alpha, beta, land, 0), 16 bytes each, land = 1 for codes 0-254 and 0 for 255. Code 0 is flat;
codes 1-254 are 14 rings of directions at geometric magnitudes 0.012 .. 1.6 (6, 8, 10, 12, 14,
16, 18, 20, 22, 24, 24, 26, 26, 28 directions; odd rings turned half a step), chosen with an
ordered dither in log magnitude and angle so that smooth slopes do not band.

(alpha, beta) is the shown slope vector t of the ground in the face's frame: the ground's
uphill gradient (rise over run, a tangent vector) written as `t = alpha e_a + beta e_b + gamma n`
with e_a, e_b the face's a and b unit axes (section 4.1) and gamma whatever makes t tangent
(`gamma = -(alpha n_a + beta n_b)`, so it is never stored). The true slope is from ETOPO's
texel-mean elevations (water at 0 m, so coasts rise from sea level), by central differences over
the neighbouring texels and the texels' true positions on the sphere. Its length m (a fraction,
not degrees) is shown as `A m^P` with A = 5.67, P = 0.75 (`kReliefA`, `kReliefP`): 0.05 -> 0.6.
Why a power and not a constant exaggeration: at 20 km a texel, real slopes are small (land
median 0.0028, 90% 0.0165, 99% 0.047, 99.9% 0.079 - the Himalaya's flanks), so a constant factor
that lets the Scottish Highlands read (m ~ 0.01) blows out the Himalaya, and one that keeps the
Himalaya within the table leaves everything else flat. The power keeps the order and the
direction of every slope and flat ground flat (the Netherlands' m ~ 0.0005 shows as 0.018),
and compresses the range: median land 0.069, the Highlands ~0.18, the Himalaya 0.57-0.85.
Interpolate (alpha, beta, land) bilinearly as floats from the table (or take the nearest texel's
code, the lean path); land is then the land fraction under the ray.

**Lights code** (byte 3). `code = round(255 sqrt(L))`, L the texel's mean Black Marble value
(0..1); the light is `(code / 255)^2` (a 256-entry float table of it is at byte 4224 of the file,
if a load is cheaper than a multiply). Level 1 stores the square of the mean square root (a
perceptual mean), so that towns stay visible from afar. Interpolate the codes bilinearly as
integers, then square.

## 6. Shading (what tools/preview_earth.py does; the recommended device version)

Per ray, after today's hit (P = n the surface point, sd = n . sun, k the soft terminator
`smooth(sd)`, bright = 0.8 + 0.2 max(sd, 0), the limb's lit/keep and the footprint as
shadeSpan does now), with C the bilinear day colour, (alpha, beta, L) the bilinear relief entry
and Q the bilinear lights code:

```
Sa, Sb  = the Sun's a and b components (picked by the same face branch as a and b)
relief  = alpha (Sa - a sd) + beta (Sb - b sd)          // sun . t: 2 fnmsub, 1 fmul, 1 fma
br      = max(bright - G relief, 0.25)                  // G = 1 (a Style knob)
day     = C br
night   = oceanNight + (landNight - oceanNight) L + C (0.06, 0.07, 0.09)   // today's night, textured
col     = night + (day - night) k
light   = (1.00, 0.82, 0.55) * 0.9 (Q / 255)^2 (1 - k)
col     = col + light - col light                       // "screen": cities roll off, never clip
optional glint on water (about 20 flops):
  r     = d + 2 (-(d . n)) n                            // d the unit ray (|d| = 1 + u^2 + v^2, one mul)
  col  += (0.42, 0.40, 0.35) max(r . sun, 0)^16 max(sd, 0) (1 - L) k
then col = col keep + atm lit, the footprint, the clamp: unchanged
```
`a`, `b` here are n's own components on the face's axes (the values the fetch divided by m).
`relief` is sun . t: positive where the ground rises away from the Sun (that slope is darker).
It is zero with the Sun overhead and largest near the terminator, as on the real Earth, so the
mountains stand out at dawn and dusk. The night keeps today's two night colours by the land
fraction, so land stays a shade lighter than the sea at night, with a trace of the day colour
in it.

## 7. Cost on the P4 (estimated; to be measured)

Operations a ray, beyond today's landCoverage (which the fetch replaces: its face pick and
division are reused):

| step | full | lean |
|---|---|---|
| warp and address (4.4) | 8 flops, 2 fcvt, ~10 int | same |
| 4 texel words | 4 lw | 4 lw |
| colour, bilinear: SWAR on `(c | c << 16) & 0x07E0F81F`, 5-bit weights (as blend565), 3 lerps, unpack, 3 fcvt | ~35 | ~35 |
| relief + land: 4 lbu, 4 table lookups (3 flw each), bilinear in float | ~45 | nearest: 1 lbu, 3 flw, ~6 |
| lights: 4 lbu, integer bilinear, fcvt, square | ~18 | ~18 |
| shading changes (section 6) | ~25 | ~25 |
| glint (optional) | ~20 | - |
| **total** | **~150** (170 with glint) | **~110** |

Against about 30 for landCoverage and its colour mix today. At the style's limit of 45,000 rays
a frame the full path adds about 5M instructions (about 14 ms on one core at 360 MHz, 7 ms
shared by both); the lean one about 3.5M; at the ISS's zoom 1 (about 20,000 rays) less than
half that. Memory: the ISS's view covers about 16M km^2, about 50,000 level-0 texels,
200 KB, 3,100 cache lines; if every one misses (~230 cycles, PSRAM) that is about 2 ms a frame on
one core. Neighbouring rays read neighbouring texels, so a line is read once a frame. Reading it
from flash through the cache costs several times a PSRAM miss; copying earth.bin into PSRAM at
boot (6.4 MB of 32 MB, about 0.2 s) is likely worth it - measure both.

## 8. Levels

Level 0 while the rays are less than about 2.5 level-0 texels apart (50 km) at the disc's centre,
else level 1: the satellite's view up to zoom 4 (45 km at zoom 4, S = 2) and the chase view use
level 0, further out level 1 (59 km at zoom 12) (`tools/preview_earth.py`, `ray_spacing_km`). A per-ray choice towards the limb (where
the rays spread out on the ground: `edge` = sin^2 of the view angle, already computed, above
about 0.9) would also be cheap: one compare and a second set of constants.

## 9. Where it lives

Decided 28 Nov 2026: its own `earth` data partition (subtype 0x40) at 0x720000, 0x6A0000
bytes, app0 cut to 6 MB (partitions.csv). `tools/flash_earth.sh PORT earth.bin` writes it once;
`src/data/EarthData.cpp` maps it at boot with `esp_partition_mmap` and checks the header (on the
spare Tab5: mapped at 0x40250000). Reading in place against a PSRAM copy is still to be measured.
The notes from before the decision:


- 6.44 MiB does not fit the 4.9 MB left past `storage` (0xB20000). It fits the app partition
  (2.4 MB used of 10 MB), but then every firmware upload carries it.
- Better: its own data partition, written once (`esptool write_flash <offset> earth.bin`) and
  memory-mapped with `esp_partition_mmap`, e.g. app0 cut to 6 MB (0x600000) and `earth` at
  0x720000, 0x6A0000 bytes, leaving 2.25 MB free. Moving `storage` loses its LittleFS contents
  (the element cache and facts: both rebuilt).
- Then either read it in place (flash cache) or copy it into PSRAM at boot (section 7).
- Without level 1 the file is 6,348,896 bytes (6.05 MiB).

## 10. Regenerating and checking

```
PY=VENV/bin/python    # Python 3.10+ with numpy and Pillow (python3 -m venv VENV &&
                      # VENV/bin/pip install numpy pillow; PlatformIO's venv has no numpy)
$PY -I tools/gen_earth.py --dl DL --out OUT --cache CACHE --fetch   # ~30 s after the first decode
$PY -I tools/preview_earth.py --bin OUT/earth.bin --out PREVIEW     # 10 scenes, texture | today
```
Every source is pinned by URL and SHA-256 in gen_earth.py and checked before it is read;
downloads go in their own directories and are never committed. The output is deterministic
(the same payload SHA-256, stored at byte 96 of the header, for the same inputs).

The header, byte by byte (little-endian):

| offset | type | |
|---|---|---|
| 0 | char[4] | "OVPE" |
| 4 | u16 | version, 1 |
| 6 | u16 | header bytes, 8192 (level data starts here) |
| 8 | u8 | bytes a texel, 4 |
| 9 | u8 | levels, 2 |
| 10 | u16 | flags, 0 |
| 12 | f32 x 4 | warp C0, C1; relief A, P |
| 28 | u32 | the file's total bytes |
| 32 + 16 L | u16 N, u16 stride, u32 face bytes, u32 offset, u32 0 | level L (up to 4) |
| 96 | u8[32] | SHA-256 of all the level data |
| 128 | f32[256][4] | relief table (alpha, beta, land, 0) |
| 4224 | f32[256] | lights table, (c / 255)^2 |
| 5248 | | zero to 8192 |

## 11. With more room

- **Resolution at the centre** is the limit: at the ISS's height rays are 7 km apart there and
  texels 20 km. 1024 a face at 4 bytes is 25 MB: past the 16 MB flash, and most of the PSRAM.
  An SD card (the Tab5 has the slot; DECISIONS.md chose not to need one) could hold 1024 or
  2048 a face and stream the region under the satellite into a PSRAM window (the visible cap is
  about 4,500 km across; at 1024 a face, 10 km texels, that is about 450 x 450 texels, 0.8 MB,
  refreshed as the satellite moves).
- With the same bytes, a 3-byte texel (palettised colour: 8-bit index into 256 graded colours,
  relief 8, lights 8) would allow about 590 a face; not worth the palette's extra load and the
  quantisation for 15%.
- Clouds (a monthly cloud fraction, 4 bits) and a separate winter colour set (snow) would each
  need about 1.5-3 MB more.
