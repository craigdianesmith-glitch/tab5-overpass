#!/usr/bin/env python3
"""The star table for the sky (lib/sky): J2000 unit vectors, V magnitudes, B-V colours, names.

    python3 tools/gen_stars.py               # downloads (cached), writes lib/sky/src/stars.inc
    python3 tools/gen_stars.py --mag 5.5     # a different magnitude cut
    python3 tools/gen_stars.py --src FILE    # a local sao.dat or sao.dat.gz
    python3 tools/gen_stars.py --empty       # no stars (the placeholder)

Source: the Smithsonian Astrophysical Observatory Star Catalog (SAO Staff 1966; Smithsonian
Publication 4652, sold by the US Government Printing Office, prepared under NASA grant NSG-87-60)
in the NASA Astronomical Data Center's machine-readable J2000 edition (CDS/ADC I/131A, 1991:
J2000 positions and proper motions by C.A. Smith of the US Naval Observatory). Public domain:
see docs/LICENSES.md, "Sky". Read from the CDS mirror at the Harvard-Smithsonian CfA
(vizier.cfa.harvard.edu/ftp/cats/1/131A/sao.dat.gz) and cached in ~/.cache/overpass-sky (or
$OVERPASS_CACHE), not the repo. Python standard library only.

The table: every SAO star with V <= --mag (6.0 by default), entries flagged deleted dropped,
entries within 60 arcseconds of a brighter one (a pair's components) merged into it. SAO's V is
to 0.1 mag, mostly from the Harvard photometry for the bright stars (a tenth or so off Johnson
V: Sirius -1.6, Polaris 2.1). SAO has no B-V and hardly any photographic magnitudes for bright
stars, so the colour comes from the spectral type (the Henry Draper type: class and subclass,
no luminosity class) by the coarse table below - good for a star's tint, not for science.
Positions are J2000 at epoch J2000 (proper motion to the date is not applied).

Names: the IAU Working Group on Star Names' names (public domain facts, exopla.net) for the
stars to about V 2.1, attached by Henry Draper number.

Writes lib/sky/src/stars.inc, for lib/sky/src/sky.cpp:
  kStars       brightest first: {x, y, z} J2000 unit vector * 32767, V * 20, (B-V) * 50
               (-128: unknown). 8 bytes a star.
  kStarNames   {index, name}.
"""

import argparse
import gzip
import math
import os
import sys
import urllib.request

SAO_URL = "https://vizier.cfa.harvard.edu/ftp/cats/1/131A/sao.dat.gz"
USER_AGENT = "overpass-gen-stars/1.0 (Overpass satellite-pass tracker; host build tool)"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "lib", "sky", "src", "stars.inc")
MERGE_ARCSEC = 60.0

# IAU (WGSN) proper names and the Henry Draper number of the star they belong to, the stars to
# about V 2.1. (Toliman, alpha Centauri B, is merged into Rigil Kentaurus here.)
NAMES = [
    ("Sirius", 48915), ("Canopus", 45348), ("Arcturus", 124897), ("Rigil Kentaurus", 128620),
    ("Vega", 172167), ("Capella", 34029), ("Rigel", 34085), ("Procyon", 61421),
    ("Betelgeuse", 39801), ("Achernar", 10144), ("Hadar", 122451), ("Acrux", 108248),
    ("Altair", 187642), ("Aldebaran", 29139), ("Antares", 148478), ("Spica", 116658),
    ("Pollux", 62509), ("Fomalhaut", 216956), ("Mimosa", 111123), ("Deneb", 197345),
    ("Regulus", 87901), ("Adhara", 52089), ("Castor", 60178), ("Shaula", 158926),
    ("Bellatrix", 35468), ("Gacrux", 108903), ("Elnath", 35497), ("Alnilam", 37128),
    ("Miaplacidus", 80007), ("Alnair", 209952), ("Alioth", 112185), ("Mirfak", 20902),
    ("Dubhe", 95689), ("Kaus Australis", 169022), ("Wezen", 54605), ("Sargas", 159532),
    ("Alkaid", 120315), ("Atria", 150798), ("Alnitak", 37742), ("Menkalinan", 40183),
    ("Peacock", 193924), ("Alhena", 47105), ("Alsephina", 74956), ("Mirzam", 44743),
    ("Alphard", 81797), ("Algieba", 89484), ("Diphda", 4128), ("Hamal", 12929),
    ("Avior", 71129), ("Polaris", 8890), ("Mirach", 6860), ("Menkent", 123139),
    ("Alpheratz", 358), ("Saiph", 38771), ("Nunki", 175191), ("Rasalhague", 159561),
    ("Kochab", 131873), ("Almach", 12533), ("Algol", 19356), ("Denebola", 102647),
]

