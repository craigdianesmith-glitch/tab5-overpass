#!/usr/bin/env python3
"""A host preview of the globe with the Earth texture (docs/EARTH_TEXTURE.md), beside today's
flat colours: frames like the Tab5's (1280 x 720, the stereographic camera, rays every S pixels
blended between, RGB565 with an ordered dither, coastlines and graticule over).

    PY=VENV/bin/python   # Python 3.10+ with numpy and Pillow: python3 -m venv VENV &&
                         # VENV/bin/pip install numpy pillow (PlatformIO's has no numpy)
    $PY -I tools/preview_earth.py --bin OUT/earth.bin --out PREVIEW_DIR [--only NAME,...]

Reads the texture through its header, as the device would, and fetches texels exactly as
EARTH_TEXTURE.md 4 says (face, warp, border, bilinear). The shading is EARTH_TEXTURE.md 6's,
in float64 (the device's single-precision version is the next step); the flat-colour half is
lib/globe's shadeSpan formula with the Natural Earth land mask (landmask.inc), so the two
halves differ only in the Earth's surface. Coastlines and the mask are read from lib/globe/src.

Each scene writes NAME.png: the texture on the left, today's look on the right, 1280 x 720 each
(--single: the texture only).
"""

import argparse
import math
import os
import re
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
GLOBE_SRC = os.path.join(HERE, "..", "lib", "globe", "src")
RE_KM = 6371.0

# Style (globe.h's defaults), RGB 0..1.
def hexc(v):
    return np.array([(v >> 16) & 255, (v >> 8) & 255, v & 255], np.float64) / 255.0

SPACE, OCEAN_DAY, LAND_DAY = hexc(0x0b0f13), hexc(0x24557f), hexc(0x4d6b52)
OCEAN_NIGHT, LAND_NIGHT, ATMOS = hexc(0x0c1724), hexc(0x172229), hexc(0x6fa6d6)
COAST, GRID, FOOT_ADD = hexc(0xc3dbe8), hexc(0x9fb4c4), np.array([4, 5, 6]) / 255.0
ATMOS_KM, TERM_DEG = 90.0, 6.0

# The texture's shading (EARTH_TEXTURE.md 6).
NIGHT_MUL = np.array([0.06, 0.07, 0.09])   # the day colour's share at night, over the flat night
LIGHT_COL = np.array([1.00, 0.82, 0.55])   # sodium-warm
LIGHT_GAIN = 0.9
RELIEF_GAIN = 1.0
BRIGHT_MIN = 0.25
GLINT_COL = np.array([0.42, 0.40, 0.35])   # the Sun's glint on water (0 turns it off)
GLINT_POW = 16                              # 4 squarings


