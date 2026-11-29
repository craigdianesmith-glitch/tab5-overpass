# The Earth texture

Colour, relief and night lights for the globe (lib/globe), replacing the flat land/ocean colours
of the land mask. This file is the format's specification: the C and assembly fetches are
written against it. Made by `tools/gen_earth.py`; looked at with `tools/preview_earth.py`;
sources and licences in LICENSES.md ("Earth texture"); the decisions in DECISIONS.md (28 Nov
2026). Phase A was the data and the look; phase B the device's fetch and shading in lib/globe
(`Style::earth`; C and RV32 assembly bit for bit): sections 4.5, 6.1, 6.2, 7, 8 and 9 say what the
device does. The second look (28 Nov 2026, after the Tab5 showed the first grey-blue, hazy and
soft): the colours regraded and sharpened (section 5, the same format), the haze kept to the rim
(6.1) and the texture's lightness per pixel where its texels are small on the screen (6.2). Live
clouds go over the texture in the same kernel, on the same faces and indices (docs/CLOUDS.md 11).

## 1. In one table

| | |
|---|---|
| File | `earth.bin`, 10,529,984 bytes (10.04 MiB): an 8 KB header, then the levels (640 a face since 29 Nov 2026; 6,754,496 at 512) |
| Map | a cube map, gen_coastlines.py's faces and axes, each face warped to near-equal area |
| Level 0 | 640 x 640 texels a face plus a 1-texel border (642 x 642 stored), 9,891,936 bytes; texels 12-17 km |
| Level 1 | 160 x 160 a face plus border (162 x 162), 629,856 bytes; texels 48-66 km, for distant views |
| Texel | 4 bytes, one aligned `uint32_t`: RGB565 day colour, relief code (8 bits), lights (8 bits) |
| Relief | the code indexes a 256-entry table of (alpha, beta, land, 0) floats: the shown slope in the face's axes, and land 1 / water 0 |
| Fetch | one division (the one landCoverage had), 8 flops for the warp, 4 halfword and 4-8 byte loads; on the P4 about 120 instructions a ray more than the flat colours with everything on (section 7) |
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
- **Ocean colour is baked**, a deep blue darkened with depth (ETOPO's bathymetry), lighter and
  greener over the shelves: the sea's shelves show. (The first look used the flat style's ocean
  blue; on the Tab5 it came out grey.)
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
from the file's start (`kOffset0` = 8192, `kOffset1` = 9,900,128; at 512, 6,348,896).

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
Level 0: K0 = 98304, K1 = -16384, Koff = 82048, stride 642. Level 1: K0 = 24576,
K1 = -4096, Koff = 20608, stride 162. (At 512: level 0 K0 = 78643.2, K1 = -13107.2, Koff = 65664,
stride 514; level 1 K0 = 19660.8, K1 = -3276.8, Koff = 16512, stride 130.) The device reads N and the
strides from the header and works these out; nothing in the code is fixed to a size. iu stays below 2^24, so the float is exact enough;
no fmin/fmax is needed (m is never 0 and |x| <= 1 up to rounding, which keeps i0 <= N).