# B-V at the start of each spectral class (subclass 0), interpolated through the subclasses.
# Coarse values for a tint: dwarfs for O to G, giants for K and M (most naked-eye K and M stars
# are giants); carbon (R, N, C) and S stars very red, Wolf-Rayet (W) blue.
CLASS_BV = [("O", -0.33), ("B", -0.30), ("A", 0.00), ("F", 0.30), ("G", 0.58), ("K", 1.00), ("M", 1.56)]
OTHER_BV = {"R": 1.7, "N": 2.0, "C": 2.0, "S": 1.8, "W": -0.30}
HD_M_SUBTYPE = {"a": 0, "b": 3, "c": 6, "d": 8}   # the HD's Ma, Mb, Mc, Md
# Bright stars whose SAO type is composite ('+++'): approximate B-V of the combined light, by
# Henry Draper number (alpha Cen, Antares, Avior, eta Cen, gamma Per, beta Cap).
COMPOSITE_BV = {128620: 0.71, 148478: 1.83, 71129: 1.20, 127972: -0.19, 18925: 0.70, 193495: 0.79}


def cache_path():
    d = os.environ.get("OVERPASS_CACHE") or os.path.join(os.path.expanduser("~"), ".cache", "overpass-sky")
    d = os.path.join(d, "sao-i131a")
    os.makedirs(d, exist_ok=True)
    return os.path.join(d, "sao.dat.gz")


def open_sao(src):
    path = src or cache_path()
    if not os.path.exists(path):
        if src:
            sys.exit("missing " + path)
        req = urllib.request.Request(SAO_URL, headers={"User-Agent": USER_AGENT})
        with urllib.request.urlopen(req, timeout=300) as resp:
            data = resp.read()
        with open(path + ".part", "wb") as fh:
            fh.write(data)
        os.replace(path + ".part", path)
    if path.endswith(".gz"):
        return gzip.open(path, "rt", encoding="latin-1")
    return open(path, encoding="latin-1")


def bv_from_type(sp):
    sp = sp.strip()
    if not sp or sp.startswith("+"):
        return None
    c = sp[0]
    if c in OTHER_BV:
        return OTHER_BV[c]
    classes = [k for k, _ in CLASS_BV]
    if c not in classes:
        return None
    i = classes.index(c)
    rest = sp[1:]
    if rest[:1].isdigit():
        sub = int(rest[0])
    elif c == "M" and rest[:1] in HD_M_SUBTYPE:
        sub = HD_M_SUBTYPE[rest[0]]
    else:
        sub = 0
    lo = CLASS_BV[i][1]
    hi = CLASS_BV[i + 1][1] if i + 1 < len(CLASS_BV) else 1.8
    return lo + (hi - lo) * sub / 10.0


def field(line, a, b):
    """Bytes a..b (1-based, inclusive) of a fixed-width record, as in the ReadMe."""
    return line[a - 1:b]


def read_sao(src, mag_cut):
    stars = []
    with open_sao(src) as fh:
        for line in fh:
            if field(line, 7, 7) == "D":
                continue
            try:
                v = float(field(line, 81, 84))
                ra = float(field(line, 184, 193))   # J2000, radians
                dec = float(field(line, 194, 204))
            except ValueError:
                continue
            if v >= 99.0 or v > mag_cut:
                continue
            hd = field(line, 118, 123).strip()
            hdn = int(hd) if hd.isdigit() else None
            bv = COMPOSITE_BV.get(hdn, bv_from_type(field(line, 85, 87)))
            stars.append({"v": v, "bv": bv,
                          "u": (math.cos(dec) * math.cos(ra), math.cos(dec) * math.sin(ra), math.sin(dec)),
                          "hd": hdn, "name": ""})
    return stars