# --- The texture --------------------------------------------------------------------------------
class Earth:
    def __init__(self, path):
        raw = open(path, "rb").read()
        magic, ver, hbytes, tb, nlev, _ = struct.unpack_from("<4sHHBBH", raw, 0)
        assert magic == b"OVPE" and ver == 1 and tb == 4, "not an Overpass earth texture"
        self.c0, self.c1, self.relief_a, self.relief_p = struct.unpack_from("<ffff", raw, 12)
        self.levels = []
        for li in range(nlev):
            N, stride, face_bytes, off, _ = struct.unpack_from("<HHIII", raw, 32 + 16 * li)
            tex = np.frombuffer(raw, "<u4", count=6 * stride * stride, offset=off).reshape(6, stride, stride)
            self.levels.append((N, stride, tex))
        self.relief = np.frombuffer(raw, "<f4", count=1024, offset=128).reshape(256, 4).astype(np.float64)

    def fetch(self, P, level):
        """Bilinear colour (sRGB 0..1), relief (alpha, beta, land fraction), lights code (0..255,
        bilinear) and the face's (a, b) components of P, for unit vectors P (n, 3)."""
        N, stride, tex = self.levels[level]
        ax = np.abs(P)
        major = np.where((ax[:, 0] >= ax[:, 1]) & (ax[:, 0] >= ax[:, 2]), 0, np.where(ax[:, 1] >= ax[:, 2], 1, 2))
        m = ax[np.arange(len(P)), major]
        face = major * 2 + (P[np.arange(len(P)), major] < 0)
        ia = np.where(major == 0, 1, 0)
        ib = np.where(major == 2, 1, 2)
        a = P[np.arange(len(P)), ia]
        b = P[np.arange(len(P)), ib]
        x, y = a / m, b / m
        s = x * (self.c0 + self.c1 * x * x)
        t = y * (self.c0 + self.c1 * y * y)
        pu = s * (N / 2) + (N / 2 + 0.5)
        pv = t * (N / 2) + (N / 2 + 0.5)
        i0 = np.clip(np.floor(pu).astype(np.int64), 0, N)
        j0 = np.clip(np.floor(pv).astype(np.int64), 0, N)
        fu, fv = pu - i0, pv - j0
        w = [(1 - fu) * (1 - fv), fu * (1 - fv), (1 - fu) * fv, fu * fv]
        q = [tex[face, j0, i0], tex[face, j0, i0 + 1], tex[face, j0 + 1, i0], tex[face, j0 + 1, i0 + 1]]
        col = np.zeros((len(P), 3))
        rel = np.zeros((len(P), 3))
        lig = np.zeros(len(P))
        for wk, qk in zip(w, q):
            r5, g6, b5 = (qk >> 11) & 31, (qk >> 5) & 63, qk & 31
            col += wk[:, None] * np.stack([r5 / 31.0, g6 / 63.0, b5 / 31.0], axis=1)
            code = (qk >> 16) & 255
            rel += wk[:, None] * self.relief[code, :3]
            lig += wk * ((qk >> 24) & 255)
        return col, rel, lig, a, b, ia, ib


# --- Today's land mask (landmask.inc) ---------------------------------------------------------------
def load_landmask():
    txt = open(os.path.join(GLOBE_SRC, "landmask.inc")).read()
    N = int(re.search(r"kLandFaceN = (\d+)", txt).group(1))
    words = np.array([int(h, 16) for h in re.findall(r"0x([0-9a-f]{8})", txt)], np.uint64)
    bits = ((words[:, None] >> np.arange(32, dtype=np.uint64)) & 1).astype(np.float64).reshape(6, N, N)
    return N, bits


def land_coverage(mask, P):
    N, bits = mask
    ax = np.abs(P)
    major = np.where((ax[:, 0] >= ax[:, 1]) & (ax[:, 0] >= ax[:, 2]), 0, np.where(ax[:, 1] >= ax[:, 2], 1, 2))
    idx = np.arange(len(P))
    m = ax[idx, major]
    face = major * 2 + (P[idx, major] < 0)
    a = P[idx, np.where(major == 0, 1, 0)]
    b = P[idx, np.where(major == 2, 1, 2)]
    fu = np.clip(a / m * (0.5 * N) + (0.5 * N - 0.5), 0, N - 1.001)
    fv = np.clip(b / m * (0.5 * N) + (0.5 * N - 0.5), 0, N - 1.001)
    i0, j0 = fu.astype(np.int64), fv.astype(np.int64)
    tx, ty = fu - i0, fv - j0
    top = bits[face, j0, i0] * (1 - tx) + bits[face, j0, i0 + 1] * tx
    bot = bits[face, j0 + 1, i0] * (1 - tx) + bits[face, j0 + 1, i0 + 1] * tx
    return top * (1 - ty) + bot * ty


def load_coastlines():
    txt = open(os.path.join(GLOBE_SRC, "coastlines.inc")).read()
    starts = [int(v) for v in re.search(r"kCoastLineStart\[\d+\] = \{([^}]*)\}", txt).group(1).replace("\n", "").split(",") if v.strip()]
    body = txt[txt.index("kCoastPoints"):]
    pts = np.array([[int(u) for u in t] for t in re.findall(r"\{(-?\d+),(-?\d+),(-?\d+)\}", body)], np.float64) / 32767.0
    return [pts[starts[i]:starts[i + 1]] for i in range(len(starts) - 1)]