### 4.5 On the device (lib/globe: shadeTexK, globe_shade_tex_fpu)
Five bits of fraction rather than eight (the colour's blend has room for 5-bit weights, and the
others share them): `kw0 = 16 N C0, kw1 = 16 N C1, koff = 16 N + 16`,
`iu = (int) fma(x, fma(kw1, x x, kw0), koff)`, `i0 = iu >> 5, fu = iu & 31` (and j0, fv), the
texel `face[f] + j0 * 4 stride + 4 i0`, the next row `+ 4 stride` (2,568 bytes on level 0 at 640; 2,056 at 512: past a
load's 12-bit offset, so a second pointer). The weights, whole numbers summing to 32:
`w11 = (fu fv) >> 5, w01 = fu - w11, w10 = fv - w11, w00 = 32 - fu - fv + w11`. `r = 1 / m` is
the one division; the face and its axes as 4.1 (a negative component at -0.0 counts as positive,
as `>=` does).

## 5. The texel

`uint32_t`, little-endian:

| bits | byte | field |
|---|---|---|
| 0-15 | 0-1 | day colour, RGB565 (R 11-15, G 5-10, B 0-4), display (sRGB) values |
| 16-23 | 2 | relief code |
| 24-31 | 3 | lights code |

**Colour.** Land: Blue Marble, graded in linear light (`grade_land`, `LAND_*` and `CHAN_*` in
gen_earth.py): saturation 1.3 about the luminance, then the luminance taken to `0.2 (1.12 Y /
0.2)^1.1` (a little more light and contrast in the mid-tones), eased above 0.45 towards 0.78
(sRGB 228) and each channel above 0.6 towards 0.86 (sRGB 238), so that deserts keep their colour
and snow, ice and salt flats never clip and stay a shade under the lines drawn over them. Water:
the ocean colour by depth, (30, 104, 150) at 0 m through (18, 70, 128) at 1,000 m to (10, 44, 100)
at 5,000 m and deeper. (The first look, until 28 Nov 2026: saturation 0.92, exposure 0.95 and a
shoulder `x / (1 + 0.55 x)`; the ocean (44, 101, 138), the flat style's (36, 85, 127) and (26, 64,
104). On the Tab5 the land came out grey-green and the sea grey-blue.) A texel's colour is the mean
of its samples (4 x 4 a texel on level 0, 16 x 16 on level 1) in linear light, coasts mixed; then
in sRGB an unsharp mask on each level's own texel grid (`SHARPEN` 0.8, a 3 x 3 binomial blur, the
ring past the border feeding it): bilinear magnification softens a texel's edges, so they are
steepened beforehand. Then RGB565, rounded with a threshold hashed from the texel's level, face,
row and column (`DITHER`: so that smooth ocean gradients do not band, and the bilinear fetch
averages it out; the 4 x 4 ordered dither of the first look showed as a regular mesh over the
ocean, magnified ten times in the view from outside). Interpolate bilinearly.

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
night   = oceanNight + (landNight - oceanNight) L + C (0.06, 0.07, 0.09)   // the first night (6.3 has today's)
col     = night + (day - night) k
light   = (1.00, 0.82, 0.55) * 0.9 (Q / 255)^2 (1 - k)
col     = col + light - col light                       // "screen": cities roll off, never clip
optional glint on water (about 20 flops):
  r     = d + 2 (-(d . n)) n                            // d the unit ray (|d| = 1 + u^2 + v^2, one mul)
  col  += (0.42, 0.40, 0.35) max(r . sun, 0)^16 max(sd, 0) (1 - L) k
