#!/usr/bin/env python3
"""The globe's Earth texture (docs/EARTH_TEXTURE.md): colour, relief and night lights on a cube
map, from NASA Blue Marble Next Generation, NOAA ETOPO 2022 and NASA Black Marble 2016.

    PY=VENV/bin/python   # Python 3.10+ with numpy and Pillow: python3 -m venv VENV &&
                         # VENV/bin/pip install numpy pillow (PlatformIO's has no numpy)
    $PY -I tools/gen_earth.py --dl DL_DIR --out OUT_DIR [--fetch] [--cache CACHE_DIR]

--fetch downloads each source into its own directory under DL_DIR (DL_DIR/<source>/), then
every file is checked against its pinned SHA-256 before it is read; nothing is ever run from
those directories. --cache keeps the decoded sources as .npy files (the ETOPO grid takes a
minute to decode). Writes OUT_DIR/earth.bin (the texture, ~6.4 MiB) and OUT_DIR/earth_format.h
(its layout and tables, for the device code). The downloads are not committed (LICENSES.md).

Needs numpy and Pillow only. The ETOPO GeoTIFF (deflate with TIFF's floating-point predictor)
is decoded here rather than through a TIFF library, which would need imagecodecs.

Everything about the format - the faces, the warp, the texel's bits, the relief table - is
written down in docs/EARTH_TEXTURE.md; the constants below are its single source.
"""

import argparse
import hashlib
import math
import os
import struct
import sys
import urllib.request
import zlib

import numpy as np
from PIL import Image

Image.MAX_IMAGE_PIXELS = None

# --- Sources (checked 28 Nov 2026) -----------------------------------------------------------
# Blue Marble NG: the base map without baked-in topography or bathymetry (the relief is lit by
# the real Sun on the device instead), 5400 x 2700 (1/15 degree, ~7.4 km), August 2004 (see
# MONTHS and docs/EARTH_TEXTURE.md 3 for the choice).
BMNG = "https://assets.science.nasa.gov/content/dam/science/esd/eo/images/bmng/bmng-base/{m}/world.2004{n:02d}.3x5400x2700.jpg"
SOURCES = {
    "bmng08": ("bmng2004", BMNG.format(m="august", n=8), "world.200408.3x5400x2700.jpg",
               "2048023ccc62250c677c0f4b03d4362f997b130eb0154a6cad00aa1b27c390b9"),
    # ETOPO 2022 v1, 60 arc-second, surface elevation (ice surface, not bedrock), GeoTIFF,
    # 21600 x 10800 float32 metres above EGM2008, pixel-centred from (-180, 90).
    "etopo": ("etopo2022",
              "https://www.ngdc.noaa.gov/mgg/global/relief/ETOPO2022/data/60s/60s_surface_elev_gtif/"
              "ETOPO_2022_v1_60s_N90W180_surface.tif", "ETOPO_2022_v1_60s_N90W180_surface.tif",
              "9d27d4b8ea8e76977e2988bca667d7c8fa68b927355feffcddd6b4875a7fd08e"),
    # Black Marble 2016, grayscale (lights only, no background), 3 km, 13500 x 6750 GeoTIFF.
    "night": ("blackmarble2016",
              "https://assets.science.nasa.gov/content/dam/science/esd/eo/images/imagerecords/144000/144897/"
              "BlackMarble_2016_3km_gray_geo.tif", "BlackMarble_2016_3km_gray_geo.tif",
              "3c1bc09978fa6a7f2c65453460fbd290b66441389f1135c111d699816b59b926"),
}
MONTHS = ("bmng08",)  # more than one are averaged (in linear light)

# --- The format (docs/EARTH_TEXTURE.md) -----------------------------------------------------
MAGIC = b"OVPE"
VERSION = 1
HEADER_BYTES = 8192
LEVELS = ((640, 4), (160, 16))  # (texels per face edge, supersamples per texel edge)
FAR_LIGHTS_GAIN = 0.9 * 3.0  # lib/globe's light gain on level 1 (globe.cpp, Style::farLightsGain)
FAR_LIGHTS_CAP = int(np.floor(255.0 * np.sqrt(1.0 / FAR_LIGHTS_GAIN)))  # 155
WARP_C0, WARP_C1 = 1.2, -0.2    # s = x (C0 + C1 x^2): near-equal-area faces (area max/min 1.6)
WATER = 255                      # the relief code of a water texel (flat)
RELIEF_A, RELIEF_P = 5.67, 0.75   # shown slope = A * true^P (EARTH_TEXTURE.md 5): 0.05 -> 0.6