# --- Sun, frames, camera ------------------------------------------------------------------------------
def sun_ecef(y, mo, d, h, mi):
    """The Sun's direction in the Earth-fixed frame (low precision: the Astronomical Almanac's
    formula, GMST; good to ~0.01 degree, far below what a terminator shows)."""
    a = (14 - mo) // 12
    yy, mm = y + 4800 - a, mo + 12 * a - 3
    jdn = d + (153 * mm + 2) // 5 + 365 * yy + yy // 4 - yy // 100 + yy // 400 - 32045
    jd = jdn - 0.5 + (h + mi / 60.0) / 24.0
    n = jd - 2451545.0
    L = math.radians((280.460 + 0.9856474 * n) % 360)
    g = math.radians((357.528 + 0.9856003 * n) % 360)
    lam = L + math.radians(1.915) * math.sin(g) + math.radians(0.020) * math.sin(2 * g)
    eps = math.radians(23.439 - 0.0000004 * n)
    v = np.array([math.cos(lam), math.cos(eps) * math.sin(lam), math.sin(eps) * math.sin(lam)])
    gmst = math.radians((280.46061837 + 360.98564736629 * n) % 360)
    c, s = math.cos(gmst), math.sin(gmst)
    return np.array([c * v[0] + s * v[1], -s * v[0] + c * v[1], v[2]])


def from_latlon(lat, lon):
    la, lo = math.radians(lat), math.radians(lon)
    return np.array([math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la)])


def norm(v):
    return v / np.linalg.norm(v)


class Camera:
    pass


def sat_camera(sat, W, H, zoom=1.0, yaw=0.0, pitch=0.0):
    """globe.cpp's makeCamera, satellite mode."""
    c = Camera()
    c.W, c.H, c.cx, c.cy = W, H, W * 0.5, H * 0.5
    r = np.linalg.norm(sat)
    c.eye = sat * zoom
    f0 = norm(-c.eye)
    u0 = norm(np.array([0, 0, 1.0]) - f0 * f0[2])
    r0 = np.cross(f0, u0)
    cy_, sy_ = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    f1 = f0 * cy_ + r0 * sy_
    c.right = r0 * cy_ - f0 * sy_
    cp, sp = math.cos(math.radians(pitch)), math.sin(math.radians(pitch))
    c.fwd = f1 * cp + u0 * sp
    c.up = u0 * cp - f1 * sp
    alpha = math.asin(1.0 / (r * zoom))
    target = 0.44 * min(W, H) * (0.6 + 0.4 / zoom)
    c.focal = target / (2 * math.tan(0.5 * alpha))
    return c


def chase_camera(sat, vel, W, H, zoom=1.0, yaw=0.0, pitch=0.0):
    """globe.cpp's chaseCamera."""
    c = Camera()
    c.W, c.H, c.cx, c.cy = W, H, W * 0.5, H * 0.5
    up = norm(sat)
    al = norm(vel - up * np.dot(vel, up))
    ac = np.cross(al, up)  # satAxes: across = along x up
    dist = 0.06 * zoom
    az, el = math.radians(yaw), math.radians(18.0 + pitch)
    off = al * (-math.cos(el) * math.cos(az)) + ac * (math.cos(el) * math.sin(az)) + up * math.sin(el)
    c.eye = sat + off * dist
    c.fwd = norm(sat - up * (0.18 * dist) - c.eye)
    c.up = norm(up - c.fwd * np.dot(up, c.fwd))
    c.right = np.cross(c.fwd, c.up)
    c.focal = 0.5 * min(W, H) / (2 * math.tan(0.5 * math.radians(32.0)))
    return c


def project(c, p):
    v = p - c.eye
    n = np.linalg.norm(v, axis=-1)
    den = n + v @ c.fwd
    ok = den > 1e-3 * n
    k = 2 * c.focal / np.where(ok, den, 1.0)
    return c.cx + k * (v @ c.right), c.cy - k * (v @ c.up), ok


# --- Shading --------------------------------------------------------------------------------------------
def smooth(x, s, o):
    t = np.clip(x * s + o, 0.0, 1.0)
    return t * t * (3 - 2 * t)


