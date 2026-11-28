#!/usr/bin/env python3
"""Constellation lines and names for the sky (lib/sky), from d3-celestial.

    python3 tools/gen_constellations.py            # downloads (cached), writes lib/sky/src/constellations.inc
    python3 tools/gen_constellations.py --src DIR  # reads constellations.lines.json and
                                                   # constellations.json from DIR instead

Source: d3-celestial by Olaf Frohn (github.com/ofrohn/d3-celestial, pinned below), BSD
3-Clause licence (copyright notice in docs/LICENSES.md; it must ship with the firmware). Its
lines follow the IAU's constellation charts, with some changes by its author. Python standard
library only. Downloads go to ~/.cache/overpass-sky (or $OVERPASS_CACHE), not the repo.

Writes lib/sky/src/constellations.inc, included by lib/sky/src/sky.cpp:

  kLineVertex     every distinct line end point (a star) as an int16 J2000 equatorial unit
                  vector (x to RA 0 Dec 0, y to RA 6h, z to the north pole) * 32767. 6 bytes
                  a vertex, about 6 arcseconds of resolution.
  kLineSegment    pairs of indices into kLineVertex, grouped by constellation.
  kConstellation  the IAU abbreviation and name (facts), where to put its label (an int16
                  unit vector, d3-celestial's name position), d3-celestial's rank (1 the
                  best known, 3 the least) and its run of segments.

The vertices are the line stars' own positions, so the lines do not depend on which star
catalogue lib/sky ends up with (docs/LICENSES.md, "Sky"). Serpens is two entries, Caput and
Cauda, as in d3-celestial.
"""

import argparse
import json
import math
import os
import sys
import urllib.request

D3C_COMMIT = "7e720a3de062059d4c5400a379146a601d9010e0"  # d3-celestial master, 5 Jul 2022
D3C_BASE = "https://raw.githubusercontent.com/ofrohn/d3-celestial/{}/data/".format(D3C_COMMIT)
FILES = ("constellations.lines.json", "constellations.json")
USER_AGENT = "overpass-gen-constellations/1.0 (Overpass satellite-pass tracker; host build tool)"

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "lib", "sky", "src", "constellations.inc")
SAME_DEG = 0.002  # end points closer than this are one vertex


def cache_dir():
    d = os.environ.get("OVERPASS_CACHE") or os.path.join(os.path.expanduser("~"), ".cache", "overpass-sky")
    d = os.path.join(d, "d3-celestial-" + D3C_COMMIT[:7])
    os.makedirs(d, exist_ok=True)
    return d


def ascii_name(name):
    """The name in plain ASCII ("Bootes" for "Bo\u00f6tes"): the device's Font0 has no accented
    letters, and drew the UTF-8 bytes as two junk glyphs."""
    import unicodedata
    return unicodedata.normalize("NFKD", name).encode("ascii", "ignore").decode("ascii")


def load(src_dir, name):
    path = os.path.join(src_dir or cache_dir(), name)
    if not os.path.exists(path):
        if src_dir:
            sys.exit("missing " + path)
        req = urllib.request.Request(D3C_BASE + name, headers={"User-Agent": USER_AGENT})
        with urllib.request.urlopen(req, timeout=60) as resp:
            data = resp.read()
        with open(path + ".part", "wb") as fh:
            fh.write(data)
        os.replace(path + ".part", path)
    with open(path, "rb") as fh:
        return json.loads(fh.read().decode("utf-8"))


def unit16(ra_deg, dec_deg):
    ra, dec = math.radians(ra_deg), math.radians(dec_deg)
    v = (math.cos(dec) * math.cos(ra), math.cos(dec) * math.sin(ra), math.sin(dec))
    return tuple(int(round(c * 32767)) for c in v)