# The relief codebook: code 0 flat, then rings of directions at geometric magnitudes. Each
# entry is the shown slope vector (the true one, rise over run, its length m taken to
# RELIEF_A m^RELIEF_P), as (alpha, beta) in the face's a and b axes (EARTH_TEXTURE.md 5).
RING_MAG0, RING_MAG1 = 0.012, 1.6
RING_DIRS = (6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 24, 26, 26, 28)  # 254 codes

# The ocean's day colour by depth (sRGB): a deep blue, lighter and greener over the shelves.
# (Until 28 Nov 2026 (44, 101, 138), (36, 85, 127) - the flat style's oceanDay - and (26, 64, 104):
# grey-blue on the Tab5.)
OCEAN_SHELF = (30, 104, 150)    # 0 m
OCEAN_MID = (18, 70, 128)       # ~1000 m
OCEAN_DEEP = (10, 44, 100)      # 5000 m and deeper

# The land's grade (grade_land): saturation about the luminance, exposure and contrast about a
# pivot, in linear light; then highlights eased below white (KNEE, TOP), the luminance first and
# then each channel, so that snow, ice and salt flats never clip.
LAND_SAT, LAND_EXPOSURE, LAND_CONTRAST, LAND_PIVOT = 1.3, 1.12, 1.1, 0.2
LAND_KNEE, LAND_TOP = 0.45, 0.78                 # luminance (linear): 0.78 is sRGB 228
CHAN_KNEE, CHAN_TOP = 0.6, 0.86                  # each channel: 0.86 is sRGB 238

# The colour's sharpening on each level's own texel grid (an unsharp mask, 3 x 3 binomial, in
# sRGB): bilinear magnification on the device softens a texel's edges, so they are steepened
# beforehand (0: none). And the dither of the RGB565 rounding: a hash of the texel's place
# (the 4 x 4 Bayer pattern of before showed as a regular mesh over the ocean, magnified ten
# times in the view from outside).
SHARPEN = 0.8
DITHER = "hash"                                  # "hash", "bayer" or "none"

A_WGS = 6378.137
F_WGS = 1.0 / 298.257223563
E2_WGS = F_WGS * (2.0 - F_WGS)
R_EARTH_M = 6371000.0


def log(*a):
    print(*a, file=sys.stderr, flush=True)


# --- Fetching ---------------------------------------------------------------------------------
def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for blk in iter(lambda: fh.read(1 << 20), b""):
            h.update(blk)
    return h.hexdigest()


def source_path(dl, key, fetch):
    sub, url, name, digest = SOURCES[key]
    d = os.path.join(dl, sub)
    p = os.path.join(d, name)
    if not os.path.exists(p):
        if not fetch:
            sys.exit("missing {} (run with --fetch)".format(p))
        os.makedirs(d, exist_ok=True)
        log("downloading", url)
        req = urllib.request.Request(url, headers={"User-Agent": "overpass-gen-earth"})
        with urllib.request.urlopen(req, timeout=120) as resp, open(p + ".part", "wb") as fh:
            while True:
                blk = resp.read(1 << 20)
                if not blk:
                    break
                fh.write(blk)
        os.replace(p + ".part", p)
    got = sha256(p)
    if got != digest:
        sys.exit("{}: SHA-256 {} is not the pinned {}".format(p, got, digest))
    return p


# --- Reading the sources ------------------------------------------------------------------------
def srgb_to_linear(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4).astype(np.float32)


def linear_to_srgb(c):
    c = np.clip(c, 0.0, 1.0)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055) * 255.0


def read_tiff_ifd(path):
    """The first IFD's tags of a classic little-endian TIFF: {tag: tuple of values}."""
    with open(path, "rb") as fh:
        head = fh.read(8)
        if head[:2] != b"II" or struct.unpack("<H", head[2:4])[0] != 42:
            sys.exit(path + ": not a little-endian classic TIFF")
        off = struct.unpack("<I", head[4:8])[0]
        fh.seek(off)
        n = struct.unpack("<H", fh.read(2))[0]
        sizes = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 6: 1, 7: 1, 8: 2, 9: 4, 10: 8, 11: 4, 12: 8, 16: 8}
        fmts = {1: "B", 3: "H", 4: "I", 16: "Q", 12: "d", 11: "f"}
        tags = {}
        entries = [struct.unpack("<HHII", fh.read(12)) for _ in range(n)]
        for tag, typ, count, val in entries:
            size = sizes.get(typ, 1) * count
            if typ not in fmts:
                continue
            if size <= 4:
                raw = struct.pack("<I", val)[:size]
            else:
                fh.seek(val)
                raw = fh.read(size)
            tags[tag] = struct.unpack("<{}{}".format(count, fmts[typ]), raw)
    return tags