def shade(c, sun, sat, xs, ys, mode, earth=None, mask=None, level=0):
    """Colours (n, 3) for rays through screen points (xs, ys): the device's shadeSpan with the
    texture (mode 'tex') or the flat colours (mode 'flat')."""
    u = (xs - c.cx) / (2 * c.focal)
    v = (c.cy - ys) / (2 * c.focal)
    d = (c.fwd[None, :] * (1 - u * u - v * v)[:, None] + c.right[None, :] * (2 * u)[:, None]
         + c.up[None, :] * (2 * v)[:, None])
    d /= np.linalg.norm(d, axis=1, keepdims=True)
    E = c.eye
    e = d @ E
    disc = e * e - (E @ E - 1.0)        # cos^2 of the view angle at the hit (D1 / |d|^2)
    hit = (disc >= 0) & (e < 0)
    out = np.tile(SPACE, (len(xs), 1))
    tw = math.sin(math.radians(TERM_DEG))
    invTw = 0.5 / tw
    s2, o2 = 1 / 0.45, 0.3 / 0.45
    cosFoot = 1.0 / np.linalg.norm(sat)
    satDir = norm(sat)
    # The glow beyond the limb.
    rg = min(1.0 + ATMOS_KM / RE_KM, 0.5 * (1.0 + np.linalg.norm(E)))
    gi = (~hit) & (e < 0)
    if gi.any():
        gl0 = disc[gi] / (rg * rg - 1.0) + 1.0
        ok = gl0 > 0
        gl = np.minimum(gl0, 1.0)
        G = 0.75 * gl ** 3
        Pc = E[None, :] - d[gi] * e[gi][:, None]
        sdc = Pc @ sun
        lit = (0.82 * smooth(sdc, s2, o2) + 0.18) * G
        col = ATMOS[None, :] * lit[:, None] + SPACE[None, :] * (1 - G)[:, None]
        out[np.flatnonzero(gi)[ok]] = col[ok]
    if not hit.any():
        return out
    t = -e[hit] - np.sqrt(disc[hit])
    P = E[None, :] + d[hit] * t[:, None]
    P /= np.linalg.norm(P, axis=1, keepdims=True)
    sd = P @ sun
    k = smooth(sd, invTw, 0.5)
    bright = 0.2 * np.maximum(sd, 0) + 0.8
    edge = 1.0 - disc[hit]
    e2 = edge * edge
    if mode == "flat":  # the flat colours' limb, as lib/globe's shadeK
        w = e2 * edge * 0.5
        keep = (1 - 0.3 * e2) * (1 - w)
    else:  # the texture's: the haze only near the rim (EARTH_TEXTURE.md 6.1, TexParams::haze)
        w = e2 ** 6 * 0.5
        keep = (1 - 0.25 * e2 * e2) * (1 - w)
    lit = (0.78 * smooth(sd, s2, o2) + 0.22) * w
    if mode == "flat":
        L = land_coverage(mask, P)[:, None]
        nc = OCEAN_NIGHT + (LAND_NIGHT - OCEAN_NIGHT) * L
        dc = OCEAN_DAY + (LAND_DAY - OCEAN_DAY) * L
        col = nc + (dc * bright[:, None] - nc) * k[:, None]
    else:
        C, rel, lcode, a, b, ia, ib = earth.fetch(P, level)
        Sa, Sb = sun[ia], sun[ib]
        relief = rel[:, 0] * (Sa - a * sd) + rel[:, 1] * (Sb - b * sd)
        br = np.maximum(bright - RELIEF_GAIN * relief, BRIGHT_MIN)
        day = C * br[:, None]
        L = rel[:, 2:3]
        night = OCEAN_NIGHT + (LAND_NIGHT - OCEAN_NIGHT) * L + C * NIGHT_MUL
        col = night + (day - night) * k[:, None]
        if GLINT_COL.any():
            # The Sun mirrored in the water: (reflected view ray . sun)^16, on water, times the
            # Sun's height (no glint streak along the terminator).
            cv = -(d[hit] * P).sum(axis=1)
            r = d[hit] + 2 * cv[:, None] * P
            g = np.maximum(r @ sun, 0.0) ** GLINT_POW * np.maximum(sd, 0.0)
            col = col + GLINT_COL[None, :] * (g * (1 - L[:, 0]) * k)[:, None]
        light = LIGHT_COL[None, :] * (LIGHT_GAIN * (lcode / 255.0) ** 2 * (1 - k))[:, None]
        col = col + light - col * light  # "screen": bright cities roll off instead of clipping
    col = col * keep[:, None] + ATMOS[None, :] * lit[:, None]
    foot = (P @ satDir) > cosFoot
    col[foot] = col[foot] * 1.07 + FOOT_ADD
    out[hit] = col
    return out


