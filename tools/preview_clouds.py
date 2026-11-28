#!/usr/bin/env python3
"""A host preview of today's clouds over the textured globe (docs/CLOUDS.md): preview_earth.py's
frames (1280 x 720, the stereographic camera, rays every S pixels, RGB565 with a dither, lines
over) with the cloud layer of clouds.bin shaded over the Earth texture as CLOUDS.md 6 says.

    PY=VENV/bin/python
    $PY -I tools/preview_clouds.py --earth OUT/earth.bin --clouds OUT/clouds.bin --out PREVIEW
           [--only NAME,...] [--compare] [--no-shadow]

Each scene writes NAME.png (with --compare: clouds on the left, the texture alone on the right).
The Sun is each scene's own time; the clouds are clouds.bin's frame, whatever its time (a
daytime scene over Europe from a night-time frame shows real clouds lit by a made-up Sun).

The Earth's shading is preview_earth.py's (imported; its shade() is copied here with the
cloud layer added at the end, so that tool stays as it is).
"""

import argparse
import datetime as dt
import math
import os
import struct
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import preview_earth as pe  # noqa: E402

# --- The cloud layer's look (CLOUDS.md 6) --------------------------------------------------------
# The stored byte v is the cloudiness c = v / 127.5 (clouds_fetch.py): opacity and brightness
# are two 256-entry tables of it (on the device, indexed by the bilinear v's integer part).
OPACITY_C0, OPACITY_C1, OPACITY_MAX, OPACITY_GAMMA = 0.0, 1.0, 0.97, 1.0
THICK_MIN = 0.76       # a just-opaque cloud's brightness; the coldest (c = 2) are 1


def opacity_lut():
    c = np.arange(256) / 127.5
    t = np.clip((c - OPACITY_C0) / (OPACITY_C1 - OPACITY_C0), 0, 1)
    return OPACITY_MAX * (t * t * (3 - 2 * t)) ** OPACITY_GAMMA


def bright_lut():
    c = np.arange(256) / 127.5
    return THICK_MIN + (1 - THICK_MIN) * np.clip(c - 1.0, 0, 1)


CLOUD_DAY = np.array([0.97, 0.98, 1.00])    # a sunlit cloud top, before the Sun's height
CLOUD_SUNSET = np.array([1.00, 0.76, 0.58])  # its tint as the Sun sets on it
CLOUD_NIGHT = np.array([0.15, 0.165, 0.20])   # faint by night: weather still shows, the lights win
CLOUD_LIFT = 0.04      # clouds stay lit ~2 degrees past the ground's terminator (tops at ~8 km)
DIFFUSE_MIN = 0.52     # the cloud's brightness with the Sun on the horizon, 1 from DIFFUSE_SD up
DIFFUSE_SD = 0.45
SUNSET_W = 5.0         # the tint fades out by sd = 1 / SUNSET_W - CLOUD_LIFT (about 10 degrees)
LIGHTS_THROUGH = 0.35  # the share of a city's light left under an opaque cloud (diffused)
# Shadows and relief, from one more sample of the cloud map towards the Sun (CLOUDS.md 6.2).
SHADOW = 0.55          # the ground's light lost under an opaque cloud's shadow
CLOUD_H = 7.0 / pe.RE_KM   # the shadow's cloud height
SHADOW_MAX = 60.0 / pe.RE_KM   # the offset's cap (the Sun low: the shadow is long and soft)
LIMB_EDGE = 0.80       # past this edge (sin^2 of the view angle) the clouds come from level 1
EMBOSS = 1.6           # a cloud's side away from the Sun darker by this times the cloudiness step
                       # (stored value / 255: colder tops are higher, so this is relief too)


