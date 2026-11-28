#!/usr/bin/env python3
"""Today's clouds for the globe (docs/CLOUDS.md): fetches the latest global infrared mosaic,
turns its brightness temperatures into cloud opacity, and resamples that onto the Earth
texture's cube map (docs/EARTH_TEXTURE.md 4: the same faces, warp and border), as the Tab5
will do once per download.

    PY=VENV/bin/python   # Python 3.10+ with numpy and Pillow (as gen_earth.py)
    $PY -I tools/clouds_fetch.py --dl DL_DIR --out OUT_DIR [--source noaa|eumetsat]
    $PY -I tools/clouds_fetch.py --png SAVED.png --out OUT_DIR   # offline, from a saved fetch

--dl: each fetch goes into its own new directory DL_DIR/<source>-<UTC time of the fetch>/ (the
image, the response headers and meta.json); nothing is run from there. The image is untrusted
data: it is opened only as a PNG of the expected size and mode.

Writes OUT_DIR/clouds.bin (CLOUDS.md 5: a 64-byte header, then the 8-bit cloudiness on a 512
and a 128 cube, 1,686,640 bytes; --face 1024: a 1024 and a 128 cube from a 4096 x 2048 fetch,
6,417,520 bytes), OUT_DIR/clouds_equirect.png and surface_equirect.png (the cloudiness and the
surface estimate before resampling, to look at). --etopo builds OUT_DIR/cloud_elev.bin (the
static elevation grid, CLOUDS.md 4.3) from gen_earth.py's cache; later runs reuse it. Needs
numpy and Pillow only.

The steps are the device's (CLOUDS.md 4), in float here; each is written so that a single
pass over the image with small integer tables does it on the P4.
"""

import argparse
import datetime as dt
import json
import os
import re
import struct
import sys
import urllib.request

import numpy as np
from PIL import Image

# --- Sources (checked 28 Nov 2026; CLOUDS.md 2 and LICENSES.md) ------------------------------
# NOAA/NESDIS Global Mosaic of Geostationary Satellite Imagery (GMGSI), longwave infrared
# (~11-12 um), through nowCOAST's WMS: hourly, ~3 km, 72.7 S - 72.7 N, the last ~8 hours kept.
# 8-bit grey, brighter = colder; 255 = no data (beyond the satellites' discs).
NOAA = ("https://nowcoast.noaa.gov/geoserver/satellite/wms?SERVICE=WMS&VERSION=1.3.0"
        "&REQUEST=GetMap&LAYERS=global_longwave_imagery_mosaic&STYLES=&CRS=CRS:84"
        "&BBOX=-180,-90,180,90&WIDTH={w}&HEIGHT={h}&FORMAT=image/png")
# EUMETSAT EUMETView, "Geostationary Ring IR10.8 um Image - Multimission": every 3 hours,
# about 3 hours late, to ~80 degrees. RGB (grey), brighter = colder; 255 = no data.
EUMETSAT = ("https://view.eumetsat.int/geoserver/wms?SERVICE=WMS&VERSION=1.3.0"
            "&REQUEST=GetMap&LAYERS=mumi:worldcloudmap_ir108&STYLES=&CRS=CRS:84"
            "&BBOX=-180,-90,180,90&WIDTH={w}&HEIGHT={h}&FORMAT=image/png")
# (URL, source id in clouds.bin, grey gain and offset onto NOAA's scale: EUMETView's stretch is
# flatter; fitted on quantiles of the two images of 28 Nov 2026 00/02 UTC where both have data).
SOURCES = {"noaa": (NOAA, 1, 1.0, 0.0), "eumetsat": (EUMETSAT, 2, 1.255, -24.0)}
USER_AGENT = "overpass-clouds/0.1"   # generic: no names, no contact details
SRC_W, SRC_H = 2048, 1024            # 0.176 degree a pixel: a 512 level-0 texel at a face's centre
NODATA = 254                         # grey at or above: no data