def build(stars):
    stars.sort(key=lambda s: s["v"])
    by_hd = {s["hd"]: s for s in stars if s["hd"]}
    for name, hd in NAMES:
        if hd in by_hd and not by_hd[hd]["name"]:
            by_hd[hd]["name"] = name
        elif hd not in by_hd:
            print("warning: no star HD {} for {}".format(hd, name), file=sys.stderr)
    # Merge entries within MERGE_ARCSEC of a brighter one, keeping a name and a colour.
    cosmax = math.cos(math.radians(MERGE_ARCSEC / 3600.0))
    cell = math.radians(0.05)
    grid, kept = {}, []
    for s in stars:
        band = int(math.floor(math.asin(s["u"][2]) / cell))  # declination bands 180 arcsec wide
        merged = None
        for dk in (-1, 0, 1):
            for t in grid.get(band + dk, ()):
                if sum(a * b for a, b in zip(s["u"], t["u"])) >= cosmax:
                    merged = t
                    break
            if merged:
                break
        if merged:
            if not merged["name"] and s["name"]:
                merged["name"] = s["name"]
            if merged["bv"] is None and s["bv"] is not None:
                merged["bv"] = s["bv"]
            continue
        grid.setdefault(band, []).append(s)
        kept.append(s)
    return kept


def write(path, stars, source_note):
    names = [(i, s["name"]) for i, s in enumerate(stars) if s["name"]]
    out = []
    w = out.append
    w("// Generated by tools/gen_stars.py - do not edit.")
    for line in source_note:
        w("// " + line)
    w("// {} stars, brightest first; {} names.".format(len(stars), len(names)))
    w("#pragma once")
    w("static const int kStarCount = {};".format(len(stars)))
    w("static const StarRecord kStars[{}] = {{".format(max(1, len(stars))))
    if not stars:
        w("    {0, 0, 0, 0, kNoColour},  // (no stars: a zero-length array is not C++)")
    row = []
    for i, s in enumerate(stars):
        x, y, z = (int(round(c * 32767)) for c in s["u"])
        m = max(-128, min(127, int(round(s["v"] * 20))))
        bv = -128 if s["bv"] is None else max(-127, min(127, int(round(s["bv"] * 50))))
        row.append("{{{},{},{},{},{}}}".format(x, y, z, m, bv))
        if len(row) == 5 or i == len(stars) - 1:
            w("    " + ",".join(row) + ",")
            row = []
    w("};")
    w("static const int kStarNameCount = {};".format(len(names)))
    w("static const StarNameRecord kStarNames[{}] = {{".format(max(1, len(names))))
    if not names:
        w("    {0, \"\"},")
    for i, n in names:
        w("    {{{}, \"{}\"}},".format(i, n.replace('"', '\\"')))
    w("};")
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("\n".join(out) + "\n")
    size = 8 * len(stars) + sum(4 + len(n) + 1 for _, n in names)
    print("{}: {} stars, {} names, about {} bytes".format(os.path.relpath(path, ROOT), len(stars), len(names), size))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--empty", action="store_true", help="write a table with no stars")
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--src", help="a local sao.dat or sao.dat.gz")
    ap.add_argument("--mag", type=float, default=6.0)
    args = ap.parse_args()
    if args.empty:
        write(args.out, [], ["No stars."])
        return
    stars = build(read_sao(args.src, args.mag))
    write(args.out, stars, [
        "Smithsonian Astrophysical Observatory Star Catalog (SAO Staff 1966), NASA ADC J2000 edition",
        "(CDS I/131A; J2000 positions by C.A. Smith, USNO): public domain (docs/LICENSES.md, Sky).",
        "V <= {:.2f}; within {:.0f} arcsec merged; B-V from the spectral type; IAU (WGSN) names.".format(
            args.mag, MERGE_ARCSEC)])


if __name__ == "__main__":
    main()
