#!/usr/bin/env python3
"""The light-pollution map (docs/DECISIONS.md, 30 Nov 2026): each place's Bortle class, worked out
from NASA Black Marble 2016's night lights (the same image the globe's night side uses), into
lib/lightmap/src/bortle_table.inc.

    PY=VENV/bin/python   # Python 3.10+ with numpy and Pillow (as tools/gen_earth.py)
    $PY -I tools/gen_bortle.py --dl DL_DIR [--fetch] [--check]

--fetch downloads the image into DL_DIR/blackmarble2016/ (as gen_earth.py does; 6.8 MB), checked
against its pinned SHA-256 before it is read. --check prints the calibration sites' classes.

The model. The image is a display image, not radiance: grey 0..255, stretched, saturating in
cities. Its grey is taken back to linear light with a 2.2 gamma, and a site's artificial sky glow
is the sum of every light within 250 km, each weighted by its area and Walker's law with
extinction, (d^2 + 3^2)^-1.25 exp(-d / 100 km), d in km. The zenith's brightness is then
22.0 - 2.5 log10(1 + K glow) magnitudes a square arcsecond (22.0: a natural sky), and the class
follows from the usual SQM bands (EDGES). K was fitted to 31 sites of well-known class (SITES: from
New York and London, 9, to the NamibRand and the Sahara, 1); the fit puts 21 on their class and
the other 10 one class off, none further. The gamma (1.0 to 3.0) and the extinction (50 to 200
km) were tried too: none did better without fitting the sites' own errors. So the map is an
estimate, a class either way, and 2016's: Settings keeps - and + for what the user sees.

The table: 0.1 degree cells (as the time zones'), 1800 rows from 90 N, 3600 columns from 180 W,
each cell the class at its centre. Each row is runs of one class: a byte (class - 1) << 4 |
length, length 1..15; a length nibble of 0 means the length follows in two bytes, little-endian.
"""

import argparse
import hashlib
import os
import sys
import urllib.request

import numpy as np
from PIL import Image

Image.MAX_IMAGE_PIXELS = None

# The same source as tools/gen_earth.py's "night" (licence: docs/LICENSES.md).
SOURCE = ("blackmarble2016",
          "https://assets.science.nasa.gov/content/dam/science/esd/eo/images/imagerecords/144000/144897/"
          "BlackMarble_2016_3km_gray_geo.tif", "BlackMarble_2016_3km_gray_geo.tif",
          "3c1bc09978fa6a7f2c65453460fbd290b66441389f1135c111d699816b59b926")

GAMMA = 2.2
EXTINCTION_KM = 100.0
SOFTEN_KM = 3.0
REACH_KM = 250.0
K = 417.0  # fitted (see the docstring)
NATURAL = 22.0
# Bortle 1..8's lower SQM bound; below the last, 9.
EDGES = (21.99, 21.89, 21.69, 20.49, 19.50, 18.94, 18.38, 17.80)
STEP = 0.1
ROWS, COLS = 1800, 3600

# (name, lat, lon, class): the calibration, and test/test_lightmap's places.
SITES = [
    ("Manhattan", 40.758, -73.985, 9), ("London", 51.507, -0.128, 9), ("Paris", 48.857, 2.352, 9),
    ("Tokyo", 35.69, 139.70, 9), ("Hong Kong", 22.28, 114.16, 9), ("Las Vegas", 36.11, -115.17, 9),
    ("Glasgow", 55.861, -4.252, 8), ("Edinburgh", 55.953, -3.189, 8), ("Manchester", 53.48, -2.24, 8),
    ("Croydon", 51.372, -0.099, 7), ("Reading", 51.454, -0.973, 7), ("Paisley", 55.846, -4.424, 7),
    ("Stirling", 56.117, -3.937, 6), ("Inverness", 57.477, -4.224, 6),
    ("Flagstaff", 35.198, -111.651, 5), ("Oban", 56.415, -5.472, 5),
    ("Cotswolds", 51.85, -1.80, 4), ("Lake District", 54.45, -3.08, 4),
    ("Exmoor", 51.16, -3.59, 3), ("Brecon Beacons", 51.88, -3.43, 3),
    ("Galloway Forest", 55.10, -4.40, 2), ("Kielder", 55.232, -2.616, 2), ("Cherry Springs", 41.66, -77.82, 2),
    ("Death Valley", 36.23, -116.77, 2), ("Mauna Kea", 19.82, -155.47, 2), ("Mackenzie Basin", -43.99, 170.46, 2),
    ("Coll", 56.63, -6.55, 2),
    ("NamibRand", -24.95, 16.0, 1), ("Paranal", -24.63, -70.40, 1), ("Big Bend", 29.27, -103.30, 1),
    ("Sahara", 23.0, 12.0, 1),
]


def log(*a):
    print(*a, file=sys.stderr, flush=True)


def source_path(dl, fetch):
    sub, url, name, digest = SOURCE
    d = os.path.join(dl, sub)
    p = os.path.join(d, name)
    if not os.path.exists(p):
        if not fetch:
            sys.exit("missing {} (run with --fetch)".format(p))
        os.makedirs(d, exist_ok=True)
        log("downloading", url)
        req = urllib.request.Request(url, headers={"User-Agent": "overpass-gen-bortle"})
        with urllib.request.urlopen(req, timeout=120) as resp, open(p + ".part", "wb") as fh:
            while True:
                blk = resp.read(1 << 20)
                if not blk:
                    break
                fh.write(blk)
        os.replace(p + ".part", p)
    h = hashlib.sha256()
    with open(p, "rb") as fh:
        for blk in iter(lambda: fh.read(1 << 20), b""):
            h.update(blk)
    if h.hexdigest() != digest:
        sys.exit("{}: SHA-256 {} is not the pinned {}".format(p, h.hexdigest(), digest))
    return p