# --- The cloud map's format (CLOUDS.md 5) ------------------------------------------------------
MAGIC = b"OVPC"
VERSION = 1
HEADER_BYTES = 64
LEVELS = ((512, 2), (128, 8))   # (texels a face edge, supersamples a texel edge): earth.bin's
WARP_C0, WARP_C1 = 1.2, -0.2    # EARTH_TEXTURE.md 4.2 (copied, not imported: the format is fixed)
E2_WGS = (1.0 / 298.257223563) * (2.0 - 1.0 / 298.257223563)

# --- From infrared to opacity (CLOUDS.md 4.3) ----------------------------------------------------
BLOCK = 16          # the surface estimate's blocks: 16 x 16 pixels (2.8 degrees)
SUB = 4             # ... each the warmest of its 4 x 4 sub-blocks' means
WIN = 2             # ... then the warmest within +-2 blocks (14 degrees across)
ZONAL_MARGIN = (28, 60)   # a block's surface can be at most this much colder than its latitude's
                          # warmest: sea, land (winter land under an inversion is far colder)
# The stored value is the cloudiness c in [0, 2] as round(127.5 c): c = 0 clear, c = 1 where a
# cloud turns opaque, beyond that how much colder (higher, thicker) it is. The device turns it
# into opacity and brightness with two 256-entry tables (CLOUDS.md 6), so the look is tuned
# without touching the data.
D0, D1 = 14.0, 60.0     # colder than the surface by D0 grey: c = 0; by D1: c = 1
COLD0, COLD1 = 150.0, 205.0   # and anything this cold is cloud whatever the surface: c = 1 at COLD1
C_MAX = 2.0
LAPSE = 8.0         # grey a km of ground height (~1.9 grey a kelvin, ~4.5 K a km at the surface)
ELEV_STEP = 25.0    # the elevation grid's metres a step (byte 255: 6,375 m)
FADE_DEG = 3.5      # cloudiness fades to 0 over this many degrees before the no-data edge


def log(*a):
    print(*a, flush=True)


