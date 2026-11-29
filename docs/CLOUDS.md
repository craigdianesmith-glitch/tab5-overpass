# Live clouds

Today's real clouds over the globe's Earth texture (docs/EARTH_TEXTURE.md): a global infrared
mosaic fetched once an hour, turned into a cloud map on the Tab5, resampled onto the texture's
own cube map and shaded per ray over the ground. Phase A (28 Nov 2026) was the source, the
design and a host prototype: `tools/clouds_fetch.py` fetches and converts,
`tools/preview_clouds.py` renders it over the texture. Phase B (28 Nov 2026, section 10) is the
device's data side: lib/clouds (the decode, the cloudiness and the cube, plain C++, checked on the
host against clouds_fetch.py) and src/data/CloudData.cpp (the fetch, the swap).
Phase C (28 Nov 2026, section 11) is the shading: lib/globe's textured kernel in C and RV32
assembly bit for bit, the globe screen's map, label and switches, Settings' switch. Sources and
terms: LICENSES.md ("Live clouds"); the choices: DECISIONS.md (28 Nov 2026, live clouds).

## 1. In one table

| | |
|---|---|
| Source | NOAA/NESDIS GMGSI (Global Mosaic of Geostationary Satellite Imagery), longwave infrared, via nowCOAST's WMS |
| Fallback | EUMETSAT EUMETView, "Geostationary Ring IR10.8 um Image - Multimission" (WMS) |
| What it shows | infrared brightness temperature (cold = bright): clouds by day and by night alike |
| Fresh | hourly frames; frame HH:00 is on the server by about HH:35-HH:45 |
| Coverage | 72.7 S - 72.7 N (the polar caps have no data: clouds fade out over 3.5 degrees before it) |
| Request | one HTTPS GET, `image/png`, 8-bit grey, 2048 x 1024 (0.8 MB) or 4096 x 2048 (3.0 MB) |
| On the device | PNG -> cloudiness (8 bits) -> cube map on the Earth texture's faces and warp |
| Cloud map | level 0 the Earth texture's size: 640 a face on the Tab5 since 29 Nov 2026 (2.5 MB; 1.6 MB at 512), level 1 a quarter (160: 0.16 MB), in PSRAM, two held; `OVERPASS_CLOUD_N0` (lib/clouds/src/clouds.h) sets it, 512 by default (the host tests) |
| Shading | opacity and brightness from two 256-entry tables, lit by the Sun (sunset tint, lit past the terminator), faint grey at night, city lights dimmed under it; optional shadow and relief from one more sample towards the Sun |
| Cost | modelled on the Tab5 (section 11.4): from outside +3 ms at noon, +7 at dusk; the satellite's view +0.5 / +2.5; the shadows about +9 / +5 more |
| Offline | the map fetched last (since the start), with its age; faded after 6 hours, off after 24; none after a restart with no network |
| Licence | NOAA: open, attribution requested; contains EUMETSAT (CC BY 4.0) and JMA data: credits in LICENSES.md |

## 2. The source

### 2.1 What was looked at (28 Nov 2026)

| | shows | fresh | night | coverage | fetch | terms |
|---|---|---|---|---|---|---|
| **NOAA GMGSI LW IR, nowCOAST WMS** | IR brightness (~11-12 um) | hourly, ~45 min late | yes | 72.7 S-N, seamless | WMS GetMap, any size, PNG; no key | NOAA open data, attribution requested |
| EUMETSAT "worldcloudmap_ir108", EUMETView WMS | IR 10.8 um | 3-hourly, ~3 h late | yes | to ~80 degrees, seamless | WMS GetMap, PNG; rate limit 20 requests (headers) | EUMETSAT data policy: Core, CC BY 4.0 |
| EUMETSAT MTG FCI IR 10.5, EUMETView | IR, 1 km | 10 min | yes | Meteosat's disc only (70 W-70 E) | WMS | Core, CC BY 4.0 |
| NASA GIBS geostationary layers (GOES-East/West, Himawari band 13) | IR | 10 min | yes | no Meteosat: a gap over Europe, Africa, the Indian Ocean | WMS/WMTS | NASA open |
| NASA GIBS VIIRS / MODIS corrected reflectance | true colour | daily polar passes | no | gaps between swaths, swath seams, a day old | WMS/WMTS | NASA open |
| NASA GIBS MODIS cloud products (fraction, effective radius) | cloud properties | daily | partly | swaths, gaps | WMS | NASA open |
| NOAA GMGSI on AWS (noaa-gmgsi-pds) | the same mosaic | hourly | yes | as nowCOAST | NetCDF4, 7.3 MB an hour | NOAA open (NODD) |