def convolve_same(a, k):
    """a convolved with k (odd sizes), the result a's size and centred: numpy's FFT only."""
    sh = (a.shape[0] + k.shape[0] - 1, a.shape[1] + k.shape[1] - 1)
    f = np.fft.irfft2(np.fft.rfft2(a, sh) * np.fft.rfft2(k, sh), sh)
    oy, ox = k.shape[0] // 2, k.shape[1] // 2
    return f[oy:oy + a.shape[0], ox:ox + a.shape[1]]


def glow(path):
    """The artificial glow on a half-resolution grid (1/18.75 degree, 3375 x 6750)."""
    g = np.asarray(Image.open(path))
    if g.ndim == 3:
        g = g[..., 0]
    g = g.astype(np.float32) / 255
    h, w = g.shape
    g = g[:h // 2 * 2, :w // 2 * 2]
    light = (g ** GAMMA).reshape(h // 2, 2, w // 2, 2).mean(axis=(1, 3))
    H, W = light.shape
    step = 180 / H
    pxkm = 111.32 * step
    lat = 90 - (np.arange(H) + 0.5) * step
    light *= np.cos(np.radians(lat))[:, None]  # a cell's area
    out = np.zeros_like(light)
    band = 24  # rows at a time, each with its own east-west scale
    ry = int(REACH_KM / pxkm) + 1
    for r0 in range(0, H, band):
        r1 = min(H, r0 + band)
        c = max(np.cos(np.radians(lat[(r0 + r1) // 2])), 0.05)
        rx = min(int(REACH_KM / (pxkm * c)) + 1, W // 2 - 1)
        yy, xx = np.mgrid[-ry:ry + 1, -rx:rx + 1]
        d = np.hypot(yy * pxkm, xx * pxkm * c)
        k = np.where(d <= REACH_KM, (d * d + SOFTEN_KM ** 2) ** -1.25 * np.exp(-d / EXTINCTION_KM), 0)
        a0, a1 = max(0, r0 - ry), min(H, r1 + ry)
        src = np.concatenate([light[a0:a1, -rx:], light[a0:a1], light[a0:a1, :rx]], axis=1)  # wraps
        o = convolve_same(src.astype(np.float64), k)
        out[r0:r1] = o[r0 - a0:r1 - a0, rx:rx + W]
    return np.maximum(out, 0)


def classes(glow_values):
    sqm = NATURAL - 2.5 * np.log10(1 + K * glow_values)
    return 1 + (sqm[..., None] < np.array(EDGES)).sum(-1)


def table(S):
    Hs, Ws = S.shape
    ys = ((np.arange(ROWS) + 0.5) * STEP / 180 * Hs).astype(int)
    xs = ((np.arange(COLS) + 0.5) * STEP / 360 * Ws).astype(int)
    return classes(S[np.ix_(ys, xs)]).astype(np.uint8)


def encode(B):
    data, at = bytearray(), [0]
    for row in B:
        cuts = np.flatnonzero(np.diff(row)) + 1
        starts = np.r_[0, cuts]
        lengths = np.diff(np.r_[starts, len(row)])
        for s, n in zip(starts, lengths):
            b = int(row[s]) - 1
            if n <= 15:
                data.append(b << 4 | int(n))
            else:
                data += bytes((b << 4, n & 0xFF, n >> 8))
        at.append(len(data))
    return data, at


def write(path, data, at):
    with open(path, "w") as fh:
        fh.write("// Generated by tools/gen_bortle.py - do not edit.\n"
                 "// Each place's Bortle class, from NASA Black Marble 2016 (NASA Earth Observatory images by\n"
                 "// Joshua Stevens, using Suomi NPP VIIRS data from Miguel Roman, NASA GSFC): see the tool.\n")
        fh.write("constexpr float BORTLE_STEP = {}f;  // degrees a cell\n".format(STEP))
        fh.write("constexpr int BORTLE_ROWS = {}, BORTLE_COLS = {};\n".format(ROWS, COLS))
        fh.write("// Where each row's runs start in BORTLE_RUNS, and where the last ends.\n")
        fh.write("const uint32_t BORTLE_ROW_AT[] = {\n")
        for i in range(0, len(at), 12):
            fh.write("    " + ", ".join(str(v) for v in at[i:i + 12]) + ",\n")
        fh.write("};\n// (class - 1) << 4 | length; a length of 0: two bytes of length follow.\n")
        fh.write("const uint8_t BORTLE_RUNS[] = {\n")
        for i in range(0, len(data), 24):
            fh.write("    " + ",".join(str(v) for v in data[i:i + 24]) + ",\n")
        fh.write("};\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--dl", required=True, help="download directory")
    ap.add_argument("--fetch", action="store_true", help="download the image if missing")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                                                  "lib", "lightmap", "src", "bortle_table.inc"))
    ap.add_argument("--check", action="store_true", help="print the calibration sites' classes")
    args = ap.parse_args()
    S = glow(source_path(args.dl, args.fetch))
    B = table(S)
    if args.check:
        off = 0
        for name, la, lo, want in SITES:
            r = min(int((90 - la) / STEP), ROWS - 1)
            c = int((lo + 180) / STEP) % COLS
            got = int(B[r, c])
            off += abs(got - want)
            log("{:16s} want {} got {}".format(name, want, got))
        log("total classes off:", off)
    data, at = encode(B)
    write(args.out, data, at)
    log("wrote {}: {} bytes of runs; classes {}".format(args.out, len(data),
                                                       np.bincount(B.ravel(), minlength=10)[1:].tolist()))


if __name__ == "__main__":
    main()