class Clouds:
    def __init__(self, path):
        raw = open(path, "rb").read()
        magic, ver, hb, _tb, nlev, src, frame = struct.unpack_from("<4sHHBBHI", raw, 0)
        assert magic == b"OVPC" and ver == 1, "not an Overpass cloud map"
        self.frame, self.source = frame, src
        self.levels = []
        for li in range(nlev):
            N, stride, fb, off = struct.unpack_from("<HHII", raw, 16 + 12 * li)
            tex = np.frombuffer(raw, np.uint8, count=6 * fb, offset=off).reshape(6, stride, stride)
            self.levels.append((N, stride, tex.astype(np.float64)))
        self.c0, self.c1 = struct.unpack_from("<ff", raw, 40)

    def fetch(self, P, level):
        """Bilinear stored value (0..255) at unit vectors P: EARTH_TEXTURE.md 4.4's fetch, on the same
        faces, warp and border (on the device the Earth's i0, j0 and weights are reused)."""
        N, stride, tex = self.levels[level]
        ax = np.abs(P)
        major = np.where((ax[:, 0] >= ax[:, 1]) & (ax[:, 0] >= ax[:, 2]), 0, np.where(ax[:, 1] >= ax[:, 2], 1, 2))
        idx = np.arange(len(P))
        m = ax[idx, major]
        face = major * 2 + (P[idx, major] < 0)
        a = P[idx, np.where(major == 0, 1, 0)]
        b = P[idx, np.where(major == 2, 1, 2)]
        x, y = a / m, b / m
        s = x * (self.c0 + self.c1 * x * x)
        t = y * (self.c0 + self.c1 * y * y)
        pu = s * (N / 2) + (N / 2 + 0.5)
        pv = t * (N / 2) + (N / 2 + 0.5)
        i0 = np.clip(np.floor(pu).astype(np.int64), 0, N)
        j0 = np.clip(np.floor(pv).astype(np.int64), 0, N)
        fu, fv = pu - i0, pv - j0
        return ((tex[face, j0, i0] * (1 - fu) + tex[face, j0, i0 + 1] * fu) * (1 - fv)
                + (tex[face, j0 + 1, i0] * (1 - fu) + tex[face, j0 + 1, i0 + 1] * fu) * fv)


OPA, BRI = opacity_lut(), bright_lut()