# --- Fetch ---------------------------------------------------------------------------------------
def fetch(source, dl_root):
    url_t = SOURCES[source][0]
    url = url_t.format(w=SRC_W, h=SRC_H)
    now = dt.datetime.now(dt.timezone.utc)
    d = os.path.join(dl_root, "{}-{}".format(source, now.strftime("%Y%m%dT%H%M%SZ")))
    os.makedirs(d, exist_ok=False)
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=60) as r:
        body = r.read(8 << 20)
        headers = dict(r.headers.items())
        status = r.status
    ctype = headers.get("Content-Type", headers.get("content-type", ""))
    if status != 200 or not ctype.startswith("image/png") or body[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit("not a PNG ({} {}): {!r}".format(status, ctype, body[:200]))
    path = os.path.join(d, "ir.png")
    with open(path, "wb") as f:
        f.write(body)
    # GeoServer names the frame it chose: "99 Default value used: time=2026-11-28T02:00:00.000Z"
    warn = " ".join(v for k, v in headers.items() if k.lower() == "warning")
    m = re.search(r"time=(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d)", warn)
    meta = {"source": source, "url": url, "fetched": now.isoformat(), "bytes": len(body),
            "frame": m.group(1) + "Z" if m else None, "warning": warn}
    with open(os.path.join(d, "meta.json"), "w") as f:
        json.dump(meta, f, indent=1)
    with open(os.path.join(d, "headers.txt"), "w") as f:
        f.write("\n".join("{}: {}".format(k, v) for k, v in headers.items()))
    log("fetched {} bytes, frame {} -> {}".format(len(body), meta["frame"], path))
    return path, meta


def load_grey(path):
    im = Image.open(path)
    if im.format != "PNG" or im.size[0] > 8192 or im.size[1] > 4096 or im.size[0] != 2 * im.size[1]:
        raise SystemExit("unexpected image: {} {} {}".format(im.format, im.size, im.mode))
    a = np.asarray(im.convert("LA") if im.mode in ("LA", "RGBA", "PA") else im.convert("L"))
    if a.ndim == 3:
        g = a[..., 0].astype(np.float32)
        g[a[..., 1] == 0] = 255.0
        return g
    return a.astype(np.float32)


# --- Infrared to opacity -----------------------------------------------------------------------
def block_reduce_min(g, ok, bh, bw):
    """Per block: the warmest (lowest grey) of its SUB x SUB sub-blocks' means over the pixels
    where ok; inf where a block has none."""
    s = BLOCK // SUB
    v = np.where(ok, g, 0.0).reshape(bh * SUB, s, bw * SUB, s).sum(axis=(1, 3))
    n = ok.reshape(bh * SUB, s, bw * SUB, s).sum(axis=(1, 3))
    m = np.where(n >= s * s // 4, v / np.maximum(n, 1), np.inf)   # a quarter of a sub-block at least
    return m.reshape(bh, SUB, bw, SUB).min(axis=(1, 3))


def window_min(blk):
    bh = blk.shape[0]
    loc = np.full_like(blk, np.inf)
    for dy in range(-WIN, WIN + 1):
        ys = np.clip(np.arange(bh) + dy, 0, bh - 1)
        for dx in range(-WIN, WIN + 1):
            loc = np.minimum(loc, np.roll(blk[ys], -dx, axis=1))
    return loc


def zonal(blk):
    """Each block row's warmest (its finite blocks' 10th percentile), smoothed over +-2 rows."""
    bh = blk.shape[0]
    zon = np.array([np.percentile(r[np.isfinite(r)], 10) if np.isfinite(r).sum() >= 4 else np.inf for r in blk])
    zs = zon.copy()
    for j in range(bh):
        w = zon[max(0, j - 2):j + 3]
        w = w[np.isfinite(w)]
        zs[j] = w.mean() if len(w) else np.inf
    return zs


def upsample(base, H, W):
    """A 3 x 3 box over the block grid, then bilinear up to the pixels (wrapping in longitude)."""
    bh, bw = base.shape
    pad = np.concatenate([base[:, -1:], base, base[:, :1]], axis=1)
    pad = np.concatenate([pad[:1], pad, pad[-1:]], axis=0)
    box = sum(pad[1 + dy:1 + dy + bh, 1 + dx:1 + dx + bw] for dy in (-1, 0, 1) for dx in (-1, 0, 1)) / 9.0
    fy = (np.arange(H) + 0.5) / BLOCK - 0.5
    fx = (np.arange(W) + 0.5) / BLOCK - 0.5
    y0 = np.clip(np.floor(fy).astype(int), 0, bh - 2)
    ty = np.clip(fy - y0, 0, 1)[:, None]
    x0 = np.floor(fx).astype(int)
    tx = (fx - x0)[None, :]
    x0 %= bw
    x1 = (x0 + 1) % bw
    top = box[y0][:, x0] * (1 - tx) + box[y0][:, x1] * tx
    bot = box[y0 + 1][:, x0] * (1 - tx) + box[y0 + 1][:, x1] * tx
    return (top * (1 - ty) + bot * ty).astype(np.float32)


def surface_estimate(g, valid, land):
    """The clear ground's or sea's grey under each pixel, for land and sea apart (a desert at
    noon is far warmer than the sea beside it; Siberia at night far colder): the warmest of the
    nearby sub-block means of the same kind (clouds are colder than what they cover), capped by
    the latitude's warmest of that kind plus a margin (for a window wholly under cloud). Block
    grids are tiny (128 x 64 at 2048 x 1024): on the device, one pass over the image (sums and
    counts a sub-block, by kind) and small loops."""
    H, W = g.shape
    bh, bw = H // BLOCK, W // BLOCK
    bases = []
    for kind in (False, True):
        ok = valid & (land == kind)
        blk = block_reduce_min(g, ok, bh, bw)
        base = np.minimum(window_min(blk), zonal(blk)[:, None] + ZONAL_MARGIN[int(kind)])
        bases.append(base)
    sea, lnd = bases
    # Where a kind has no estimate nearby (inland seas, small islands), use the other kind's.
    sea = np.where(np.isfinite(sea), sea, lnd)
    lnd = np.where(np.isfinite(lnd), lnd, sea)
    sea[~np.isfinite(sea)] = 255.0
    lnd[~np.isfinite(lnd)] = 255.0
    out = np.where(land, upsample(lnd, H, W), upsample(sea, H, W))
    return out


def equirect_land(H, W):
    """Land (True) or sea for each pixel, from the globe's own land mask (lib/globe's
    landmask.inc, 256 a face: what the device already has), read through preview_earth.py."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import preview_earth as pe
    mask = pe.load_landmask()
    lat = np.radians(90.0 - (np.arange(H) + 0.5) * 180.0 / H)
    lon = np.radians(-180.0 + (np.arange(W) + 0.5) * 360.0 / W)
    geoc = np.arctan((1.0 - E2_WGS) * np.tan(lat))
    out = np.zeros((H, W), bool)
    for j in range(H):
        P = np.stack([np.cos(geoc[j]) * np.cos(lon), np.cos(geoc[j]) * np.sin(lon),
                      np.full(W, np.sin(geoc[j]))], axis=1)
        out[j] = pe.land_coverage(mask, P) > 0.5
    return out


def build_elev(etopo_npy, path):
    """The static elevation grid (CLOUDS.md 4.3): 720 x 360 bytes, 0.5 degree, pixel-centred
    from (-180, 90), the land's mean height above sea level in ELEV_STEP metres (water 0), from
    gen_earth.py's cached ETOPO 2022 (5400 x 10800 float metres). 259,200 bytes; on the device
    a const array in the app."""
    e = np.load(etopo_npy, mmap_mode="r")
    H, W = e.shape
    f = H // 360
    m = np.maximum(np.asarray(e, dtype=np.float32), 0.0).reshape(360, f, 720, f).mean(axis=(1, 3))
    q = np.clip(np.round(m / ELEV_STEP), 0, 255).astype(np.uint8)
    with open(path, "wb") as fh:
        fh.write(q.tobytes())
    return q


def elev_km_at(q, H, W):
    """The elevation grid bilinear at the image's pixel centres, in km."""
    gh, gw = q.shape
    z = q.astype(np.float32) * (ELEV_STEP / 1000.0)
    fy = (np.arange(H) + 0.5) * (gh / H) - 0.5
    fx = (np.arange(W) + 0.5) * (gw / W) - 0.5
    y0 = np.clip(np.floor(fy).astype(int), 0, gh - 2)
    ty = np.clip(fy - y0, 0, 1)[:, None]
    x0 = np.floor(fx).astype(int)
    tx = (fx - x0)[None, :]
    x0 %= gw
    x1 = (x0 + 1) % gw
    top = z[y0][:, x0] * (1 - tx) + z[y0][:, x1] * tx
    bot = z[y0 + 1][:, x0] * (1 - tx) + z[y0 + 1][:, x1] * tx
    return top * (1 - ty) + bot * ty


def smoothstep(x, a, b):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def edge_fade(valid):
    """1 inside the data, falling to 0 over FADE_DEG before the no-data edge (a box blur
    of the mask, twice), so that the polar caps' clouds thin out instead of ending on a line."""
    m = valid.astype(np.float32)
    r = int(round(FADE_DEG * valid.shape[1] / 360.0)) // 2
    for _ in range(2):
        c = np.cumsum(np.pad(m, ((r + 1, r), (0, 0)), mode="edge"), axis=0)
        m = (c[2 * r + 1:] - c[:-2 * r - 1]) / (2 * r + 1)
        c = np.cumsum(np.pad(m, ((0, 0), (r + 1, r)), mode="wrap"), axis=1)
        m = (c[:, 2 * r + 1:] - c[:, :-2 * r - 1]) / (2 * r + 1)
    return np.clip(2.0 * m - 1.0, 0.0, 1.0) * valid


def erode(valid, r):
    """valid only where every pixel within r (a square) is: the server's resampling leaves a
    rim of in-between greys along the no-data edge, which would read as a line of cold cloud."""
    v = valid.copy()
    for ax, mode in ((0, "edge"), (1, "wrap")):
        p = np.pad(v, ((r, r), (0, 0)) if ax == 0 else ((0, 0), (r, r)), mode=mode)
        n = v.shape[ax]
        acc = np.ones_like(v)
        for k in range(2 * r + 1):
            acc &= p[k:k + n] if ax == 0 else p[:, k:k + n]
        v = acc
    return v


def opacity(g, land, elev_km):
    """Cloudiness / C_MAX (0..1) and the surface estimate, for grey g. High ground is colder
    than the lowlands around it without any cloud (Tibet, the Andes, Greenland's edge): its
    grey is first taken down by LAPSE a km, as if it were at sea level."""
    valid = erode(g < NODATA, max(1, g.shape[1] // 256))   # the ramp is ~1.3 degrees wide
    g = np.where(valid, g - LAPSE * elev_km, g)
    base = surface_estimate(g, valid, land)
    d = g - base
    c = np.maximum((d - D0) / (D1 - D0), (g - COLD0) / (COLD1 - COLD0))
    c = np.clip(c, 0.0, C_MAX) * edge_fade(valid)
    return (c / C_MAX).astype(np.float32), base


# --- The cube map (EARTH_TEXTURE.md 4) ---------------------------------------------------------
def unwarp(s):
    x = np.array(s, dtype=np.float64)
    for _ in range(8):
        x -= (x * (WARP_C0 + WARP_C1 * x * x) - s) / (WARP_C0 + 3 * WARP_C1 * x * x)
    return x


def face_dirs(face, x, y):
    one = np.ones_like(x)
    v = [None, None, None]
    major = face // 2
    others = [k for k in range(3) if k != major]
    v[major] = (-1.0 if face & 1 else 1.0) * one
    v[others[0]] = x
    v[others[1]] = y
    v = np.stack(v, axis=-1)
    return v / np.linalg.norm(v, axis=-1, keepdims=True)


def geodetic(v):
    lon = np.degrees(np.arctan2(v[..., 1], v[..., 0]))
    geoc = np.arctan2(v[..., 2], np.hypot(v[..., 0], v[..., 1]))
    return np.degrees(np.arctan(np.tan(geoc) / (1.0 - E2_WGS))), lon


def sample(grid, lat, lon):
    H, W = grid.shape
    fx = (lon + 180.0) * (W / 360.0) - 0.5
    fy = (90.0 - lat) * (H / 180.0) - 0.5
    x0 = np.floor(fx).astype(np.int64)
    y0 = np.clip(np.floor(fy).astype(np.int64), 0, H - 2)
    tx = fx - x0
    ty = np.clip(fy - y0, 0.0, 1.0)
    x0 %= W
    x1 = (x0 + 1) % W
    a = grid[y0, x0] * (1 - tx) + grid[y0, x1] * tx
    b = grid[y0 + 1, x0] * (1 - tx) + grid[y0 + 1, x1] * tx
    return a * (1 - ty) + b * ty


def build_level(alpha, N, k):
    """(6, N + 2, N + 2) uint8: each stored texel the mean of k x k samples of the opacity."""
    st = N + 2
    idx = np.arange(st)
    sub = ((np.arange(k) + 0.5) / k - 0.5) * (2.0 / N)
    s = ((2.0 * idx - 1.0) / N - 1.0)[:, None] + sub[None, :]
    x = unwarp(s.reshape(-1))
    X, Y = np.meshgrid(x, x)                 # (st k, st k): rows along b, columns along a
    out = np.zeros((6, st, st), np.uint8)
    for f in range(6):
        lat, lon = geodetic(face_dirs(f, X, Y))
        v = sample(alpha, lat, lon).reshape(st, k, st, k).mean(axis=(1, 3))
        out[f] = np.clip(np.round(v * 255.0), 0, 255).astype(np.uint8)
    return out


def write_bin(path, levels, frame_unix, source_id):
    body_off = HEADER_BYTES
    hdr = bytearray(HEADER_BYTES)
    struct.pack_into("<4sHHBBHI", hdr, 0, MAGIC, VERSION, HEADER_BYTES, 1, len(levels), source_id, frame_unix)
    off = body_off
    for li, lv in enumerate(levels):
        N = lv.shape[1] - 2
        struct.pack_into("<HHII", hdr, 16 + 12 * li, N, N + 2, (N + 2) * (N + 2), off)
        off += lv.nbytes
    struct.pack_into("<ff", hdr, 40, WARP_C0, WARP_C1)
    struct.pack_into("<I", hdr, 48, off)
    with open(path, "wb") as f:
        f.write(hdr)
        for lv in levels:
            f.write(lv.tobytes())
    return off


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--dl", help="fetch into a new directory under this one")
    ap.add_argument("--png", help="use a saved image instead of fetching")
    ap.add_argument("--source", default="noaa", choices=sorted(SOURCES))
    ap.add_argument("--frame", help="the frame's UTC time (YYYY-MM-DDTHH:MM:SSZ) with --png")
    ap.add_argument("--out", required=True)
    ap.add_argument("--etopo", help="gen_earth.py's cached etopo.npy: (re)build OUT/cloud_elev.bin from it")
    ap.add_argument("--face", type=int, default=512, choices=(512, 1024), help="level 0's texels a face edge")
    args = ap.parse_args()
    global SRC_W, SRC_H, BLOCK
    if args.face == 1024:   # twice the pixels, the same blocks in degrees
        SRC_W, SRC_H, BLOCK = 4096, 2048, 32
    if bool(args.dl) == bool(args.png):
        ap.error("give one of --dl and --png")
    os.makedirs(args.out, exist_ok=True)
    if args.png:
        path, frame = args.png, args.frame
        mp = os.path.join(os.path.dirname(args.png), "meta.json")
        if frame is None and os.path.exists(mp):
            frame = json.load(open(mp)).get("frame")
    else:
        path, meta = fetch(args.source, args.dl)
        frame = meta["frame"]
    g = load_grey(path)
    if g.shape != (SRC_H, SRC_W):
        g = np.asarray(Image.fromarray(g).resize((SRC_W, SRC_H), Image.BILINEAR))
    gain, off = SOURCES[args.source][2:]
    g = np.where(g < NODATA, np.clip(g * gain + off, 0, NODATA - 1), g).astype(np.float32)
    ep = os.path.join(args.out, "cloud_elev.bin")
    if args.etopo:
        q = build_elev(args.etopo, ep)
    elif os.path.exists(ep):
        q = np.fromfile(ep, np.uint8).reshape(360, 720)
    else:
        log("no elevation grid (--etopo): high ground may show as cloud")
        q = np.zeros((360, 720), np.uint8)
    land = equirect_land(*g.shape)
    a, base = opacity(g, land, np.where(land, elev_km_at(q, *g.shape), 0.0))   # a: c / C_MAX
    Image.fromarray(np.round(a * 255).astype(np.uint8)).save(os.path.join(args.out, "clouds_equirect.png"))
    Image.fromarray(np.clip(base, 0, 255).astype(np.uint8)).save(os.path.join(args.out, "surface_equirect.png"))
    levels = [build_level(a, N, k) for N, k in ((args.face, LEVELS[0][1]),) + LEVELS[1:]]
    frame_unix = 0
    if frame:
        frame_unix = int(dt.datetime.strptime(frame, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=dt.timezone.utc).timestamp())
    n = write_bin(os.path.join(args.out, "clouds.bin"), levels, frame_unix, SOURCES[args.source][1])
    valid = g < NODATA
    log("frame {}: mean cloudiness (to 1) {:.0%} of the covered area, {:.0%} past half-opaque, {} bytes -> {}".format(
        frame, float(np.minimum(2 * a[valid], 1).mean()), float((a[valid] > 0.25).mean()), n, os.path.join(args.out, "clouds.bin")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