def read_etopo(path):
    """ETOPO 2022 60s as float32 metres, 2 x 2 means: 5400 x 10800 (1/30 degree), rows from the
    north, pixel-centred from (-180, 90)."""
    t = read_tiff_ifd(path)
    W, H = t[256][0], t[257][0]
    tw, th = t[322][0], t[323][0]
    if t[259][0] != 8 or t[317][0] != 3 or t[258][0] != 32 or t[339][0] != 3:
        sys.exit(path + ": expected deflate, floating-point predictor, float32")
    offs, cnts = t[324], t[325]
    tx = (W + tw - 1) // tw
    out = np.empty((H // 2, W // 2), np.float32)
    with open(path, "rb") as fh:
        for ty in range((H + th - 1) // th):
            band = np.empty((th, tx * tw), np.float32)
            for k in range(tx):
                idx = ty * tx + k
                fh.seek(offs[idx])
                raw = np.frombuffer(zlib.decompress(fh.read(cnts[idx])), np.uint8).reshape(th, tw * 4)
                raw = np.cumsum(raw, axis=1, dtype=np.uint8)  # undo the byte differencing
                # Each row's bytes are the samples' byte planes, most significant first.
                be = raw.reshape(th, 4, tw).transpose(0, 2, 1).copy()
                band[:, k * tw:(k + 1) * tw] = be.view(">f4").reshape(th, tw)
            rows = min(th, H - ty * th)
            b = band[:rows, :W]
            out[ty * th // 2:(ty * th + rows) // 2] = b.reshape(rows // 2, 2, W // 2, 2).mean(axis=(1, 3))
    return out


def read_rgb(path):
    with Image.open(path) as im:
        return np.asarray(im.convert("RGB"))


def load_sources(dl, cache, fetch):
    def cached(name, make):
        if cache:
            p = os.path.join(cache, name + ".npy")
            if os.path.exists(p):
                return np.load(p, allow_pickle=False)
        a = make()
        if cache:
            os.makedirs(cache, exist_ok=True)
            np.save(os.path.join(cache, name + ".npy"), a, allow_pickle=False)
        return a

    paths = {k: source_path(dl, k, fetch) for k in SOURCES}

    def bmng():
        acc = None
        water = murky = None
        for k in MONTHS:
            rgb = read_rgb(paths[k])
            lin = srgb_to_linear(rgb.astype(np.float32))
            acc = lin if acc is None else acc + lin
            w, m = bmng_water(rgb)
            water = w if water is None else (water & w)
            murky = m if murky is None else (murky & m)
        return np.concatenate([acc / len(MONTHS), water[..., None], murky[..., None]], axis=2).astype(np.float32)

    def night():
        g = read_rgb(paths["night"])[..., 0].astype(np.float32) / 255.0
        h, w = g.shape
        return g[:h // 2 * 2, :w // 2 * 2].reshape(h // 2, 2, w // 2, 2).mean(axis=(1, 3))

    log("reading Blue Marble"); b = cached("bmng", bmng)
    log("reading ETOPO"); e = cached("etopo", lambda: read_etopo(paths["etopo"]))
    log("reading Black Marble"); n = cached("night", night)
    # Water: Blue Marble's own (its flat ocean blue, dark lakes), and also its murky coastal
    # seas (river plumes, the Yellow Sea, the northern Caspian: dark, not reddish) where ETOPO
    # puts the ground below sea level. Land below sea level (Qattara, the polders, the Caspian
    # lowlands) is bright or green in Blue Marble and stays land.
    H, W = b.shape[:2]
    e2 = e.reshape(H, e.shape[0] // H, W, e.shape[1] // W).mean(axis=(1, 3))
    water = (b[..., 3] > 0.5) | ((b[..., 4] > 0.5) & (e2 < -2.0))
    b = np.concatenate([b[..., :3], water[..., None].astype(np.float32)], axis=2)
    return b, e, n


def bmng_water(rgb):
    """Blue Marble's water: its oceans are one flat dark blue (2, 5, 20) and lakes and coastal
    shallows darker or bluer than any land. (water, murky): surely water, and dark enough to be
    a murky sea if the ground is below sea level."""
    r, g, b = (rgb[..., k].astype(np.int16) for k in range(3))
    dark_blue = (b >= r + 6) & (b >= g - 2) & (r + g + b < 160)
    very_dark = (r + g + b) < 22
    murky = ((r + g + b) < 100) & (b >= r - 10)
    return dark_blue | very_dark, murky


# --- Sampling -----------------------------------------------------------------------------------
def sample(grid, lat, lon):
    """Bilinear in a pixel-centred equirectangular grid (rows from 90 N, columns from 180 W),
    wrapping in longitude."""
    H, W = grid.shape[:2]
    fx = (lon + 180.0) * (W / 360.0) - 0.5
    fy = (90.0 - lat) * (H / 180.0) - 0.5
    x0 = np.floor(fx).astype(np.int64)
    y0 = np.clip(np.floor(fy).astype(np.int64), 0, H - 2)
    tx = (fx - x0).astype(np.float32)
    ty = np.clip(fy - y0, 0.0, 1.0).astype(np.float32)
    x0 %= W
    x1 = (x0 + 1) % W
    if grid.ndim == 3:
        tx, ty = tx[..., None], ty[..., None]
    a = grid[y0, x0] * (1 - tx) + grid[y0, x1] * tx
    b = grid[y0 + 1, x0] * (1 - tx) + grid[y0 + 1, x1] * tx
    return a * (1 - ty) + b * ty


def unwarp(s):
    """x with x (C0 + C1 x^2) = s (Newton; the warp is monotonic on [-1.1, 1.1])."""
    x = np.array(s, dtype=np.float64)
    for _ in range(8):
        x -= (x * (WARP_C0 + WARP_C1 * x * x) - s) / (WARP_C0 + 3 * WARP_C1 * x * x)
    return x


def face_dirs(face, x, y):
    """Unit vectors for face coordinates (x, y) = (a, b) / |major| (gen_coastlines.py's cube)."""
    one = np.ones_like(x)
    v = [None, None, None]
    major = face // 2
    sign = -1.0 if face & 1 else 1.0
    others = [k for k in range(3) if k != major]
    v[major] = sign * one
    v[others[0]] = x
    v[others[1]] = y
    v = np.stack(v, axis=-1)
    return v / np.linalg.norm(v, axis=-1, keepdims=True)


def geodetic(v):
    lon = np.degrees(np.arctan2(v[..., 1], v[..., 0]))
    geoc = np.arctan2(v[..., 2], np.hypot(v[..., 0], v[..., 1]))
    lat = np.degrees(np.arctan(np.tan(geoc) / (1.0 - E2_WGS)))
    return lat, lon


def texel_s(N, idx):
    """The warped coordinate s of stored texel index idx (0 and N + 1 are the border ring;
    -1 and N + 2 a second ring used only for the relief's differences)."""
    return (2.0 * idx - 1.0) / N - 1.0


# --- Colour --------------------------------------------------------------------------------------
def luminance(lin):
    return (0.2126 * lin[..., 0] + 0.7152 * lin[..., 1] + 0.0722 * lin[..., 2])[..., None]


def knee(x, k, top):
    """x below k as it is; above, eased towards top (slope 1 at k, never reaching top)."""
    return np.where(x < k, x, k + (top - k) * (1.0 - np.exp(-(x - k) / (top - k))))


def grade_land(lin):
    """Blue Marble's linear colour to the globe's day albedo (linear). Blue Marble is muted (on
    the Tab5 the land came out grey-green): more saturation, a little more light and contrast in
    the mid-tones, and the highlights eased below white, so that deserts keep their colour and
    snow and ice stay a shade under the coastlines and the track drawn over them. (Until 28 Nov
    2026: saturation 0.92, exposure 0.95 and x / (1 + 0.55 x).)"""
    lum = luminance(lin)
    x = np.maximum(lum + (lin - lum) * LAND_SAT, 0.0)
    L = np.maximum(luminance(x), 1e-6)
    Lc = LAND_PIVOT * (LAND_EXPOSURE * L / LAND_PIVOT) ** LAND_CONTRAST
    x = x * (knee(Lc, LAND_KNEE, LAND_TOP) / L)
    return knee(x, CHAN_KNEE, CHAN_TOP)


def ocean_colour(depth_m):
    """The ocean's day colour (linear) at a depth (m, >= 0)."""
    shelf, mid, deep = (srgb_to_linear(np.array(c, np.float32)) for c in (OCEAN_SHELF, OCEAN_MID, OCEAN_DEEP))
    d = np.clip(depth_m, 0.0, None)[..., None]
    t1 = np.clip(np.sqrt(d / 1000.0), 0.0, 1.0)            # shelf -> mid by 1000 m
    t2 = np.clip((d - 1000.0) / 4000.0, 0.0, 1.0)           # mid -> deep by 5000 m
    return np.where(d < 1000.0, shelf + (mid - shelf) * t1, mid + (deep - mid) * t2)


BAYER4 = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]], np.float32)


def dither(face, N, rows, cols):
    """The RGB565 rounding's thresholds (0..1) by the texel's place (DITHER)."""
    if DITHER == "bayer":
        return (BAYER4[rows[:, None] % 4, cols[None, :] % 4] + 0.5) / 16.0
    if DITHER == "none":
        return np.full((len(rows), len(cols)), 0.5)
    # A hash of (level, face, row, column): no pattern to see when a texel is ten pixels wide.
    h = (np.uint64(N * 8 + face) * np.uint64(0x9E3779B97F4A7C15)) & np.uint64(0xFFFFFFFF)
    h = (h + rows.astype(np.uint64)[:, None] * np.uint64(0x85EBCA6B) +
         cols.astype(np.uint64)[None, :] * np.uint64(0xC2B2AE35)) & np.uint64(0xFFFFFFFF)
    for m in (0x7FEB352D, 0x846CA68B):
        h ^= h >> np.uint64(16)
        h = (h * np.uint64(m)) & np.uint64(0xFFFFFFFF)
    h ^= h >> np.uint64(16)
    return ((h >> np.uint64(8)).astype(np.float64) + 0.5) / 2.0 ** 24


def sharpen(srgb, amount):
    """An unsharp mask (3 x 3 binomial) of an (H, W, 3) grid; the result is one texel smaller on
    every side (the ring round it only feeds the blur)."""
    if amount == 0:
        return srgb[1:-1, 1:-1]
    k = (0.25, 0.5, 0.25)
    h = k[0] * srgb[:, :-2] + k[1] * srgb[:, 1:-1] + k[2] * srgb[:, 2:]
    blur = k[0] * h[:-2] + k[1] * h[1:-1] + k[2] * h[2:]
    c = srgb[1:-1, 1:-1]
    return np.clip(c + amount * (c - blur), 0.0, 255.0)


def to565(srgb, th):
    """sRGB 0..255 floats to RGB565, rounded by the thresholds th (0..1, dither())."""
    r = np.clip(np.floor(srgb[..., 0] * (31 / 255.0) + th), 0, 31).astype(np.uint32)
    g = np.clip(np.floor(srgb[..., 1] * (63 / 255.0) + th), 0, 63).astype(np.uint32)
    b = np.clip(np.floor(srgb[..., 2] * (31 / 255.0) + th), 0, 31).astype(np.uint32)
    return (r << 11) | (g << 5) | b


# --- Relief -------------------------------------------------------------------------------------
def relief_codebook():
    """256 entries (alpha, beta, land, 0): 0 flat, the rings, unused codes flat, then WATER
    (flat, land 0). A bilinear of the four texels' entries gives the slope and the land
    fraction together."""
    lut = np.zeros((256, 4), np.float32)
    lut[:WATER, 2] = 1.0
    rings = len(RING_DIRS)
    k = 1
    mags = [RING_MAG0 * (RING_MAG1 / RING_MAG0) ** (i / (rings - 1)) for i in range(rings)]
    for i, nd in enumerate(RING_DIRS):
        off = 0.5 * (i & 1)  # alternate rings half a step round, so their directions interleave
        for d in range(nd):
            a = 2 * math.pi * (d + off) / nd
            c, sn = math.cos(a), math.sin(a)
            lut[k, :2] = (mags[i] * (c if abs(c) > 1e-9 else 0.0), mags[i] * (sn if abs(sn) > 1e-9 else 0.0))
            k += 1
    assert k <= WATER
    return lut, mags


def relief_encode(alpha, beta, water, rows, cols):
    """The nearest code to each (alpha, beta), with an ordered dither in log magnitude and
    angle so that smooth slopes do not band."""
    lut, mags = relief_codebook()
    rings = len(RING_DIRS)
    m = np.hypot(alpha, beta)
    th = (BAYER4[rows[:, None] % 4, cols[None, :] % 4] + 0.5) / 16.0 - 0.5
    th2 = (BAYER4[(rows[:, None] + 2) % 4, (cols[None, :] + 1) % 4] + 0.5) / 16.0 - 0.5
    step = math.log(RING_MAG1 / RING_MAG0) / (rings - 1)
    # Ring index as a float; below ring 0 the choice is between flat (code 0) and ring 0,
    # dithered linearly in magnitude.
    fr = np.log(np.maximum(m, 1e-9) / RING_MAG0) / step
    ring = np.clip(np.floor(fr + 0.5 + th), 0, rings - 1).astype(np.int64)
    flat = (m / RING_MAG0 + th) < 0.5
    starts = np.cumsum((1,) + RING_DIRS)[:-1]
    nd = np.array(RING_DIRS)[ring]
    off = 0.5 * (ring & 1)
    ang = np.arctan2(beta, alpha) / (2 * math.pi) * nd - off
    d = np.floor(ang + 0.5 + th2).astype(np.int64) % nd
    code = starts[ring] + d
    code = np.where(flat, 0, code)
    code = np.where(water, WATER, code)
    return code.astype(np.uint32)


# --- One level ----------------------------------------------------------------------------------
def build_face(face, N, k, bm, etopo, night, chunk=32):
    """The face's (N + 2)^2 texels as uint32, and its float fields for checking."""
    G = N + 4  # stored grid plus a ring each side for the relief's central differences
    idx = np.arange(G) - 1  # stored index of grid row/column g is g - 1
    col = np.zeros((G, G, 3), np.float32)
    wat = np.zeros((G, G), np.float32)
    elev = np.zeros((G, G), np.float32)
    lights = np.zeros((G, G), np.float32)
    depth = np.zeros((G, G), np.float32)
    sub = ((np.arange(k) + 0.5) / k - 0.5) * (2.0 / N)
    for j0 in range(0, G, chunk):
        j1 = min(G, j0 + chunk)
        sj = texel_s(N, idx[j0:j1])[:, None] + sub[None, :]          # rows, k
        si = texel_s(N, idx)[:, None] + sub[None, :]                 # cols, k
        y = unwarp(sj.reshape(-1))
        x = unwarp(si.reshape(-1))
        X, Y = np.meshgrid(x, y)                                     # (rows k, cols k)
        v = face_dirs(face, X, Y)
        lat, lon = geodetic(v)
        b = sample(bm, lat, lon)                                     # linear rgb + water
        e = sample(etopo, lat, lon)
        nl = sample(night, lat, lon)
        isw = b[..., 3] >= 0.5
        land_lin = grade_land(b[..., :3])
        sea_lin = ocean_colour(-e)
        c = np.where(isw[..., None], sea_lin, land_lin)
        shp = (j1 - j0, k, G, k)
        col[j0:j1] = c.reshape(shp + (3,)).mean(axis=(1, 3))
        wat[j0:j1] = isw.reshape(shp).mean(axis=(1, 3))
        # The relief is the land's: water is at sea level whatever ETOPO's sea floor.
        elev[j0:j1] = np.where(isw, 0.0, np.maximum(e, 0.0)).reshape(shp).mean(axis=(1, 3))
        depth[j0:j1] = np.where(isw, np.maximum(-e, 0.0), 0.0).reshape(shp).mean(axis=(1, 3))
        # Lights: the mean light, except on the coarser levels, where the mean of its square
        # root is squared (a perceptual mean) so that towns stay visible from afar.
        if N >= LEVELS[0][0]:
            lights[j0:j1] = nl.reshape(shp).mean(axis=(1, 3))
        else:
            lights[j0:j1] = np.sqrt(np.clip(nl, 0.0, None)).reshape(shp).mean(axis=(1, 3)) ** 2

    # Texel centres as unit vectors, for the slope's geometry.
    s = texel_s(N, idx)
    xs = unwarp(s)
    XC, YC = np.meshgrid(xs, xs)
    P = face_dirs(face, XC, YC)                                      # (G, G, 3), [row j][col i]
    Ti = (P[1:-1, 2:] - P[1:-1, :-2]) * (0.5 * R_EARTH_M)            # dP/di, metres per texel
    Tj = (P[2:, 1:-1] - P[:-2, 1:-1]) * (0.5 * R_EARTH_M)
    gi = 0.5 * (elev[1:-1, 2:] - elev[1:-1, :-2])                    # dh/di, metres per texel
    gj = 0.5 * (elev[2:, 1:-1] - elev[:-2, 1:-1])
    Gii, Gij, Gjj = (Ti * Ti).sum(-1), (Ti * Tj).sum(-1), (Tj * Tj).sum(-1)
    det = Gii * Gjj - Gij * Gij
    ci = (Gjj * gi - Gij * gj) / det
    cj = (Gii * gj - Gij * gi) / det
    t = Ti * ci[..., None] + Tj * cj[..., None]                      # the slope vector, 3D tangent
    n = P[1:-1, 1:-1]
    t -= n * (t * n).sum(-1, keepdims=True)
    # t = alpha e_a + beta e_b + gamma n (e_a, e_b the face's a and b axes).
    major = face // 2
    others = [q for q in range(3) if q != major]
    gamma = t[..., major] / n[..., major]
    alpha = t[..., others[0]] - gamma * n[..., others[0]]
    beta = t[..., others[1]] - gamma * n[..., others[1]]
    true_m = np.hypot(alpha, beta)
    gain = RELIEF_A * np.maximum(true_m, 1e-9) ** (RELIEF_P - 1.0)
    alpha, beta = alpha * gain, beta * gain

    S = slice(1, -1)
    rows = np.arange(N + 2)
    water = wat[S, S] > 0.5
    srgb = sharpen(linear_to_srgb(col), SHARPEN)
    c565 = to565(srgb, dither(face, N, rows, rows))
    rcode = relief_encode(alpha, beta, water, rows, rows)
    lcode = np.clip(np.round(255.0 * np.sqrt(np.clip(lights[S, S], 0.0, 1.0))), 0, 255).astype(np.uint32)
    if N != LEVELS[0][0]:
        # The far level's lights are drawn at FAR_LIGHTS_GAIN (lib/globe: 0.9 x Style::farLightsGain)
        # so a lone town doesn't fade at the level switch; the "screen" blend only stays below full
        # while gain x light <= 1, so the brightest metro areas are capped to keep rolling off.
        lcode = np.minimum(lcode, FAR_LIGHTS_CAP)
    texels = c565 | (rcode << 16) | (lcode << 24)
    info = {"elev": elev[S, S], "depth": depth[S, S], "water": wat[S, S], "slope": true_m,
            "alpha": alpha, "beta": beta,
            "lights": lights[S, S], "srgb": srgb}
    return texels.astype("<u4"), info


# --- Output -------------------------------------------------------------------------------------
def write_bin(path, levels, lut, payload_sha):
    head = bytearray(HEADER_BYTES)
    struct.pack_into("<4sHHBBH", head, 0, MAGIC, VERSION, HEADER_BYTES, 4, len(levels), 0)
    struct.pack_into("<ffff", head, 12, WARP_C0, WARP_C1, RELIEF_A, RELIEF_P)
    total = HEADER_BYTES + sum(len(b) for _, b in levels)
    struct.pack_into("<I", head, 28, total)
    off = HEADER_BYTES
    for li, (N, blob) in enumerate(levels):
        face_bytes = (N + 2) * (N + 2) * 4
        struct.pack_into("<HHIII", head, 32 + 16 * li, N, N + 2, face_bytes, off, 0)
        off += len(blob)
    head[96:128] = payload_sha
    head[128:128 + 4096] = lut.astype("<f4").tobytes()
    lights = ((np.arange(256) / 255.0) ** 2).astype("<f4")
    head[4224:4224 + 1024] = lights.tobytes()
    with open(path, "wb") as fh:
        fh.write(head)
        for _, blob in levels:
            fh.write(blob)
    return total


def cfloat(v):
    """A C float literal that reads back as the same float32."""
    t = "{:.9g}".format(float(np.float32(v)))
    if "." not in t and "e" not in t and "inf" not in t:
        t += ".0"
    return t + "f"


def write_header(path, levels, lut, total):
    o = []
    o.append("// Generated by tools/gen_earth.py - do not edit. The layout: docs/EARTH_TEXTURE.md.")
    o.append("// Earth texture from NASA Blue Marble Next Generation (August 2004), NOAA ETOPO 2022 (60s,")
    o.append("// CC0) and NASA Black Marble 2016 (docs/LICENSES.md).")
    o.append("#pragma once")
    o.append("#include <cstdint>")
    o.append("")
    o.append("namespace earthtex {")
    o.append("constexpr uint32_t kMagic = 0x4550564fu;  // \"OVPE\" read as a little-endian word")
    o.append("constexpr int kVersion = {};".format(VERSION))
    o.append("constexpr uint32_t kHeaderBytes = {};".format(HEADER_BYTES))
    o.append("constexpr uint32_t kTotalBytes = {};".format(total))
    o.append("constexpr int kLevels = {};".format(len(levels)))
    off = HEADER_BYTES
    for li, (N, blob) in enumerate(levels):
        o.append("constexpr int kN{0} = {1};             // level {0}: texels per face edge (inside the border)".format(li, N))
        o.append("constexpr int kStride{0} = {1};        // texels per stored row (N + 2)".format(li, N + 2))
        o.append("constexpr uint32_t kFaceBytes{0} = {1};".format(li, (N + 2) ** 2 * 4))
        o.append("constexpr uint32_t kOffset{0} = {1};  // from the file's start".format(li, off))
        off += len(blob)
    o.append("constexpr float kWarpC0 = {}, kWarpC1 = {};  // s = x (C0 + C1 x^2)".format(cfloat(WARP_C0), cfloat(WARP_C1)))
    o.append("constexpr float kReliefA = {}, kReliefP = {};  // shown slope = A true^P, in kRelief".format(cfloat(RELIEF_A), cfloat(RELIEF_P)))
    o.append("constexpr uint32_t kWater = {};  // relief code of a water texel (flat)".format(WATER))
    o.append("// Texel (uint32, little-endian): bits 0-15 RGB565 day colour, 16-23 relief code,")
    o.append("// 24-31 lights code (linear light = (code / 255)^2).")
    o.append("// The relief code's (alpha, beta, land, 0): the shown slope along the face's a and b axes")
    o.append("// (EARTH_TEXTURE.md 5), 1 for land and 0 for water. Also in the file at byte 128.")
    o.append("alignas(16) constexpr float kRelief[256][4] = {")
    for i in range(0, 256, 2):
        o.append("    " + " ".join("{{{}, {}, {}, 0.0f}},".format(*(cfloat(v) for v in lut[q, :3])) for q in range(i, i + 2)))
    o.append("};")
    o.append("}  // namespace earthtex")
    with open(path, "w") as fh:
        fh.write("\n".join(o) + "\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--dl", required=True, help="download directory (one subdirectory per source)")
    ap.add_argument("--out", required=True, help="where earth.bin and earth_format.h go")
    ap.add_argument("--cache", help="keep decoded sources here as .npy")
    ap.add_argument("--fetch", action="store_true", help="download missing sources")
    ap.add_argument("--faces", default="0,1,2,3,4,5", help="(testing) faces to build; others left zero")
    ap.add_argument("--levels", default=None, help="(testing) level count to build")
    ap.add_argument("--sharpen", type=float, default=None, help="(testing) SHARPEN's amount instead")
    ap.add_argument("--dither", choices=("hash", "bayer", "none"), default=None, help="(testing) DITHER instead")
    args = ap.parse_args()
    global SHARPEN, DITHER
    if args.sharpen is not None:
        SHARPEN = args.sharpen
    if args.dither:
        DITHER = args.dither

    bm, etopo, night = load_sources(args.dl, args.cache, args.fetch)
    faces = [int(f) for f in args.faces.split(",")]
    lut, _ = relief_codebook()
    nlev = int(args.levels) if args.levels else len(LEVELS)
    levels = []
    stats = []
    for N, k in LEVELS[:nlev]:
        blob = bytearray()
        for f in range(6):
            if f in faces:
                log("level N={} face {}".format(N, f))
                tex, info = build_face(f, N, k, bm, etopo, night)
                if N == LEVELS[0][0]:
                    land = info["water"] < 0.5
                    m = info["slope"][land]
                    stats.append(m)
            else:
                tex = np.zeros((N + 2, N + 2), "<u4")
            blob += tex.tobytes()
        levels.append((N, bytes(blob)))
    if stats:
        m = np.concatenate(stats)
        log("land slope (true, rise/run) percentiles 50/90/99/99.9: " +
            " ".join("{:.4f}".format(v) for v in np.percentile(m, [50, 90, 99, 99.9])))
    payload = hashlib.sha256(b"".join(b for _, b in levels)).digest()
    os.makedirs(args.out, exist_ok=True)
    total = write_bin(os.path.join(args.out, "earth.bin"), levels, lut, payload)
    write_header(os.path.join(args.out, "earth_format.h"), levels, lut, total)
    log("earth.bin: {} bytes ({:.2f} MiB), payload sha256 {}".format(total, total / 2 ** 20, payload.hex()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