def shade(c, sun, sat, xs, ys, earth, clouds, level, opts):
    """preview_earth.shade's texture path, with the clouds (CLOUDS.md 6)."""
    u = (xs - c.cx) / (2 * c.focal)
    v = (c.cy - ys) / (2 * c.focal)
    d = (c.fwd[None, :] * (1 - u * u - v * v)[:, None] + c.right[None, :] * (2 * u)[:, None]
         + c.up[None, :] * (2 * v)[:, None])
    d /= np.linalg.norm(d, axis=1, keepdims=True)
    E = c.eye
    e = d @ E
    disc = e * e - (E @ E - 1.0)
    hit = (disc >= 0) & (e < 0)
    out = np.tile(pe.SPACE, (len(xs), 1))
    tw = math.sin(math.radians(pe.TERM_DEG))
    invTw = 0.5 / tw
    s2, o2 = 1 / 0.45, 0.3 / 0.45
    cosFoot = 1.0 / np.linalg.norm(sat)
    satDir = pe.norm(sat)
    rg = min(1.0 + pe.ATMOS_KM / pe.RE_KM, 0.5 * (1.0 + np.linalg.norm(E)))
    gi = (~hit) & (e < 0)
    if gi.any():
        gl0 = disc[gi] / (rg * rg - 1.0) + 1.0
        ok = gl0 > 0
        gl = np.minimum(gl0, 1.0)
        G = 0.75 * gl ** 3
        Pc = E[None, :] - d[gi] * e[gi][:, None]
        sdc = Pc @ sun
        lit = (0.82 * pe.smooth(sdc, s2, o2) + 0.18) * G
        col = pe.ATMOS[None, :] * lit[:, None] + pe.SPACE[None, :] * (1 - G)[:, None]
        out[np.flatnonzero(gi)[ok]] = col[ok]
    if not hit.any():
        return out
    t = -e[hit] - np.sqrt(disc[hit])
    P = E[None, :] + d[hit] * t[:, None]
    P /= np.linalg.norm(P, axis=1, keepdims=True)
    sd = P @ sun
    k = pe.smooth(sd, invTw, 0.5)
    bright = 0.2 * np.maximum(sd, 0) + 0.8
    edge = 1.0 - disc[hit]
    e2 = edge * edge
    w = e2 * edge * 0.5
    lit = (0.78 * pe.smooth(sd, s2, o2) + 0.22) * w
    keep = (1 - 0.3 * e2) * (1 - w)

    C, rel, lcode, a, b, ia, ib = earth.fetch(P, level)
    Sa, Sb = sun[ia], sun[ib]
    relief = rel[:, 0] * (Sa - a * sd) + rel[:, 1] * (Sb - b * sd)
    br = np.maximum(bright - pe.RELIEF_GAIN * relief, pe.BRIGHT_MIN)

    # --- Clouds: the opacity here, and one sample towards the Sun (shadow and relief).
    if clouds is not None:
        # Near the limb the rays spread out on the ground (edge = sin^2 of the view angle):
        # level 1 there, or the clouds' contrast aliases into stairs (CLOUDS.md 6.3).
        far = (edge > LIMB_EDGE) if level == 0 else np.ones(len(P), bool)
        V = np.where(far, clouds.fetch(P, 1), clouds.fetch(P, 0) if level == 0 else 0.0)
        vi = np.minimum(np.floor(V).astype(int), 255)
        A, TB = OPA[vi], BRI[vi]
        if opts.shadow:
            # The ground point P is in the shadow of the cloud at P + h tan(z) towards the Sun.
            st = sun[None, :] - P * sd[:, None]                       # the Sun's tangent part, |st| = sin z
            off = np.minimum(CLOUD_H / np.maximum(sd, 1e-3), SHADOW_MAX / np.maximum(np.linalg.norm(st, axis=1), 1e-6))
            Ps = P + st * off[:, None]
            Ps /= np.linalg.norm(Ps, axis=1, keepdims=True)
            Vs = np.where(far, clouds.fetch(Ps, 1), clouds.fetch(Ps, 0) if level == 0 else 0.0)
            As = OPA[np.minimum(np.floor(Vs).astype(int), 255)]
            br = br * (1.0 - SHADOW * As * (1.0 - A))
        else:
            As = A
    day = C * br[:, None]
    L = rel[:, 2:3]
    night = pe.OCEAN_NIGHT + (pe.LAND_NIGHT - pe.OCEAN_NIGHT) * L + C * pe.NIGHT_MUL
    col = night + (day - night) * k[:, None]
    if pe.GLINT_COL.any():
        cv = -(d[hit] * P).sum(axis=1)
        r = d[hit] + 2 * cv[:, None] * P
        g = np.maximum(r @ sun, 0.0) ** pe.GLINT_POW * np.maximum(sd, 0.0)
        col = col + pe.GLINT_COL[None, :] * (g * (1 - L[:, 0]) * k)[:, None]
    lights = pe.LIGHT_GAIN * (lcode / 255.0) ** 2 * (1 - k)

    if clouds is not None:
        kc = pe.smooth(sd + CLOUD_LIFT, invTw, 0.5)
        sdl = np.maximum(sd + CLOUD_LIFT, 0.0)
        cb = (DIFFUSE_MIN + (1 - DIFFUSE_MIN) * np.minimum(sdl / DIFFUSE_SD, 1.0)) * TB
        if opts.shadow:
            cb = cb * np.clip(1.0 - EMBOSS * (Vs - V) / 255.0, 0.55, 1.15)
        warm = np.clip(1.0 - sdl * SUNSET_W, 0.0, 1.0)[:, None]
        dayc = CLOUD_DAY[None, :] * cb[:, None] * (1 - warm + warm * CLOUD_SUNSET[None, :])
        cc = CLOUD_NIGHT[None, :] + (dayc - CLOUD_NIGHT[None, :]) * kc[:, None]
        col = col + (cc - col) * A[:, None]
        lights = lights * (1.0 - (1.0 - LIGHTS_THROUGH) * A)
    light = pe.LIGHT_COL[None, :] * lights[:, None]
    col = col + light - col * light

    col = col * keep[:, None] + pe.ATMOS[None, :] * lit[:, None]
    foot = (P @ satDir) > cosFoot
    col[foot] = col[foot] * 1.07 + pe.FOOT_ADD
    out[hit] = col
    return out


def render(c, sun, sat, S, earth, clouds, level, opts):
    """preview_earth.render with this shade."""
    W, H = c.W, c.H
    gx = np.arange(0, W + S, S, dtype=np.float64)
    gy = np.arange(0, H + S, S, dtype=np.float64)
    X, Y = np.meshgrid(gx, gy)
    col = shade(c, sun, sat, X.ravel() + 0.5, Y.ravel() + 0.5, earth, clouds, level, opts).reshape(len(gy), len(gx), 3)
    if S > 1:
        px = (np.arange(W) + 0.5) / S - 0.5 / S
        py = (np.arange(H) + 0.5) / S - 0.5 / S
        x0, y0 = np.floor(px).astype(int), np.floor(py).astype(int)
        tx, ty = (px - x0)[None, :, None], (py - y0)[:, None, None]
        top = col[y0][:, x0] * (1 - tx) + col[y0][:, x0 + 1] * tx
        bot = col[y0 + 1][:, x0] * (1 - tx) + col[y0 + 1][:, x0 + 1] * tx
        img = top * (1 - ty) + bot * ty
    else:
        img = col[:H, :W]
    th = pe.BAYER[np.arange(H)[:, None] % 4, np.arange(W)[None, :] % 4][..., None]
    q = np.floor(np.clip(img, 0, 1) * np.array([31, 63, 31]) + th)
    q = np.clip(q, 0, [31, 63, 31])
    return (q / np.array([31, 63, 31]) * 255.0).round().astype(np.uint8)