then col = col keep + atm lit, the footprint, the clamp: unchanged
```
`a`, `b` here are n's own components on the face's axes (the values the fetch divided by m).
(With the texture the limb is thinner than this, the flat colours' formula: 6.1.)
`relief` is sun . t, t the uphill gradient: positive where the ground rises towards the Sun, i.e. a slope facing away from it (that slope is darker).
It is zero with the Sun overhead and largest near the terminator, as on the real Earth, so the
mountains stand out at dawn and dusk. The night keeps today's two night colours by the land
fraction, so land stays a shade lighter than the sea at night, with a trace of the day colour
in it.

### 6.1 What the device does (shadeTexK in globe_kernels.cpp is the definition)
The above, in single precision with the colours in RGB565 steps * 64 as the flat shading's, and
these choices, each the same in the C and the assembly:
- **Colour:** each texel's RGB565 spread as `(c * 0x10001) & 0x07E0F81F` (G at bit 21, R at 11, B
  at 0), the four weighted by the 5-bit weights and summed in one register (no field overflows:
  31 * 32 and 63 * 32), then each field to float: the colour in 32nds of a step, so the texels'
  dither still averages out.
- **Relief and land:** the four codes' table entries blended in float with the same weights (as
  floats, summing to 32: the gain and the night's land term are divided by 32 to match).
  `rel = beta TB + alpha TA`, `br = max(bright - rel G / 32, 0.25)`. All four codes 255 (open
  water): no slope and no land, nothing read from the table.
- **Only what shows:** the slope only by day (k > 0); the land fraction only where the night shows
  (k < 1) or for the glint; at k = 1 the colour is the day colour alone, at k = 0 the night colour
  alone, between them the blend; the lights only where k < 1, and nothing more when the four codes
  are 0.
- **Lights:** the codes blended as integers with the same weights (`q`, up to 255 * 32), then
  `ql = q / (255 * 32)`, `lg = (ql (lin + (1 - lin) ql)) * gain (1 - k)` (lin 0.15 since 28 Nov 2026,
  6.3; 0 is the square, as before) and `col + lg (lc full - lc col)` per channel (the screen
  blend). The gain is 0.9 on level 0 and 0.9 * `Style::farLightsGain` (3) on level 1, held to 2.47 (6.3): level 1's
  "square of the mean square root" makes a lone town 256 times fainter than on level 0, so without
  it the night side dims as a pinch pulls back past the switch (preview_earth.py has 1).
- **Glint:** the reflected ray's cosine to the Sun as `rs = sqi sd + dsi`, with
  `dsi = (As + Rs u - Fs u^2) / |d|` (the row's A, R and F dotted with the Sun once a span) and
  `sqi = 2 sqrt(D1) / |d|` (`-(d.n) |d| = sqrt(D1)`), `1 / |d|` as `|d| / |d|^2`; above 0.6 (below,
  rs^16 is under 1/128 of a step) `g = rs^16 max(sd, 0)`, then `col += gc g (1 - L) k`.
- **The limb (thinner than the flat colours'):** with edge the sin^2 of the view's angle to the
  ground (`1 - D1 inv`), the haze `w = haze edge^12` (TexParams::haze 0.5: the rim's as before)
  and `keep = (1 - limbDark edge^4)(1 - w)` (limbDark 0.25); `lit = (0.78 k2 + 0.22) w` as before.
  The flat colours' `w = edge^3 / 2` and `(1 - 0.3 edge^2)` washed over the whole disc and most of
  the view from outside (on the Tab5 the ocean came out (59, 103, 144) where the texture holds
  (30, 72, 112)); edge^12 keeps the haze to about the outer twentieth of the disc's radius in the
  ISS's view and to the horizon from outside. In single precision as written: e2 = edge edge,
  e4 = e2 e2, `w = ((e4 e4) e4) haze`, `keep = fma(-limbDark, e4, 1) (1 - w)`.
- **TexRay** (when the caller wants it, for 6.2): each ray's place on its face (iu, iv as the
  fetch has them), its bilinear green (the blend's G field, 32nds of a step), the face (4 f; 0xFF
  off the Earth) and the texture colour's share in its colour, `m = clamp(((2 br k) keep)[1.07]
  32, 0, 255)` (the [1.07] in the footprint; 32nds: m 64 is the texture as fetched, at br 1 by
  day). The night's share and the lights' are left out: the detail is by day. With live clouds, `(2
  br k)` times `1 - A` (the cloud's opacity) before the limb: what the cloud leaves of the ground, so
  that the detail doesn't sharpen the ground under a cloud (CLOUDS.md 11.1).
- **Switches** (`Style`): earthRelief, earthLights, earthGlint, reliefGain, earthLevelTexels,
  farLightsGain, earthDetailPx; their costs in section 7. The clouds over it: clouds,
  cloudShadows, cloudOpacity, cloudFarTexels (CLOUDS.md 11).
- **Lines:** with the texture the coastlines fade by day to `Style::coastDayAlpha` (0.2) of their
  alpha and the graticule to `gridDayAlpha` (0.5), across the shading's own terminator band
  (smooth(sd / 2 tw + 1/2) at each piece's middle): the 1:110m outline is crude against the
  imagery's own coasts by day, and still wanted at night.

### 6.2 The texture's lightness per pixel (kernels::detailBlocks; globe_kernels_detail.S)
Rays every 4 pixels see a texel smaller than that only now and then: towards the limb in the
satellite's view and towards the horizon from outside (where the ground is foreshortened) the
texture came out smeared and blocky, its detail aliased between the rays. Where a texel is
smaller than `Style::earthDetailPx` (2) pixels on the screen, the 4 x 4 block is drawn again with
the texture's green - bilinear at each pixel's own place on the face - in place of the rays':

```
the block: its four rays on one face (TexRay::face), by day (their m summing to 16 or more),
           wholly inside the frame, and the rays along its top or left edge spanMin = 128 /
           earthDetailPx 32nds of a texel or more apart (iu or iv): a texel under earthDetailPx px
place, rays' green at pixel (k, r), centres (k + 1/2, r + 1/2) / 4 of the way across:
           bilinear in the four rays' values, as a + r ar + k (ak + r akr) (globe.cpp sets these
           up: whole 32nds of a texel for the place, exact for the green)
