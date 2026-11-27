#!/usr/bin/env python3
"""Coastlines and a land mask for the satellite's-view globe (lib/globe), from Natural Earth.

    python3 tools/gen_coastlines.py            # downloads, writes lib/globe/src/*.inc
    python3 tools/gen_coastlines.py --src DIR  # reads ne_110m_coastline.geojson and
                                               # ne_110m_land.geojson from DIR instead

Natural Earth 1:110m (public domain, naturalearthdata.com; the GeoJSON copies in
github.com/nvkelso/natural-earth-vector, pinned below). Python standard library only.

Writes two files, both included by lib/globe/src/globe.cpp:

  coastlines.inc  every coastline polyline as int16 unit vectors (x, y, z) * 32767 in the
                  Earth-fixed frame (ECEF axes: x to 0N 0E, y to 0N 90E, z to the north
                  pole). Each vertex is the geocentric direction of its geodetic latitude and
                  longitude on the WGS-84 ellipsoid, so it lines up with satellite positions
                  and lib/astro's observerEcef(). Repeated vertices are dropped; nothing else
                  is simplified (110m is already coarse). 6 bytes a vertex, no trig on the
                  device.
  landmask.inc    land (1) or sea (0) on a cube map: six faces of N x N cells, one bit each,
                  32 cells to a uint32_t word, row-major. Face f: 0 +X, 1 -X, 2 +Y, 3 -Y,
                  4 +Z, 5 -Z; within a face, (a, b) = (y, z) for the X faces, (x, z) for Y,
                  (x, y) for Z, each divided by the major axis's magnitude, so in [-1, 1];
                  column = (a + 1) / 2 * N, row = (b + 1) / 2 * N. A cell is land when more
                  than half of its 3 x 3 samples fall inside a Natural Earth land polygon.
"""

import argparse
import json
import math
import os
import sys
import urllib.request

NE_COMMIT = "ca96624a56bd078437bca8184e78163e5039ad19"  # natural-earth-vector master, 2 Jun 2022 (data v4.1.0)
NE_BASE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/{}/geojson/".format(NE_COMMIT)
FILES = ("ne_110m_coastline.geojson", "ne_110m_land.geojson")

FACE_N = 256                    # land mask cells per cube face edge
RASTER_DEG = 0.05               # the equirectangular land raster the mask samples

A = 6378.137                    # WGS-84
F = 1.0 / 298.257223563
E2 = F * (2.0 - F)


def load(src_dir, name):
    if src_dir:
        with open(os.path.join(src_dir, name), "rb") as fh:
            return json.loads(fh.read().decode("utf-8"))
    req = urllib.request.Request(NE_BASE + name, headers={"User-Agent": "overpass-gen-coastlines"})
    with urllib.request.urlopen(req, timeout=60) as resp:
        return json.loads(resp.read().decode("utf-8"))


def geocentric_unit(lat_deg, lon_deg):
    lat, lon = math.radians(lat_deg), math.radians(lon_deg)
    s = math.sin(lat)
    n = A / math.sqrt(1.0 - E2 * s * s)
    x = n * math.cos(lat) * math.cos(lon)
    y = n * math.cos(lat) * math.sin(lon)
    z = n * (1.0 - E2) * s
    r = math.sqrt(x * x + y * y + z * z)
    return x / r, y / r, z / r


def q16(v):
    return max(-32767, min(32767, int(round(v * 32767.0))))


def coastlines(gj):
    lines = []
    for feat in gj["features"]:
        geom = feat["geometry"]
        parts = [geom["coordinates"]] if geom["type"] == "LineString" else geom["coordinates"]
        for part in parts:
            pts = []
            for lon, lat in part:
                p = tuple(q16(c) for c in geocentric_unit(lat, lon))
                if not pts or p != pts[-1]:
                    pts.append(p)
            if len(pts) >= 2:
                lines.append(pts)
    return lines


def land_rings(gj):
    rings = []
    for feat in gj["features"]:
        geom = feat["geometry"]
        polys = [geom["coordinates"]] if geom["type"] == "Polygon" else geom["coordinates"]
        for poly in polys:
            rings.extend(poly)  # outer ring and holes alike: even-odd fill
    return rings


def land_raster(rings):
    """Even-odd scanline fill in latitude/longitude: rows from -90 up, columns from -180."""
    w, h = int(round(360 / RASTER_DEG)), int(round(180 / RASTER_DEG))
    edges = []
    for ring in rings:
        for (x0, y0), (x1, y1) in zip(ring, ring[1:] + ring[:1]):
            if y0 != y1:
                edges.append((x0, y0, x1, y1))
    rows = []
    for j in range(h):
        lat = -90 + (j + 0.5) * RASTER_DEG
        xs = []
        for x0, y0, x1, y1 in edges:
            if (y0 <= lat < y1) or (y1 <= lat < y0):
                xs.append(x0 + (lat - y0) * (x1 - x0) / (y1 - y0))
        xs.sort()
        row = bytearray(w)
        for a, b in zip(xs[0::2], xs[1::2]):
            i0 = max(0, int(math.ceil((a + 180) / RASTER_DEG - 0.5)))
            i1 = min(w - 1, int(math.floor((b + 180) / RASTER_DEG - 0.5)))
            if i1 >= i0:
                row[i0:i1 + 1] = b"\x01" * (i1 - i0 + 1)
        rows.append(row)
    return rows, w, h