True colour would look best but fails the point of the feature: it is a day old, has no night
side and has seams. Only a geostationary IR composite gives "the clouds now" over the whole
Earth, night included. Of the two global ones, GMGSI is fresher (hourly, under an hour late,
against 3-hourly and about 3 hours late), has more contrast at the same size (compare
tools/preview_clouds.py's outputs), and is a US government product; EUMETView's reaches further
towards the poles (to about 80 degrees) and is the fallback. GIBS's geostationary layers leave
Europe out (no Meteosat), and the MTG disc alone leaves the Pacific out.

### 2.2 The request

```
https://nowcoast.noaa.gov/geoserver/satellite/wms?SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap
  &LAYERS=global_longwave_imagery_mosaic&STYLES=&CRS=CRS:84&BBOX=-180,-90,180,90
  &WIDTH=2048&HEIGHT=1024&FORMAT=image/png            [&TIME=2026-11-28T02:00:00Z]
```

- **The answer:** `200`, `image/png`, 8-bit greyscale, not interlaced; 2048 x 1024 is 816 KB,
  4096 x 2048 3.0 MB, 1024 x 512 218 KB. No redirect. HTTP/1.1 works (HTTP/2 is offered, not
  needed). Served through CloudFront (`cache-control: max-age=240`).
- **TLS:** TLS 1.2, ECDHE-RSA-AES128-GCM-SHA256, the chain to DigiCert Global Root G2 (as
  EUMETView's). mbedTLS with the defaults handles it; Catalogue.cpp's pattern
  (WiFiClientSecure, `setInsecure()`, OVERPASS_USER_AGENT, wifiwatch::RadioTurn) fits, with the
  same reasoning (public data, checked for shape before it replaces the cache).
- **The frame's time:** GeoServer names it in a `Warning` header: `99 Default value used:
  time=2026-11-28T02:00:00.000Z ...` (without TIME) or `99 Nearest value used: ...` (with a
  TIME it doesn't have: it answers the nearest). Only the last ~8 hours are kept; older times
  return `No nearest value found` and an empty image.
- **Values:** grey 0-255, brighter = colder; open tropical sea ~55-65, cold cloud tops up to
  ~250. **255 is no data** (beyond the discs: above 72.7 degrees, and a patch at 60-75 S, 0-80
  E between Meteosat-9 and the next disc). At the discs' edges the server blends to 255 over
  about 1.3 degrees (a ramp that would read as a line of cold cloud: section 4.3 erodes it).
  `TRANSPARENT=TRUE` adds an alpha channel (1.0 MB) but leaves the 60-75 S patch at 255 with
  full alpha, so grey 255 is the test, and the alpha isn't needed.
- **Not JPEG:** the server's JPEG is progressive, which the P4's hardware decoder can't take,
  and its blocks would show in the thresholds. PNG needs a software inflate (section 4.1).
- **No key, no account, no documented rate limit.** Be polite all the same (section 3).

The fallback's request is the same with `https://view.eumetsat.int/geoserver/wms`,
`LAYERS=mumi:worldcloudmap_ir108` (RGB PNG, grey; 255 no data; its grey is mapped onto NOAA's
scale by `g * 1.255 - 24`, fitted on the two images' quantiles). Its headers state the rate
limit: `x-rate-limit-limit: 20`, `x-rate-limit-action: Delay excess requests 1000ms`,
`x-concurrent-limit-user: 8`.

## 3. Fetching

- **When:** on opening the globe if the map is older than an hour, and then once an hour while
  the globe is in use, at minute 50 of the hour plus a per-device offset of 0-9 minutes (frames
  appear by about HH:45, and a fleet of devices shouldn't all ask at once). Not when the globe
  hasn't been opened since the last fetch (clouds are for the globe only).
- **First a tiny request** (`WIDTH=2&HEIGHT=1`, ~100 bytes) to read the newest frame's time from
  the `Warning` header; the full image only when that frame is newer than the one held.
- **Retries:** a failure backs off (1, 2, 5, 15 minutes, then the hourly slot); a non-200 or a
  body that isn't a PNG of the asked size leaves the held map in place. After three failed
  hours, the fallback source (3-hourly, so asked at most every 3 hours).
- **Bytes:** 0.8 MB an hour (512 a face) or 3.0 MB (1024), 20-70 MB a day of use. Through the
  C6's SDIO link, a few seconds; in a background task (core 1, low priority), never in the
  frame's path.
- **At scale** (thousands of units): one relay could fetch once an hour (from the AWS NODD
  bucket, which NOAA pays the egress for), do section 4 once, and serve the finished cube
  (deflated: 1.0 MB for 512 a face, 3.5 MB for 1024). The device design keeps that open: the
  relay's output is section 5's file. Not needed for a first release.

## 4. From image to cloud map, on the device

Once a download, in a background task. Steps, as tools/clouds_fetch.py does them (float there;
on the P4 integer or float as noted, all single passes or small loops):

### 4.1 Decode
PNG to an 8-bit grey buffer in PSRAM (2 MB at 2048 x 1024, 8 MB at 4096 x 2048). Built: an
inflate of our own (lib/clouds/src/clouds_inflate.cpp, no third-party code), PNG's per-row
filters, 8 bits a channel, grey, grey + alpha, RGB, RGBA or palette turned to grey as Pillow's
convert("L") does (EUMETView's answer is RGB). A grey PNG (NOAA's) is inflated straight into the
image buffer, one filter byte a row more than the image, and each row unfiltered down into its
place: 10 KB of scratch, no window, no copies. Others go through a 64 KB window, a row at a time.
Measured: section 10.

### 4.2 Land and height
- **Land or sea** for each pixel, from the globe's own land mask (lib/globe's landmask.inc, 256
  a face): made once at boot into a 2048 x 1024 bit mask (256 KB, PSRAM). The 4096 image would
  need a mask of its own size (512 KB): cloudiness() reads one bit per pixel (words = w / 32);
  the device only takes 2048 today.
- **Ground height**: a static 720 x 360 byte grid (0.5 degree, 25 m steps, sea 0; 259,200 bytes,
  a const array in the app) made from ETOPO 2022 (`clouds_fetch.py --etopo`, from
  gen_earth.py's cache; CC0, already credited).

### 4.3 Cloudiness
Infrared shows the temperature of whatever is on top: cloud tops, or the ground. Clouds are
colder than the ground they cover, but the ground's own temperature varies a lot (a desert at
noon against the sea beside it, Siberia in a winter night, the Tibetan plateau), so a fixed
threshold marks deserts clear and cold land cloudy. So each pixel is compared with an estimate
of the clear surface under it:

1. **High ground to sea level:** on land, `g -= 8 x height in km` (grey a km: ~1.9 grey a
   kelvin, ~4.5 K a km at the surface). Without it Tibet reads as one big cloud.
2. **Blocks** of 16 x 16 pixels (2.8 degrees; 32 x 32 at 4096), land and sea apart: each the
   warmest (lowest) of its 4 x 4 sub-blocks' means over the pixels of that kind (a sub-block
   needs a quarter of its pixels of that kind). One pass over the image: per sub-block a sum and
   a count for each kind; then a 128 x 64 grid for each kind.
3. **The warmest within +-2 blocks** (14 degrees), wrapping in longitude: somewhere near, the
   sky is usually clear, and that's the surface's temperature here.
4. **Capped by the latitude:** each block row's warmest (the 10th percentile of its blocks,
   smoothed over +-2 rows) plus 28 grey (sea) or 60 grey (land: winter land under an inversion is
   far colder than its latitude): a window wholly under one big cloud deck doesn't take the
   deck for the ground.
5. **Smoothed** (3 x 3 box), then bilinear back to the pixels; each pixel takes its own kind's
   estimate (the other's where its kind has none near: small islands, inland seas).
6. **Cloudiness** `c = max((d - 14) / 46, (g - 150) / 55)`, `d = g - surface`, clamped to
   [0, 2]: 0 clear, 1 where a cloud turns opaque, past 1 how much colder (higher, thicker) it is
   (used for the brightness and the relief in section 6). Stored as `round(127.5 c)`.
7. **No data:** pixels within 1.3 degrees of grey 255 are no data too (the server's ramp, 2.2),
   and the cloudiness fades to 0 over 3.5 degrees before it (a box blur of the mask, twice), so
   the polar caps' clouds thin out instead of stopping on a line.

Steps 2-5 work on grids of 8,192 blocks, a few milliseconds; step 6 is a pass over the pixels
with the surface and height bilinear (incremental along a row): about 25 instructions a pixel,
0.15 s for 2048 x 1024 on one core (0.6 s for 4096).

What it can't do: thin cirrus over a warm sea looks like a little cloud (it is one, thin);
fog and low stratus at night are nearly the ground's temperature, so they show faint or not at
all (a limit of IR: true colour shows them, by day). The mosaic's seams between satellites
show as small steps in brightness (e.g. at ~93 E between Meteosat-9 and Himawari), and the
discs' edges are a little colder (limb cooling).

### 4.4 Onto the cube map
For each stored texel of each face (EARTH_TEXTURE.md 4: the same faces, axes, warp and 1-texel
border; level 0 N = 512 or 1024, level 1 N = 128), its direction, its geodetic latitude and
longitude (as gen_coastlines.py/gen_earth.py), and the cloudiness sampled there: level 0 the
mean of 2 x 2 bilinear samples, level 1 of 8 x 8 (clouds_fetch.py's `build_level`). The inverse
warp is the same for every row and column: a table of N + 2 values. Latitude and longitude
need an atan2 and an atan a texel (a fast polynomial is plenty: 0.01 degree is a tenth of a
texel): about 60-80 instructions a texel, 0.35 s for 512 a face (1.6M texels), 1.3 s for 1024.

At 512 a face, level 0's texels are the Earth texture's level 0 (same N, same stride 514), so
the shading reuses the Earth fetch's i0, j0 and weights (section 6.1).

### 4.5 Memory
| | 512 a face | 1024 a face |
|---|---|---|
| the map in use (level 0 + level 1) | 1.69 MB | 6.42 MB |
| while building: the image + the new map | 2 + 1.69 MB | 8 + 6.42 MB |
| or built face by face (6 requests, below) | 0.5 + 0.28 MB | 1.8 + 1.1 MB |
| land bit mask (boot) | 256 KB | 256 KB |

The 1024 map's whole-image build needs 14.4 MB of PSRAM at once on top of the Earth's 6.4 MB
copy and the frame buffers: too much. **Face by face**: fetch each face's latitude-longitude box
(+7 degrees for the surface estimate's window) as its own GetMap request (`BBOX` and
`WIDTH/HEIGHT` at the same 0.088 degree a pixel: the four side faces span exactly 90 degrees of
longitude and +-45 of latitude; the two polar faces 35.3-72.7 degrees at all longitudes), build
that face into a 1 MB buffer and swap it in: at most 1.8 MB of image and one face of map at
once, and a face that changes mid-frame changes whole. The surface estimate's zonal step then
uses the request's own rows (90+ degrees of longitude: enough). About 45% more pixels than the
whole image (the margins and the polar faces' overlap with the side faces): 4.3 MB an hour. The prototype fetches whole images
(`--face 1024` asks for 4096 x 2048).

**Choice:** 1024 a face if the PSRAM budget allows (it is the difference between a soft blur and
clouds with edges at the ISS's height: preview `glasgow_512_1024_noshadow.png`), else 512.
Both through the same shader (section 6.1).

## 5. The cloud map's format (clouds.bin; the device keeps the same layout in PSRAM)

Little-endian, 64-byte header, then the levels (each 6 faces of (N + 2)^2 bytes, rows along b,
columns along a, as earth.bin's level, one byte a texel):

| offset | type | |
|---|---|---|
| 0 | char[4] | "OVPC" |
| 4 | u16 | version, 1 |
| 6 | u16 | header bytes, 64 |
| 8 | u8 | bytes a texel, 1 |
| 9 | u8 | levels, 2 |
| 10 | u16 | source: 1 NOAA GMGSI, 2 EUMETSAT |
| 12 | u32 | the frame's time, Unix seconds UTC |
| 16 + 12 L | u16 N, u16 stride, u32 face bytes, u32 offset | level L (two) |
| 40 | f32 x 2 | warp C0, C1 (1.2, -0.2: EARTH_TEXTURE.md's) |
| 48 | u32 | the file's total bytes |
| 52 | u32 | CRC-32 (zlib's) of the bytes after the header; 0 not set (clouds_fetch.py's files). The device sets it on every map it builds, and the flash cache is read only with it right |

The value is the cloudiness, `round(127.5 c)`, c in [0, 2]. 512 a face: 1,686,640 bytes;
1024: 6,417,520.

**No flash cache (since 28 Nov 2026).** There was one: the last map written into a `clouds` data
partition (subtype 0x41, 0xDC0000, 0x1A0000 bytes), 412 sectors of 4 KB a few a second while the
globe and the dome were closed, and read back at boot. On the Tab5 the pass table flickered for the
two minutes a write took: each sector erase stalls the DPI panel's vsync interrupt (not cache-safe in
the prebuilt Arduino framework), so the panel drops refreshes. The partition stays in the table,
unused (moving "storage" would clear the element cache); the device fetches a map once at the start
instead (section 3), so one is there by the time the globe opens. With no network at the start
there are no clouds until there is. The elevation grid is const data in the app.

## 6. Shading (what tools/preview_clouds.py does; the recommended device version)

After the Earth's colour (EARTH_TEXTURE.md 6: day, night, glint), before the lights' screen
blend and the limb's haze. P the surface point, sd = P . sun, k the Earth's terminator,
`invTw`, `smooth` as there:

```
v32     = bilinear cloudiness at P, 5-bit weights as the Earth's (0..8160)
v       = v32 >> 5                                                   // 0..255
A, TB   = OPACITY[v], BRIGHT[v]                                      // two 256-entry float tables
-- optional: one sample towards the Sun (shadow and relief), section 6.2 --
kc      = smooth(sd + 0.04)                                          // lit ~2 degrees past k (0.055 since 28 Nov: 11.7)
sdl     = max(sd + 0.04, 0)
cb      = (0.52 + 0.48 min(sdl / 0.45, 1)) TB  [x relief]           // dimmer as the Sun gets low
warm    = clamp(1 - 5 sdl, 0, 1)                                     // the last ~10 degrees
dayc    = (0.97, 0.98, 1.00) cb (1 - warm + warm (1.00, 0.76, 0.58))  // a sunset tint
cc      = (0.15, 0.165, 0.20) + (dayc - (0.15, 0.165, 0.20)) kc      // faint grey at night ((0.048, 0.054, 0.074) since 28 Nov)
col     = col + (cc - col) A                                         // over the ground
lights  = lights (1 - 0.65 A)                                        // dimmed, a glow left (1 - 0.5 A since 28 Nov)
then the lights' screen blend, the limb, the footprint: unchanged
```

- `OPACITY[v] = 0.97 smoothstep(0, 1, v / 127.5)`; `BRIGHT[v] = 0.76 + 0.24 clamp(v / 127.5 - 1)`
  (a just-opaque low cloud a little grey, the coldest tops white). Tables, so the look is tuned
  without new data (Style knobs: a gain on opacity, the night colour, the tint).
- Clouds stay lit past the ground's terminator (tops at ~8 km see the Sun ~3 degrees after the
  ground), go warm as the Sun sets on them, and by night are a faint blue-grey: the weather is
  still there to see, the city lights win (they shine through at 35%, diffused).
- The glint is under the cloud (it is part of `col`, so the cloud covers it).
- Lines (coastlines, graticule) stay over the clouds.

### 6.1 The fetch on the device
At 512 a face: the Earth fetch's `i0, j0` (5-bit `fu, fv`) and weights index the cloud level
too (the same stride, 514): address `cloud[f] + j0 514 + i0`, four `lbu` (two pairs of adjacent
bytes), `v32 = w00 c00 + w01 c01 + w10 c10 + w11 c11` (0..8160), `idx = v32 >> 5`, two `flw` from
the tables: about 14 instructions. At 1024: the same `iu` from the Earth's fma, then
`iu' = 2 iu - 16` (the texel centre at twice the scale), `i0' = iu' >> 5`, `fu' = iu' & 31` and
its own weights: about 28. On level 1 (the Earth's level 1, N = 128) the cloud level 1 shares
everything (14).

### 6.2 Shadows and relief (optional: `Style::cloudShadows`)
One more sample of the cloudiness, at the ground point towards the Sun whose cloud would shade
it: `Ps = P + (sun - P sd) min(H / sd, M / sin z)`, H = 7 km, M = 60 km (the offset's cap with
the Sun low: the shadow long and soft). Ps needs no normalising (the face projection divides by
the major axis anyway). Then:

```
As      = OPACITY[vs]
br     *= 1 - 0.55 As (1 - A)                         // the ground in the cloud's shadow
cb     *= clamp(1 - 1.6 (vs - v) / 255, 0.55, 1.15)   // a cloud's side away from the Sun darker
```

The second line is the relief: the stored value grows with the cloud top's coldness (its
height), so the step towards the Sun is a slope; it gives cloud decks their texture at low Sun
and fades to nothing with the Sun high (the offset shrinks to under a texel), as in real
photographs. It is the difference between a white sheet and weather (preview
`glasgow_512_1024_noshadow.png`, right: without). Cost: the face choice, the one division, the
warp and the fetch again (about 55 instructions) plus about 20.

### 6.3 Near the limb
The rays spread out on the ground towards the limb (30-200 km apart in the last tenth at zoom 1)
and the clouds' contrast aliases into stairs. The prototype's rule, `edge > 0.80` (edge = sin^2 of
the view angle), fits the satellite's view but not the view from outside, where it takes most of
the middle distance to level 1 and blurs it for nothing (there the rays are still close on the
ground). The device's rule is the cause itself: a ray's spacing on the ground along the view,
`tn (S / F) / cos(view to ground)` (tn the distance along the ray in units of its |d|; with the
stereographic lens |d| cancels), past `Style::cloudFarTexels` (1.5) level-0 texels takes level 1:
`tn^2 > K (1 - edge)` with K per frame, two multiplies a ray (section 11.1).

## 7. Cost a ray, and a frame (estimated; to be measured)

| | instructions a ray |
|---|---|
| fetch at 512 (reusing the Earth's i0, j0, weights) | ~14 |
| fetch at 1024 (own indices and weights) | ~28 |
| the tables, kc, cb, the tint, the blend, the lights | ~38 |
| **clouds, no shadow** | **~52 (512) - 66 (1024)** |
| + shadow and relief (second face, division, warp, fetch; offset; two blends) | ~75 |
| **clouds with shadow and relief** | **~125 - 140** |

Against the Earth texture's ~120 a ray for everything (EARTH_TEXTURE.md 7: +4.1 ms the
satellite's view, +6.9 ms the chase), by the same ratio: **without shadows +1.8-2.3 ms (the
satellite's view) / +3.0-3.8 ms (chase); with them +4.3-4.8 / +7-8 ms**, plus the cloud map's
PSRAM lines: one byte a texel, so at 512 a quarter of the Earth's lines (+0.5 ms), at 1024
about as many (+1.8 ms); the shadow's sample is mostly in the same lines (it is at most 6 texels
away). The frame was 48-57 ms with the texture (DECISIONS.md, 28 Nov): clouds with shadows take
it to about 55-67 ms. Hence the switches: `Style::clouds`, `Style::cloudShadows`, and an
assembly version alongside the Earth's (globe_shade_tex_fpu), bit for bit with the C.

## 8. With no network, and the age

- **No network at boot:** no clouds (the globe as without them) until a fetch works, and nothing
  on screen claims clouds. (No flash cache: section 5.)
- **The age shows** on the globe, small, by the attribution: "Clouds 02:00 UTC, NOAA" (local
  time if the screen uses it); older than 3 hours: "Clouds 7 h old".
- **Stale:** past 6 hours the clouds fade (opacity times a factor falling to 0.4 at 24 hours,
  the age shown in amber); past 24 hours, off (weather that old is wrong more than right).
- **Settings:** Live clouds on/off (off: no fetches at all), and the shadows.

## 9. The prototype, and the device step

```
PY=VENV/bin/python   # numpy and Pillow, as gen_earth.py
$PY -I tools/clouds_fetch.py --dl DL --out OUT --etopo EARTH_CACHE/etopo.npy [--face 1024] [--source eumetsat]
$PY -I tools/clouds_fetch.py --png DL/noaa-.../ir.png --out OUT          # again, offline
$PY -I tools/preview_clouds.py --earth EARTH_OUT/earth.bin --clouds OUT/clouds.bin --out PREVIEW [--compare] [--no-shadow]
```
Scenes: `glasgow_noon` (the ISS's view over Glasgow with a noon Sun), `glasgow_frame` (the
same at the frame's own time: night), `atlantic`, `europe_dusk`, `chase_scotland`,
`outside_zoom4` (East Asia by day at the frame's time), `outside_zoom12` (the whole disc,
day, dusk and night). The Sun is each scene's; the clouds are the frame's (a noon scene from a
02:00 frame shows real clouds under a made-up Sun).

The device step needs:
1. A PSRAM budget check: 1024 a face (6.4 MB) beside the Earth's copy, or 512 (1.7 MB). Done:
   512 (section 10).
2. A `clouds` partition at 0xDC0000 (partitions.csv) for the cache, and the elevation grid as
   const data. Done: tools/gen_cloud_elev.py writes lib/clouds/src/cloud_elev.inc.
3. src/data/CloudData.cpp: the fetch (section 3, Catalogue.cpp's pattern), the PNG inflate, the
   steps of section 4, the swap, the cache, the age. Done (section 10).
4. lib/globe: the fetch and shading of section 6 in shadeTexK and globe_shade_tex_fpu (C and
   assembly, bit for bit, the tables in Style), the limb's level switch, the switches; a host
   check against preview_clouds.py as preview_earth.py has. Done (section 11; the tables are
   lib/globe's, Style has the switches and the opacity's gain).
5. The attribution and age on the globe, the Credits lines (LICENSES.md), the Settings toggles.
   Done (section 11.3; the shadows are ##L's, not Settings').
6. Measure: the frame with clouds, with and without shadows, 512 and 1024; the build time a
   download; the fetch on the Tab5's WiFi. Modelled (section 11.4); the Tab5 is next.

## 10. On the device (phase B, built 28 Nov 2026)

What runs where:

| | |
|---|---|
| lib/clouds | plain C++, built for the Tab5 and the host alike: `clouds.h` (the format's constants, the decode, the land bits, the cloudiness, the cube, the header), `clouds_inflate.h` (the inflate, CRC-32), `clouds_schedule.h` (when to ask) |
| src/data/CloudData.cpp | the fetch, the build in the PSRAM, the swap, the flash cache; the API the globe will use (`map()`, `levelOf()`, `frameTime()`, `sourceName()`, `version()`) |
| where | the net task (core 0, priority 1), between its other jobs: `clouddata::service()` each pass; the main loop tells it whether the globe is on screen |
| test/test_clouds | host tests, `pio test -e native -f test_clouds` |
| tools | gen_cloud_elev.py (the elevation grid's .inc), clouds_fixture.py (the tests' fixtures), clouds_prof/run.sh (the P4 estimate) |

**The fetch, as built.** A check asks the source for a 2 x 1 image and reads the frame from the
`Warning` header; if it is newer than the map held, the 2048 x 1024 PNG is fetched with
`&TIME=` that frame (so the image is the frame the check saw), the answer's own `Warning` naming
the frame kept. HTTPS as Catalogue.cpp (WiFiClientSecure, `setInsecure()`, the app's mbedTLS in
PSRAM), User-Agent `OVERPASS_USER_AGENT` (the app's name and version, nothing else), connect 10 s,
handshake 20 s, reads 20 s, the body at most 4 MB into the PSRAM, the radio's turn held for each
request (wifi_watch.h `RadioTurn`, and nothing while the WiFi screen has the radio). The
schedule (`clouds::Schedule`, tested on the host): the slot at minute 50 + an offset of 0-9 (from
a CRC of the chip's MAC) of each hour, if the globe has been on screen since the last check; on
opening the globe when the last check is an hour old (a minute when there is no map yet); a
failure retried after 1, 2, 5 and 15 minutes, then the next slot; a source whose newest frame is
over 3 hours old counts as failed (not retried within the hour; the frame is still taken if it
is newer than the one held); after three hourly checks in a row have failed, EUMETView as well,
at most every 3 hours. A failure leaves the map in use as it was.

**The build and the swap.** In the net task: the land bits (made once at the first build and
kept: 256 KB), the decode, the cloudiness, the cube into the buffer the renderer isn't using,
its CRC, then one atomic pointer store. The map a pointer points at never changes afterwards; the
buffer it retired is written again only `kRetireMs` (5 s) or more after the swap that retired
it (in practice an hour). lib/clouds' loops call a hook every few rows that gives core 0's idle
task a tick every 50 ms.

**Against clouds_fetch.py** (test/test_clouds). The C++ is the Python's steps in single precision
in bounded memory, with three differences: the cloudiness is rounded to 8 bits before the cube's
bilinear samples (the Python keeps floats: so most texels match and the rest are 1 out), the
cube's bilinear weights are 11-bit fixed point, and the land bits come from the mask's bilinear
in float (one coast pixel of 2,097,152 differed on the frames tried). Measured on 28 Nov 2026's
02:00 NOAA frame and 00:00 EUMETView frame, whole: level 0 within 1 for all but 4 texels of
1,585,176 (mean |diff| 0.081 and 0.079, max 9 and 7: the texels around that pixel), level 1
within 1 but for one texel at 2 (mean 0.032). The committed fixture (a 1024 x 512 NOAA frame,
pixels doubled to 2048 x 1024): every compared value within 1. The test's tolerance: max 24, at
most 4 + 1 in 10,000 values over 1, mean under 0.15.

**Time.** On the PC (one core of a laptop): decode 12 ms, cloudiness 20-40 ms, cube 30-40 ms. On
the P4, estimated with tools/clouds_prof/run.sh (each step built as [env:tab5] builds it, run
under qemu with tools/globe_prof's cache model; one core at 360 MHz, nothing else running):

| step | instructions | compute | PSRAM | about |
|---|---|---|---|---|
| decode (NOAA's grey PNG) | 87 M | 0.30 s | 0.10 s | 0.4 s |
| land bits (the first build only) | 149 M | 0.58 s | - | 0.6 s |
| cloudiness | 290 M | 1.10 s | 0.38 s | 1.5 s |
| cube (512 + 128) | 463 M | 1.69 s | 0.10 s | 1.8 s |
| **a build** | | | | **about 3.7 s** (+0.6 s the first time) |

Longer in practice while the globe is up (its worker has core 0 at priority 2). The cube is
6.5 million bilinear samples (1040 x 1040 a face: level 0's 2 x 2 and level 1's 8 x 8 share
one grid) at ~33 instructions each in C, worked in tiles of 16 x 16 so that each reads a small
patch of the image (untiled, the polar faces read 97 MB of PSRAM lines a build); the cloudiness
is two passes over the 2 M pixels and the fade's box sums (most rows have no-data holes within
reach). Not yet tried: the cube's bilinear and the cloudiness pass in PIE assembly (eight 16-bit
lanes), and the polar faces' 8-fold symmetry (their latitude and longitude, ~70 instructions a
grid point).

**Memory (PSRAM).** Held: the map in use and the one before it (1.69 MB each) and the land bits
(256 KB): 3.6 MB once two builds have run (1.7 MB with only the cache read). While building, on
top: the PNG (0.8 MB, NOAA; 1.5 MB EUMETView), until it is decoded; the image (2.1 MB); the
cloudiness's scratch (0.84 MB: the valid mask and its erosion, the fade's rings, the block grids);
the cube's tables (48 KB). Peak about 6.6 MB, NOAA (7.4 MB EUMETView). Internal RAM: about 230 bytes.
Flash: about 340 KB (the elevation grid 259 KB, lib/globe's land mask a second time 48 KB, code).

**Check on the Tab5** (the log's `[clouds]` lines):
1. Boot with no cache: "no cached map; fetches at minute 5x". Open the globe: the 2 x 1 check
   and the PNG over its WiFi ("frame HH:00 UTC: N bytes in T ms"), then "built: decode, cloudiness,
   cube, CRC ... in all", against the estimate above; the frame a little under 1-2 hours old.
2. The globe's frame time while it builds (core 0 shared with the globe's worker): it should not
   change much (the build is priority 1 under the worker's 2), and nothing on the UI stalls.
3. Close the globe: "cached frame ... in the flash (T ms)" about a minute later; the home screen
   should not stutter while it writes (8 sectors a second). Reopen the globe during a write: it
   pauses, and carries on after.
4. Reboot: "cached NOAA GMGSI frame ... read in T ms"; `clouddata::map()` non-null at once.
5. The hourly slot: leave the globe open past HH:5x; the check comes, "the one held" if the
   frame hasn't changed, else a new build.
6. Offline: WiFi off at a slot: "no answer", retries at +1, +2, +5, +15 minutes.
7. PSRAM free in the build line: room left for everything else with the Earth's 6.4 MB copy.


## 11. The shading on the device (phase C, built 28 Nov 2026)

### 11.1 What a ray does (shadeTexK in lib/globe/src/globe_kernels.cpp is the definition)
Section 6's formula in single precision, the colours in RGB565 steps times 64 as the texture's,
with these choices, each the same in the C and the assembly:

- **The fetch is the texture's.** The cloud map's level with the texture level's N (level 0, 512,
  with the texture's level 0; level 1, 128, with its level 1) is indexed by the texture fetch's own
  place and 5-bit weights: `v32 = w00 c00 + w01 c01 + w10 c10 + w11 c11` (0 .. 8160). In the
  assembly a texel's cloud byte is at its texture word's address / 4 + `cdelta[f]` (4 bytes a texel
  to 1, the same rows), so the fetch is 4 bytes and 7 integer operations.
- **The far rays** (with the texture on level 0) take level 1: a ray's spacing on the ground along
  the view is `tn (S / F) / cos(view to ground)` (tn its distance in units of |d|; |d| cancels with
  the stereographic lens), and past `Style::cloudFarTexels` (1.5) level-0 texels level 0 aliases
  into stairs: far when `tn^2 > K (1 - edge)`, `K = (1.5 texel0 F / S)^2` per frame (globe.cpp),
  edge = sin^2 of the view's angle to the ground. Their place is the texture's `(iu + 48) >> 2`
  (32nds of a level-1 texel: its centres are level 0's / 4 + 3/8), bilinear one axis after the other
  (`cloudBilinear`: `top = c00 32 + (c01 - c00) fu`, the same below, `(top 32 + (bottom - top) fv) >>
  5`). The prototype's `edge > 0.8` (6.3) fits the satellite's view but took most of the view from
  outside to level 1 and blurred its middle distance; this rule gives the same rim in the
  satellite's view (1 and 2 texels compared: clean; 3 shows stairs) and keeps level 0 out to the
  horizon's last stretch from outside.
- **The tables** (`kernels::cloudTable()`): (opacity, brightness) by `v32 >> 5`: opacity `0.97
  smoothstep(v / 127.5)` but 0 below v 5 (under half a percent: rays under it skip the clouds - 40%
  of the 28 Nov map's texels), brightness `0.76 + 0.24 clamp(v / 127.5 - 1)`. Filled once before any
  core draws, in plain single-precision operations: the same bits on the PC and the P4. The opacity
  times `Style::cloudOpacity` (the stale fade).
- **The order:** after the ground's colour and the Sun's glint (so a cloud covers the glint), before
  the lights' screen blend (their gain times `1 - 0.65 A`) and the limb.
- **The texture's share** (TexRay::m, which the per-pixel detail scales its detail by) times `1 - A`:
  under a thick cloud the block fails the detail's test (its shares under 16), and the ground isn't
  sharpened through it.
- **Two shortcuts that are the formula's own values:** with the Sun high on the cloud (sd from
  `csdHi` up: where kc, the brightness's ramp and the warmth have all stopped changing, with 0.01 in
  sd to spare, so far past rounding that the values are the formula's exactly) the colour is `cb =
  cAB TB` times the day colour; with the tops unlit (kc's t not above 0: kc 0) it is the night colour.
  The known-answer hash did not change when each went in. Since 28 Nov both are told by the cloud's
  place in the light table (11.7): at or past its top, and at or below its foot.
- **Between them, the light table** (11.7): `cc = cb P + N` from the entry at sd's place.
- **Shadows and relief** (`Style::cloudShadows`, kTexShadows; off by default: 11.4): one more sample
  for the rays whose cloud tops are lit (kc's t > 0; since 28 Nov the light table's place > 0, the
  colour's own test: on the old test a boundary ray's colour read the sample of the ray before it in
  the assembly - tools/globe_pie_check found 3 values in 3.6M rays), at `Ps = P + (sun - P sd) off`, `off = H / sd`
  while `H <= M sd`, else `M` (the offset `H tan z` capped at `M sin z` with the Sun low: the
  prototype's `min(H / sd, M / sin z)` but for the sin z there, which saves a square root), its own
  face, divide and warp, level 1 for a far ray, bilinear one axis after the other; then `br *= 1 -
  0.55 As (1 - A)` and `cb *= clamp(1 - 1.6 (vs - v) / (32 255), 0.55, 1.15)`.
- **No map, or one that doesn't fit** (not "OVPC" version 1, level 1 not a quarter of level 0, the
  texture's N not the map's): the picture bit for bit as without clouds; RenderInfo::clouds says
  whether they were drawn. Without the texture (the flat colours) there are no clouds.

### 11.2 The assembly (globe_kernels_fpu.S)
One macro, `SHADETEX name, clouds, shadows`, makes three kernels: `globe_shade_tex_fpu` (the texture
alone: the same instructions as before the clouds, checked by disassembly), `globe_shade_texc_fpu`
(clouds) and `globe_shade_texs_fpu` (clouds and shadows); shadeSpan() picks by the flags. The pair
section works out each ray's far flag (two multiplies and a compare) and keeps it, the ray's sd and,
with the shadows, P on the stack for the tails. In each ray's tail (TEXTAIL) the cloud is fetched
between the relief and the day/night colour, where t4, fa6, fa7 and ft1 are free to carry the
cloudiness, A, the brightness and 1 - A to the blend after the glint; the far rays' level-1 fetch,
the night shortcut and the sample towards the Sun (SHADOWSAMPLE, at the tail's start, into the
frame) are out of line. Instructions, from tools/globe_prof's counts (the view from outside at
dusk): the pair 11 more; a ray's fetch about 32 (a far ray's 36 more); a cloudy ray's colour 19 with
the Sun high, 12 by night, about 52 in the twilight band, where at dusk most of them are.

### 11.3 On the screen (src/ui/GlobeScreen.cpp, SettingsScreen.cpp)
- `clouddata::map()` once a frame, before the frame's bands start: a map swapped in while a frame is
  drawn comes with the next. Its age: past 6 hours the opacity falls to 0.4 at 24 hours, past 24
  none (8).
- The attribution, small, under the satellite's lines: "Clouds 02:00 UTC, NOAA" (UTC as the globe's
  other times), "Clouds 7 h old, NOAA" past 3 hours, amber past 6; only when clouds are drawn.
- Settings, GLOBE: "Live clouds" on or off (saved as `clouds`, on by default). Off: none drawn,
  and `clouddata::setEnabled(false)` stops the fetches and the cache writes (the map held stays, for
  when it is on again).
- `##L` (development builds): on, on with their shadows, off, in turn; logged (`[clouds] the globe
  draws ...`), and the `[globe]` timing lines say which. `##K` compares the C and the assembly with
  the clouds as the frames draw them (its line says which).
- PSRAM: GlobeScreen's two landscape frames (3.7 MB) are now taken only without page mode, or for
  `##K`'s check of the canvas layout (given back after); see DECISIONS.md for the budget.

### 11.4 Cost (modelled: tools/globe_prof, the page frames, 28 Nov's 02:00 NOAA map at 512)
The Earth and lines on the Tab5 by the model that matched its frames (compute / 2 + PSRAM + the
texture's and clouds' lines), the outside view at 30 degrees and the satellite's view, zoom 1; dusk
the ISS over Glasgow at 16:04:30 UTC on 27 Nov 2026 (EARTH_TEXTURE.md 7.1's frames), noon 80
minutes on over the Gulf of Mexico:

| | no clouds | clouds (the default) | clouds and shadows |
|---|---|---|---|
| from outside, dusk | 63.5 ms | 70.6 (+7.1) | 78.4 (+14.9) |
| from outside, noon | 64.0 | 67.0 (+3.0) | 75.8 (+11.8) |
| satellite's view, dusk | 45.6 | 48.2 (+2.6) | 52.4 (+6.8) |
| satellite's view, noon | 47.3 | 47.8 (+0.5) | 52.3 (+5.0) |

No clouds is the frame as before them, to the cycle. The shading's instructions with clouds: from
outside 13.7M -> 17.8M at dusk, 12.1M -> 14.7M at noon; the satellite's view 7.0M -> 9.2M and 6.4M ->
7.8M. The per-pixel detail gets cheaper under clouds (from outside at noon 5.3M -> 4.3M, the
satellite's view 6.3M -> 4.9M: blocks under thick cloud fail its test). The cloud map's lines: +400 to
+500 a frame (+0.2 to +0.4 ms). Dusk costs most: from outside, 16,400 of 18,800 cloudy rays a tail
are in the twilight band and take the whole formula (about 52 instructions; 19 with the Sun high,
12 by night). The shadows' sample (its divide, face and warp, about 70 instructions a lit ray) is
+4.5 to +9 ms: off by default, on with `##L` to see it.

Done since (11.7): the cloud's light by sd from a table, -1.8 ms at dusk from outside. Next, not tried:
the opacity's gain folded into a per-look copy of the (opacity, brightness) table, with 1 - A beside
them (three instructions a cloudy ray, the same bits; now that prepareEarth() gives it a single place to
be made); the per-pixel detail's arithmetic in PIE (EARTH_TEXTURE.md 6.2; not tried in this step: no 32 x 32
vector multiply, so `(g - y) m` has to be split in 16-bit halves, and the four texels' gather stays
scalar, about 18 of its 58 instructions a pixel).

### 11.5 Bit for bit
tools/globe_pie_check (EARTH= the real earth.bin, CLOUDS= the real clouds.bin), both readings of the
PIE manual's open questions: shadetex 3 x 20,000 random spans, three in four with clouds (half of
those with shadows), synthetic maps (test/test_globe/synth_clouds.h, plausible and wild) over the
synthetic textures and the real map over the real texture, any far rule, gain and odd look (every
colour, lift, brightness, warmth, shadow and relief knob anywhere near and past its range): 0
differ; kat (the clouds' hash 0x5ac6e58c on the PC's C, the P4's C and the assembly, both levels,
without and with shadows); frames: the 82 frames without clouds hash exactly as before the clouds,
82 more with them (synthetic and real, both views and levels, every layout, the detail everywhere
and none, without and with shadows): 0 differ. Mutations of the new assembly: 90 tried, 87 caught,
3 equivalent by construction (the two early-outs below v 5, where the opacity table is 0 anyway,
and kc = 0 taking the between-path, whose fma(x, 0, n) is n). test_globe: the host C's hash, the
tables, no clouds as without them (a clear map, opacity 0, four kinds of map that doesn't fit, the
flat colours), an opaque deck (by day near white, by night dark grey, the detail gone from under
it), the shadows on the day side only, bands as whole frames.

### 11.6 Check on the Tab5 (in this order)
1. Build and flash as usual (pio run -e tab5; the image under 14,680,064 bytes; flash only when the
   log shows the Tab5 idle). Boot: `[clouds] cached ... read` or `no cached map`.
2. `##O` (from outside at 60x), wait for the map (`[clouds] ... built`), then the `[globe]` lines:
   they now name the clouds; Earth and lines against 11.4 (outside about 67-71 ms; the frame about
   +3 to +7 ms over the 56-57 ms measured before the second look's detail).
3. `##K` with clouds: `PIE check (..., clouds)`: 0 of 921,600 pixels differ, canvas and page layouts;
   the line also proves the landscape frames are borrowed and given back (no `no room` line).
4. `##L` twice (shadows), `##K` again: 0 differ; note the frame time (+5 to +9 ms by the model). `##L`
   (off): the frame time back to the no-cloud figure.
5. `##V` (the satellite's view), `##S` screenshots by day and at night: the clouds' look against
   tools/preview_clouds.py's and the host previews; the label "Clouds HH:00 UTC, NOAA" under the
   satellite's lines; city lights through the clouds at night; no seams at the cube's edges.
6. Settings: "Live clouds" off - the globe without clouds and no `[clouds]` fetch lines at the next
   slot; on again - the map comes back at once. Reboot: the switch remembered.
7. The PSRAM: the `PSRAM free` in the `[clouds] ... built` line with the globe open (page mode). The
   big buffers are 17.8 MB of the 32 (20.8 during a build: DECISIONS.md); what is left is the rest of
   the app's and the heap's, so the figure itself is the measurement.

### 11.7 The clouds' light by the Sun's height (28 Nov 2026; kernels::CloudLight)
Between the night (kc 0) and the Sun high on the cloud (sd >= csdHi), a cloud's colour depends on sd
but for its brightness TB (and, with the shadows, its relief): `cc = cb P(sd) + N(sd)`, `cb = TB
[relief]`, `P = kc D X` (kc the cloud's terminator, D its diffuse light `0.52 + 0.48 min(sdl / 0.45, 1)`,
X the sunset's tint on the day colour), `N = (1 - kc) night`. At dusk from outside most cloudy rays are
in that band (16,400 of 18,800 a frame) and took the whole formula, about 52 instructions; now:

- **A table of P and N** (8 floats an entry: P r g b, 0, N r g b, 0) at the middle of each of 512 steps
  across the band, from `lo` (kc's t 0: sd = -ckcO / invTw, -0.16 with the look) to `hi` (csdHi, 0.405),
  made by cloudLight() with the formula's own single-precision operations (the same bits on the PC and
  the P4). The ray's place `t = sd scale + off`: at or past 512 the high Sun's shortcut, at or below 0
  the night's, between them entry (int) t, `cc = fma(cb, P, N)`, then `col + (cc - col) A` as before.
  The decision by t replaces the csdHi and kc tests (and the shadows' sample is taken on t > 0 too).
- **512, not 128:** nearest entries of 128 (2.2 of 255 from the formula at worst) and 256 (1.1) showed as
  faint bands across a twilight deck from outside (chase_dusk), 512 (0.55) as smooth as the formula;
  test_globe's cloud_light_matches_the_formula holds it under 0.6 of 255 for every brightness. Linear
  interpolation of 128 would have cost about 14 instructions of the 26 saved.
- **One table for all the bands, 16 KB** (globe.cpp's g_cloudLight, internal RAM): made for the look
  (its constants' bits as the key) when it isn't, so in practice once. renderEarth() makes it when it
  finds it out of date, safe only one band at a time; GlobeScreen calls prepareEarth() before each
  frame's bands start (single-threaded), which makes it then.
- **The cost:** a twilight cloudy ray 31 -> 27 instructions with the decision (the formula's ~52 before
  the table); a night one 21 -> 16. By the model, from outside at dusk the clouds' extra 7.2 -> 5.4 ms
  (70.7 -> 68.8 ms with the clouds, the frame's other changes of the day included).
- **Bit for bit:** tools/globe_pie_check (shadetex: 60,000 spans, odd looks with any terminator and
  cloud knob, so any band, the real texture and map; kat: the clouds' hash 0xef6a268c; frames), 0
  differ under both readings of the PIE manual; mutations of the new assembly (the place, the
  decision's two compares, the entry's index and each of its six loads, cc, the night colour, the
  shadows' new test): DECISIONS.md, 28 Nov.