per pixel: the texel (i0, j0) = (iu >> 5, iv >> 5) and its neighbours' greens g = c & 0x7E0;
           top = g00 32 + (g01 - g00) fu, bottom likewise, g = top 32 + (bottom - top) fv
           (2^-15 of a step); dg = ((g - y) m) >> 7, dh = dg >> 1
           red = V_r + dh + t, green = V_g + dg + t, blue = V_b + dh + t, each clamped to its range,
           packed: V the block's blend as expandRow565 makes it (the same columns, steps and
           dither t), so a block with m 0 is the blend's own pixels
```

dg is the texture's change in green times the rays' share of it (m / 32: their br, terminator,
limb and footprint), in the blend's 2^-14 of a step; red and blue get half (a step of theirs is
two of green's), so the detail is a change of lightness, the same in each channel. The colour (the
hue) stays the rays', blended: a pixel's own hue changes little across a texel the rays miss, and
the luma prototype was as close to every-pixel shading as the full colour's (tools/render_globe,
28 Nov 2026), nearest texels or one axis bilinear were blocky. By night (m 0) there is no detail.
Only grids of S = 4 (with S = 2 the rays are 2 pixels apart); the pages' block rows take the
columns blockRow4 leaves in its work (kernels::rows4Cols), wider frames each pixel row's own.
Why 2 pixels and not 4 (every texel the rays miss): the cost, section 7.1. About 2/3 of the
blocks' visible gain (against shading every pixel, tools/render_globe) comes from the texels
under 2 pixels: the rim's blockiness; 2-4 pixel texels further in stay the rays'.

The assembly is scalar (the texels' gather has no PIE form): per pixel the place (8), the four
texels (9), the lerps (12), the detail (6), the channels and their range (10), the pack and store
(8) and the steps (6), about 58 instructions; a block's row about 50 more; CPI 1.03.

### 6.3 The night (28 Nov 2026; TexParams' night fields, globe.cpp's earthLevel)
Until 28 Nov the textured night kept the flat colours' night (Style::oceanNight (12, 23, 36), landNight
(23, 34, 41)), a trace of the day colour (0.06-0.09 of it), the footprint's full lift and a faint
blue-grey cloud deck (0.15, 0.165, 0.20): on the Tab5 the night side was a flat grey-blue wash (the sea
(26, 42, 56), land (31, 44, 51), clouds (40, 45, 55)) and the towns' lights hardly stood out. Now, with
the texture only (the flat colours are bit for bit as before):

| | was | now |
|---|---|---|
| sea at night (TexParams::nightOcean, 0..1) | oceanNight | (0.012, 0.022, 0.060): a moonless navy |
| land at night (nightLand) | landNight | (0.040, 0.042, 0.048): charcoal, a shade above the sea |
| the day colour's trace (nightMul) | (0.06, 0.07, 0.09) | (0.045, 0.050, 0.060): deserts, snow and coasts still read |
| the rim's light at night (rimNight; lit = ((1 - r) k2 + r) w) | 0.22 | 0.06 |
| the glow past the limb at night (glowNight, the same form) | 0.18 | 0.06 |
| the footprint's lift (footLift, of the flat (4, 5, 6)) | 1 | 0.25 (its x1.07 still marks it by day) |
| the footprint's outline at night (Style::footprintNightAlpha) | 1 | 0.5, across the terminator as the lines' day fade |
| the lights' curve, lg = ql (lin + (1 - lin) ql) gain (1 - k) | ql^2 (lin 0) | lin 0.15: the fainter towns lifted |
| level 1's light gain | 0.9 x 3 | held to 2.47 so its capped code 155 stays at lg 1 (below) |
| clouds at night (cloudNight) | (0.15, 0.165, 0.20) | (0.048, 0.054, 0.074): faint and cool |
| the lights through an opaque cloud | 35% | 50%: a town's glow under the deck |
| the clouds lit past the ground's terminator (cloudLift, in sd) | 0.04 | 0.055: the twilight band keeps its warm decks |

The sea at night on the screen is now (5, 12, 27) where it was (19, 37, 59) (test_globe's
textured_night_is_dark_and_its_lights_roll_off, an all-sea texture), the land about (13, 15, 15) plus its
trace; space stays (11, 15, 19), so the night disc reads against it by its navy sea and the subdued rim.
"Roll off, never clip": the screen blend col + lg lc (full - col) stays within full scale while lg <= 1;
the curve lifts code 155 (level 1's cap, tools/gen_earth.py's FAR_LIGHTS_CAP) from 0.369 to 0.406, so
level 1's gain is held to 1 / 0.406 (2.47, not 2.7). Tuned by eye on tools/render_globe's scenes
(glasgow_night, cairo_night, tokyo_night, europe_dusk, chase_night, chase_dusk; the previews of 28 Nov are
in the scratchpad's night/ folder): 0.008-0.012 navy was nearly black on the disc, (0.03-0.04) land with
0.035 of the day colour read olive-brown; lin 0.35 lit the whole of France as a veil from outside, 0.15
only the fainter towns; the cloud lift 0.04 left the twilight decks dark brown against the darker night,
0.055 keeps them a warm tan (a redder sunset tint read dusty pink). The cost: the lights' curve, three
instructions a lit ray (+0.1 to +0.3 ms at night); the rest is constants.

## 7. Cost on the P4 (modelled: tools/globe_prof; to be measured on the Tab5)

The estimate (about 150 operations a ray, 110 lean) was close: the assembly spends about 120
instructions a ray more than the flat colours with everything on (shading 163-179 instructions a
ray before, about 300 after; CPI 1.16 in the in-order model). A frame's shading, one-core cycles
(tools/globe_prof, the Tab5's page frame, the ISS 16 s after 16:04 UTC on 27 Nov 2026, frame 4 at
60x; ms on the Tab5 are these / 2 cores / 360 MHz):

| | chase, zoom 1 | satellite's view, zoom 1 |
|---|---|---|
| flat colours (before) | 7.33M | 4.64M |
| the texture, no switches | 10.08M (+2.75M, +3.8 ms) | 6.25M (+1.61M, +2.2 ms) |
| + relief | +0.58M (+0.8 ms) | +0.30M (+0.4 ms) |
| + lights | +1.07M (+1.5 ms; much of this frame is night) | +0.57M (+0.8 ms) |
| + glint | +0.55M (+0.8 ms) | +0.48M (+0.7 ms) |
| everything (the default) | 12.28M (+4.95M, +6.9 ms) | 7.59M (+2.95M, +4.1 ms) |
| texture lines read in (L2 misses) | 1,727 | 2,785 |
| ... from the PSRAM copy | +1.1 ms | +1.8 ms |
| ... from the flash in place (x2.8 a line, unmeasured) | +3.1 ms | +5.0 ms |

At zoom 3 (S = 2, level 1) the shading goes 6.98M -> 11.0M (chase) and 8.69M -> 14.0M (the
satellite's view), with 2,440-2,500 texture lines (1.6 ms). Level 0 there instead: 27,458 lines,
17.7 ms (49 ms from the flash); at zoom 2, 14,259 lines (9.2 ms) against level 1's 1,908 (1.2 ms).

Where the instructions go, a ray: the face and warp about 26 (the land mask's face, words and
blend were about 30); the fetch's integer half 53 (place and weights 16, four halfwords spread
and blended 26, four codes and the water test 9); the slope 32; the land 21; the colours 7-20;
the lights about 32 where there are any; the limb, footprint and store 21. Two neighbouring rays
fetch the same four texels only 22-32% of the time (the chase's distance, the satellite's 7 km
rays against 20 km texels), too seldom to keep them for the next ray.

### 7.1 The second look (28 Nov 2026; tools/globe_prof, the page frames, the outside view at 30 degrees)
The regrade (section 5) is data only: the same reads. The thinner limb and each ray's TexRay
(6.1): 0.9M one-core cycles a frame in the view from outside, 0.5M in the satellite's (+1.3 and
+0.7 ms). The per-pixel detail (6.2), by its threshold, and the model's Earth and lines on the
Tab5 (compute / 2 + PSRAM + texture, the model that matched the Tab5 on 28 Nov 2026):

| | from outside, dusk | satellite's view, dusk | from outside, noon | satellite's view, noon |
|---|---|---|---|---|
| before (HEAD 3820120, the first look) | 59.0 ms | 39.0 ms | 54.7 ms | 37.3 ms |
| the limb and TexRay, no detail | 60.3 (+1.3) | 39.6 (+0.6) | 56.0 (+1.3) | 38.0 (+0.7) |
| detail where texels < 2 px (the default) | 63.5 (+4.5) | 45.6 (+6.6) | 64.0 (+9.3) | 47.3 (+10.0) |
| < 2.5 px | 64.1 (+5.1) | 47.0 (+8.0) | 66.0 (+11.3) | 49.6 (+12.3) |
| < 3 px | | | 68.3 (+13.6) | 52.0 (+14.7) |
| < 4 px | 66.6 (+7.6) | 51.6 (+12.6) | 72.9 (+18.2) | 56.5 (+19.2) |

Dusk: the ISS over Glasgow at 16:04:30 UTC on 27 Nov 2026 (the frames of section 7), much of the
view at night (no detail by night). With live clouds the detail costs less (under a cloud a block
fails its test): docs/CLOUDS.md 11.4 has the frames with them. Noon: 80 minutes on, over the Gulf of Mexico at local noon,
every block by day: the worst case. In the noon frames at 2 px the detail is 5.8M (outside: 3.9M
the pixels, 51,700 of them, 1.8M the blocks' tests and set-up) and 6.6M cycles (satellite's
view: 70,300 pixels). The blocks' tests cost about 25 instructions each over every block on the
Earth (up to 40,000 a frame) whatever the threshold.

## 8. Levels

The device: level 1 once the rays are more than `Style::earthLevelTexels` (1) level-0 texels
(20.7 km at a face's centre) apart on the ground nearest the eye, `(|E| - 1) S / F`: the satellite's
view at zoom 1 (7.4 km) and the view from outside use level 0, the satellite's view from about
zoom 1.15 on level 1. Past one texel level 0 only adds cache misses (section 7: 9.2 ms a frame at
zoom 2, 17.7 at zoom 3). RenderInfo::earthLevel says which a frame drew.
(`tools/preview_earth.py` switches at 2.5 texels, `ray_spacing_km`: its zoom-4 scene is level 0.) A per-ray choice towards the limb (where
the rays spread out on the ground: `edge` = sin^2 of the view angle, already computed, above
about 0.9) would also be cheap: one compare and a second set of constants.

## 9. Where it lives

Changed 29 Nov 2026, for 640 a face (10.04 MiB): `earth` (subtype 0x40) at 0x5E0000, 0xA20000
bytes; app0 cut to 4.75 MB (0x4C0000; the image is 3.0 MB), coredump at 0x4D0000, `storage` moved
to 0x4E0000 (its element cache fetched again once; the facts are compiled in), and the unused
`clouds` partition gone. On the spare Tab5 at 640 with clouds: the outside view about 80 ms a
frame (79 at 512), the satellite's view about 50 (46); the live clouds' cube follows the texture
(OVERPASS_CLOUD_N0=640: CLOUDS.md), its build 2.0 s -> 3.1 s. Before that, decided 28 Nov 2026:
its own `earth` data partition at 0x720000, 0x6A0000 bytes, app0 cut to 6 MB (partitions.csv). `tools/flash_earth.sh PORT earth.bin` writes it once;
`src/data/EarthData.cpp` maps it at boot with `esp_partition_mmap` and checks the header (on the
spare Tab5: mapped at 0x40250000). The globe's first visit copies it into the PSRAM (6.4 MB,
64-byte aligned, timed in the log: `[earth] copied into the PSRAM in ...`) and reads the copy;
on a development build `##X` cycles the source - the PSRAM copy, the flash in place, none (the
flat colours) - and the `[globe]` timing lines say which and the level, so both can be measured
(the model, section 7: the flash costs 2-3 ms a frame more if a flash line is 2.8 PSRAM lines).
`##Y` cycles the switches (everything; no glint; no glint or lights; the colour alone) to measure
what each costs; `##K` compares the C and the assembly with the texture on (and the clouds as the
frames draw them); `##L` cycles the live clouds (on, with shadows, off: CLOUDS.md 11.3).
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
(`--sharpen A` and `--dither hash|bayer|none` override SHARPEN and DITHER, for trying them.)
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
- A separate winter colour set (snow) would need about 1.5-3 MB more. (Clouds came another way:
  today's, live, over the texture in its own 1.7 MB map: docs/CLOUDS.md.)