def face_vector(face, a, b):
    if face == 0:
        return 1.0, a, b
    if face == 1:
        return -1.0, a, b
    if face == 2:
        return a, 1.0, b
    if face == 3:
        return a, -1.0, b
    if face == 4:
        return a, b, 1.0
    return a, b, -1.0


def land_mask(rows, w, h):
    # The raster is in geodetic latitude; a cube cell's direction is geocentric. Convert.
    k = (1.0 - E2)
    words = []
    sub = (1.0 / 6.0, 0.5, 5.0 / 6.0)
    for face in range(6):
        for r in range(FACE_N):
            bits = [0] * (FACE_N // 32)
            for c in range(FACE_N):
                hits = 0
                for sv in sub:
                    b = ((r + sv) / FACE_N) * 2.0 - 1.0
                    for su in sub:
                        a = ((c + su) / FACE_N) * 2.0 - 1.0
                        x, y, z = face_vector(face, a, b)
                        lon = math.degrees(math.atan2(y, x))
                        geoc = math.atan2(z, math.hypot(x, y))
                        lat = math.degrees(math.atan(math.tan(geoc) / k)) if abs(geoc) < 1.5707 else math.degrees(geoc)
                        i = min(w - 1, int((lon + 180) / RASTER_DEG))
                        j = min(h - 1, max(0, int((lat + 90) / RASTER_DEG)))
                        hits += rows[j][i]
                if hits >= 5:
                    bits[c >> 5] |= 1 << (c & 31)
            words.extend(bits)
    return words


def write_coastlines(path, lines):
    total = sum(len(l) for l in lines)
    out = []
    out.append("// Generated by tools/gen_coastlines.py - do not edit.")
    out.append("// Natural Earth 1:110m coastline (public domain, naturalearthdata.com),")
    out.append("// natural-earth-vector @ {}.".format(NE_COMMIT[:7]))
    out.append("// Geocentric unit vectors * 32767, ECEF axes; {} polylines, {} vertices.".format(len(lines), total))
    out.append("#pragma once")
    out.append("static const int kCoastLineCount = {};".format(len(lines)))
    out.append("static const int kCoastPointCount = {};".format(total))
    starts, n = [], 0
    for l in lines:
        starts.append(n)
        n += len(l)
    starts.append(n)
    out.append("static const uint16_t kCoastLineStart[{}] = {{".format(len(starts)))
    for i in range(0, len(starts), 16):
        out.append("    " + ",".join(str(s) for s in starts[i:i + 16]) + ",")
    out.append("};")
    out.append("static const int16_t kCoastPoints[{}][3] = {{".format(total))
    flat = [p for l in lines for p in l]
    for i in range(0, len(flat), 6):
        out.append("    " + ",".join("{%d,%d,%d}" % p for p in flat[i:i + 6]) + ",")
    out.append("};")
    with open(path, "w") as fh:
        fh.write("\n".join(out) + "\n")
    return total


def write_mask(path, words):
    out = []
    out.append("// Generated by tools/gen_coastlines.py - do not edit.")
    out.append("// Land mask from Natural Earth 1:110m land (public domain, naturalearthdata.com),")
    out.append("// natural-earth-vector @ {}. Cube map, 6 faces of {} x {} cells, 1 bit each".format(NE_COMMIT[:7], FACE_N, FACE_N))
    out.append("// (layout: tools/gen_coastlines.py).")
    out.append("#pragma once")
    out.append("static const int kLandFaceN = {};".format(FACE_N))
    out.append("static const uint32_t kLandMask[{}] = {{".format(len(words)))
    for i in range(0, len(words), 8):
        out.append("    " + ",".join("0x%08x" % wd for wd in words[i:i + 8]) + ",")
    out.append("};")
    with open(path, "w") as fh:
        fh.write("\n".join(out) + "\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--src", help="directory holding the two Natural Earth GeoJSON files")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "lib", "globe", "src"))
    args = ap.parse_args()
    coast = load(args.src, FILES[0])
    land = load(args.src, FILES[1])
    lines = coastlines(coast)
    total = write_coastlines(os.path.join(args.out, "coastlines.inc"), lines)
    print("coastlines: {} polylines, {} vertices, {} bytes of data".format(len(lines), total, total * 6 + 2 * (len(lines) + 1)))
    rows, w, h = land_raster(land_rings(land))
    words = land_mask(rows, w, h)
    write_mask(os.path.join(args.out, "landmask.inc"), words)
    land_cells = sum(bin(wd).count("1") for wd in words)
    print("land mask: {} words ({} bytes), {:.1f}% land cells".format(len(words), len(words) * 4, 100.0 * land_cells / (len(words) * 32)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