BAYER = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) / 16.0


def render(c, sun, sat, mode, S, earth=None, mask=None, level=0):
    """Rays every S pixels, the pixels between blended (globe.cpp's earthGrid), then RGB565
    with a 4 x 4 ordered dither, as the device stores it."""
    W, H = c.W, c.H
    gx = np.arange(0, W + S, S, dtype=np.float64)
    gy = np.arange(0, H + S, S, dtype=np.float64)
    X, Y = np.meshgrid(gx, gy)
    col = shade(c, sun, sat, X.ravel() + 0.5, Y.ravel() + 0.5, mode, earth, mask, level).reshape(len(gy), len(gx), 3)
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
    th = BAYER[np.arange(H)[:, None] % 4, np.arange(W)[None, :] % 4][..., None]
    q = np.floor(np.clip(img, 0, 1) * np.array([31, 63, 31]) + th)
    q = np.clip(q, 0, [31, 63, 31])
    return (q / np.array([31, 63, 31]) * 255.0).round().astype(np.uint8)


def draw_lines(img, c, lines, colour, alpha, width):
    """Lines on the sphere's near side, blended over (an approximation of the device's)."""
    base = Image.fromarray(img).convert("RGBA")
    layer = Image.new("RGBA", base.size, (0, 0, 0, 0))
    dr = ImageDraw.Draw(layer)
    rgba = tuple(int(round(v * 255)) for v in colour) + (int(round(alpha * 255)),)
    for pts in lines:
        # Densify so the lens's curvature shows.
        dense = [pts[0]]
        for p, q in zip(pts[:-1], pts[1:]):
            n = max(1, int(math.degrees(math.acos(min(1.0, float(np.dot(p, q))))) / 0.5))
            for i in range(1, n + 1):
                dense.append(norm(p + (q - p) * (i / n)))
        P = np.array(dense)
        vis = (P @ c.eye) - 1.0 >= -1e-5
        x, y, ok = project(c, P)
        good = vis & ok
        seg = []
        for i in range(len(P)):
            if good[i]:
                seg.append((float(x[i]), float(y[i])))
            else:
                if len(seg) > 1:
                    dr.line(seg, fill=rgba, width=max(1, int(round(width))))
                seg = []
        if len(seg) > 1:
            dr.line(seg, fill=rgba, width=max(1, int(round(width))))
    return np.asarray(Image.alpha_composite(base, layer).convert("RGB"))


def graticule():
    lines = []
    for lon in range(0, 360, 30):
        lines.append(np.array([from_latlon(la, lon) for la in range(-90, 91, 3)]))
    for lat in range(-60, 61, 30):
        lines.append(np.array([from_latlon(lat, lo) for lo in range(0, 361, 3)]))
    return lines


def ray_spacing_km(c, S):
    h = np.linalg.norm(c.eye) - 1.0
    return S * h / c.focal * RE_KM


def pick_step(c):
    """globe.cpp's blockSize: the smallest of 1, 2, 4 keeping the disc and glow under 45,000 rays."""
    rd = 2 * c.focal * math.tan(0.5 * math.asin(min(1.0, (1.0 + ATMOS_KM / RE_KM) / np.linalg.norm(c.eye))))
    area = min(math.pi * rd * rd, c.W * c.H)
    for S in (1, 2, 4):
        if area / (S * S) <= 45000:
            return S
    return 4