def c_string(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--src", help="directory holding the d3-celestial JSON files")
    ap.add_argument("--out", default=OUT)
    args = ap.parse_args()

    lines = load(args.src, FILES[0])["features"]
    names = load(args.src, FILES[1])["features"]
    if len(lines) != len(names) or any(a["id"] != b["id"] for a, b in zip(lines, names)):
        sys.exit("constellations.json and constellations.lines.json disagree")

    verts = []     # (ra, dec)
    index = {}     # rounded key -> vertex index

    def vertex(lon, lat):
        ra = lon % 360.0  # GeoJSON longitude -180..180 is RA in degrees
        key = (round(ra / SAME_DEG), round(lat / SAME_DEG))
        for dk in ((0, 0), (1, 0), (-1, 0), (0, 1), (0, -1)):
            k = (key[0] + dk[0], key[1] + dk[1])
            if k in index:
                return index[k]
        index[key] = len(verts)
        verts.append((ra, lat))
        return index[key]

    cons = []      # (abbr, name, label ra, label dec, rank, first segment, count)
    segs = []
    for lf, nf in zip(lines, names):
        first = len(segs)
        for line in lf["geometry"]["coordinates"]:
            ids = [vertex(p[0], p[1]) for p in line]
            for a, b in zip(ids, ids[1:]):
                if a != b:
                    segs.append((a, b))
        p = nf["properties"]
        lon, lat = nf["geometry"]["coordinates"]
        cons.append((nf["id"], ascii_name(p["name"]), lon % 360.0, lat, int(p.get("rank", 3)), first, len(segs) - first))

    if len(verts) > 65535:
        sys.exit("too many vertices for uint16 indices")
    for a, b in segs:
        if not (0 <= a < len(verts) and 0 <= b < len(verts)):
            sys.exit("bad segment")

    out = []
    w = out.append
    w("// Generated by tools/gen_constellations.py - do not edit.")
    w("// Constellation lines and label positions: d3-celestial (github.com/ofrohn/d3-celestial")
    w("// @ {}), Copyright (c) 2015, Olaf Frohn, BSD 3-Clause (docs/LICENSES.md).".format(D3C_COMMIT[:7]))
    w("// Names and abbreviations: the IAU's 88 constellations (facts); Serpens is two entries.")
    w("// J2000 equatorial unit vectors * 32767; {} constellations, {} vertices, {} segments.".format(
        len(cons), len(verts), len(segs)))
    w("#pragma once")
    w("static const int kConstellationCount = {};".format(len(cons)))
    w("static const int kLineVertexCount = {};".format(len(verts)))
    w("static const int kLineSegmentCount = {};".format(len(segs)))
    w("static const int16_t kLineVertex[{}][3] = {{".format(len(verts)))
    row = []
    for i, (ra, dec) in enumerate(verts):
        row.append("{{{},{},{}}}".format(*unit16(ra, dec)))
        if len(row) == 6 or i == len(verts) - 1:
            w("    " + ",".join(row) + ",")
            row = []
    w("};")
    w("static const uint16_t kLineSegment[{}][2] = {{".format(len(segs)))
    row = []
    for i, (a, b) in enumerate(segs):
        row.append("{{{},{}}}".format(a, b))
        if len(row) == 10 or i == len(segs) - 1:
            w("    " + ",".join(row) + ",")
            row = []
    w("};")
    w("// abbreviation, name, label direction (int16 unit vector), rank, first segment, segments")
    w("static const ConstellationRecord kConstellation[{}] = {{".format(len(cons)))
    for abbr, name, ra, dec, rank, first, count in cons:
        x, y, z = unit16(ra, dec)
        w("    {{{}, {}, {{{},{},{}}}, {}, {}, {}}},".format(c_string(abbr), c_string(name), x, y, z, rank, first, count))
    w("};")
    with open(args.out, "w", encoding="utf-8") as fh:
        fh.write("\n".join(out) + "\n")
    size = len(verts) * 6 + len(segs) * 4 + len(cons) * 16
    print("{}: {} constellations, {} vertices, {} segments, about {} bytes of tables (+ names)".format(
        os.path.relpath(args.out, ROOT), len(cons), len(verts), len(segs), size))


if __name__ == "__main__":
    main()