# --- Scenes ------------------------------------------------------------------------------------------
# name: (kind, lat, lon, Sun's UTC time or None for the cloud frame's, zoom, what)
SCENES = {
    "glasgow_noon":   ("sat", 55.86, -4.25, (2026, 11, 28, 12, 0), 1.0, "the ISS's view over Glasgow, noon Sun"),
    "glasgow_frame":  ("sat", 55.86, -4.25, None, 1.0, "over Glasgow at the frame's own time"),
    "atlantic":       ("sat", 42.0, -32.0, (2026, 11, 28, 14, 0), 1.0, "the mid-Atlantic, early afternoon"),
    "europe_dusk":    ("sat", 50.0, 10.0, (2026, 11, 28, 15, 0), 1.0, "the terminator across Europe at dusk"),
    "chase_scotland": ("chase", 54.0, -9.0, (2026, 11, 28, 11, 0), 1.0, "chase view behind the ISS towards Scotland"),
    "outside_zoom4":  ("sat", 30.0, 125.0, None, 4.0, "pulled back x4 over East Asia at the frame's time"),
    "outside_zoom12": ("sat", 15.0, 75.0, None, 12.0, "pulled back x12: the whole disc at the frame's time"),
}


def run_scene(name, spec, earth, clouds, coast, grat, outdir, W, H, opts):
    kind, lat, lon, when, zoom, _ = spec
    if when is None:
        t = dt.datetime.fromtimestamp(clouds.frame, dt.timezone.utc)
        when = (t.year, t.month, t.day, t.hour, t.minute)
    sun = pe.sun_ecef(*when)
    sat = pe.from_latlon(lat, lon) * (1.0 + pe.ISS_H)
    if kind == "sat":
        c = pe.sat_camera(sat, W, H, zoom)
    else:
        # Heading north-north-east, Scotland ahead.
        vel = 0.45 * np.cross(np.array([0, 0, 1.0]), pe.norm(sat)) + np.array([0, 0, 1.0])
        c = pe.chase_camera(sat, vel, W, H, zoom)
    S = pe.pick_step(c)
    spacing = pe.ray_spacing_km(c, S)
    texel0 = 2 * math.pi * pe.RE_KM / 4 / earth.levels[0][0] * 1.06
    level = 0 if spacing < 2.5 * texel0 else 1
    imgs = []
    for cl in ([clouds, None] if opts.compare else [clouds]):
        img = render(c, sun, sat, S, earth, cl, level, opts)
        img = pe.draw_lines(img, c, grat, pe.GRID, 0.16 * 0.5, 1.0)
        img = pe.draw_lines(img, c, coast, pe.COAST, 0.6 * 0.35, 1.1)
        imgs.append(img)
    if len(imgs) > 1:
        img = np.concatenate([imgs[0], np.full((H, 8, 3), 255, np.uint8), imgs[1]], axis=1)
    else:
        img = imgs[0]
    path = os.path.join(outdir, name + ".png")
    Image.fromarray(img).save(path)
    print("{}: Sun {:04d}-{:02d}-{:02d} {:02d}:{:02d} UTC, S={}, level {} -> {}".format(name, *when, S, level, path))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--earth", required=True)
    ap.add_argument("--clouds", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--only", help="comma-separated scene names")
    ap.add_argument("--compare", action="store_true", help="the texture alone beside")
    ap.add_argument("--no-shadow", dest="shadow", action="store_false")
    ap.add_argument("--size", default="1280x720")
    opts = ap.parse_args()
    W, H = (int(v) for v in opts.size.split("x"))
    earth = pe.Earth(opts.earth)
    clouds = Clouds(opts.clouds)
    coast = pe.load_coastlines()
    grat = pe.graticule()
    os.makedirs(opts.out, exist_ok=True)
    print("clouds: frame {} UTC".format(dt.datetime.fromtimestamp(clouds.frame, dt.timezone.utc).strftime("%Y-%m-%d %H:%M")))
    for n in (opts.only.split(",") if opts.only else list(SCENES)):
        run_scene(n, SCENES[n], earth, clouds, coast, grat, opts.out, W, H, opts)
    return 0


if __name__ == "__main__":
    sys.exit(main())