# --- Scenes ----------------------------------------------------------------------------------------------
ISS_H = 420.0 / RE_KM
SCENES = {
    # name: (kind, lat, lon, (y, mo, d, h, mi) UTC, zoom, extra)
    "glasgow_day":      ("sat", 55.86, -4.25, (2026, 11, 28, 12, 0), 1.0, "Glasgow, low winter Sun at noon"),
    "alps_morning":     ("sat", 46.3, 9.0, (2026, 11, 28, 8, 30), 1.0, "the Alps, morning Sun from the south-east"),
    "himalaya_morning": ("sat", 29.5, 85.0, (2026, 11, 28, 3, 30), 1.0, "the Himalayas, mid-morning"),
    "cairo_night":      ("sat", 30.04, 31.24, (2026, 11, 28, 20, 0), 1.0, "Cairo and the Nile at 22:00"),
    "tokyo_night":      ("sat", 35.68, 139.7, (2026, 11, 28, 13, 0), 1.0, "Tokyo at 22:00"),
    "europe_dusk":      ("sat", 50.0, 10.0, (2026, 11, 28, 15, 0), 1.0, "the terminator across Europe at dusk"),
    "outside_zoom4":    ("sat", 35.0, 15.0, (2026, 11, 28, 17, 0), 4.0, "pulled back x4: Europe, Africa at dusk"),
    "outside_zoom12":   ("sat", 20.0, 30.0, (2026, 11, 28, 18, 0), 12.0, "pulled back x12: the night side's lights"),
    "atlantic_glint":   ("sat", 2.0, -5.0, (2026, 11, 28, 12, 0), 1.0, "the Sun's glint in the Gulf of Guinea"),
    "chase_alps":       ("chase", 47.5, 6.0, (2026, 11, 28, 8, 30), 1.0, "chase view behind the ISS over the Alps"),
}


def run_scene(name, spec, earth, mask, coast, grat, outdir, W, H, single, force_level=None):
    kind, lat, lon, when, zoom, _ = spec
    sun = sun_ecef(*when)
    sat = from_latlon(lat, lon) * (1.0 + ISS_H)
    if kind == "sat":
        c = sat_camera(sat, W, H, zoom)
    else:
        vel = np.cross(np.array([0, 0, 1.0]), norm(sat)) + 0.6 * np.array([0, 0, 1.0])  # east-north-east
        c = chase_camera(sat, vel, W, H, zoom)
    S = pick_step(c)
    spacing = ray_spacing_km(c, S)
    N0 = earth.levels[0][0]
    texel0 = 2 * math.pi * RE_KM / 4 / N0 * 1.06  # ~ level 0's texel at a face's centre
    level = 0 if spacing < 2.5 * texel0 or len(earth.levels) < 2 else 1
    if force_level is not None:
        level = force_level
    tex = render(c, sun, sat, "tex", S, earth=earth, level=level)
    tex = draw_lines(tex, c, grat, GRID, 0.16, 1.0)
    tex = draw_lines(tex, c, coast, COAST, 0.6, 1.1)
    if single:
        img = tex
    else:
        flat = render(c, sun, sat, "flat", S, mask=mask)
        flat = draw_lines(flat, c, grat, GRID, 0.16, 1.0)
        flat = draw_lines(flat, c, coast, COAST, 0.6, 1.1)
        img = np.concatenate([tex, np.full((H, 8, 3), 255, np.uint8), flat], axis=1)
    path = os.path.join(outdir, name + ".png")
    Image.fromarray(img).save(path)
    print("{}: S={} rays {:.0f} km apart at the centre, level {} -> {}".format(name, S, spacing, level, path))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--bin", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--only", help="comma-separated scene names")
    ap.add_argument("--single", action="store_true", help="the texture only, no comparison")
    ap.add_argument("--level", type=int, help="force a level")
    ap.add_argument("--size", default="1280x720")
    args = ap.parse_args()
    W, H = (int(v) for v in args.size.split("x"))
    earth = Earth(args.bin)
    mask = load_landmask()
    coast = load_coastlines()
    grat = graticule()
    os.makedirs(args.out, exist_ok=True)
    names = args.only.split(",") if args.only else list(SCENES)
    for n in names:
        run_scene(n, SCENES[n], earth, mask, coast, grat, args.out, W, H, args.single, args.level)
    return 0


if __name__ == "__main__":
    sys.exit(main())
