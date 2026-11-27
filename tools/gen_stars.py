#!/usr/bin/env python3
"""The star table for the sky (lib/sky): J2000 unit vectors, V magnitudes, B-V colours, names.

    python3 tools/gen_stars.py --empty                  # the placeholder: no stars (in the repo now)
    python3 tools/gen_stars.py --out FILE [--mag 6.0]   # from the candidate catalogue, to FILE
    python3 tools/gen_stars.py --licence-cleared [--mag 6.0]
                                                        # the same into lib/sky/src/stars.inc

LICENCE FIRST. No star catalogue has yet been cleared for a commercial Overpass (docs/LICENSES.md,
"Sky"): the Yale Bright Star Catalogue's copyright may still be Yale's, Hipparcos and Tycho-2 are
ESA's CC BY-NC 3.0 IGO. So the repo's stars.inc is empty, and this script writes the real table
into the repo only with --licence-cleared, once the user has settled the question. Until then
--out writes it elsewhere (a private render: tools/render_sky.cpp built with -DSKY_STARS_INC).

The candidate it reads is the IAU Working Group on Star Names' Naked Eye Catalogue (NEC, DR1,
May 2025: exopla.net/wp-content/uploads/2025/05/NEC.csv), every object brighter than V 6.5 from
SIMBAD, with HIP, HR, J2000 position, V, B-V and the IAU proper names. It is cut to --mag (6.0
by default), objects that are not stars (galaxies, clusters, nebulae) are dropped, and entries
within 60 arcseconds of a brighter one (a system's components listed beside the system) are
merged into it, keeping any name. Positions are J2000 at epoch J2000: proper motion is not
applied. Python standard library only; the download is cached in ~/.cache/overpass-sky (or
$OVERPASS_CACHE), not the repo.

Writes, for lib/sky/src/sky.cpp:
  kStars       brightest first: {x, y, z} J2000 unit vector * 32767, V * 20, (B-V) * 50
               (-128: unknown). 8 bytes a star.
  kStarNames   {index, name} for the stars to V 2.05 with an IAU (WGSN) name, Polaris the faintest.
"""

import argparse
import csv
import math
import os
import sys
import urllib.request

NEC_URL = "https://exopla.net/wp-content/uploads/2025/05/NEC.csv"
USER_AGENT = "overpass-gen-stars/1.0 (Overpass satellite-pass tracker; host build tool)"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO_OUT = os.path.join(ROOT, "lib", "sky", "src", "stars.inc")
MERGE_ARCSEC = 60.0
NAME_MAG = 2.05  # names for the named stars this bright (about 50, Polaris the faintest)
NOT_STARS = ("galaxy", "cluster", "nebula", "nova", "qso", "planetary")


def cache_path():
    d = os.environ.get("OVERPASS_CACHE") or os.path.join(os.path.expanduser("~"), ".cache", "overpass-sky")
    d = os.path.join(d, "nec-dr1")
    os.makedirs(d, exist_ok=True)
    return os.path.join(d, "NEC.csv")


def load_nec(src):
    path = src or cache_path()
    if not os.path.exists(path):
        if src:
            sys.exit("missing " + path)
        req = urllib.request.Request(NEC_URL, headers={"User-Agent": USER_AGENT})
        with urllib.request.urlopen(req, timeout=120) as resp:
            data = resp.read()
        with open(path + ".part", "wb") as fh:
            fh.write(data)
        os.replace(path + ".part", path)
    with open(path, encoding="utf-8-sig") as fh:
        return list(csv.DictReader(fh))


def num(s):
    try:
        return float(s)
    except (TypeError, ValueError):
        return None


def unit(ra_deg, dec_deg):
    ra, dec = math.radians(ra_deg), math.radians(dec_deg)
    return (math.cos(dec) * math.cos(ra), math.cos(dec) * math.sin(ra), math.sin(dec))


def build(rows, mag_cut):
    stars = []
    for r in rows:
        v, ra, dec = num(r["Vmag"]), num(r["RA2000"]), num(r["DE2000"])
        if v is None or ra is None or dec is None or v > mag_cut:
            continue
        kind = (r.get("type") or "").lower()
        other = (r.get("Bayer/other") or "").lower()
        if any(w in kind for w in NOT_STARS) or other.startswith("name ") and "galaxy" in other:
            continue
        stars.append({"v": v, "bv": num(r["B-V color"]), "u": unit(ra, dec), "name": (r["Name"] or "").strip()})
    stars.sort(key=lambda s: s["v"])
    # Merge entries within MERGE_ARCSEC of a brighter one.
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
    names = [(i, s["name"]) for i, s in enumerate(stars) if s["name"] and s["v"] <= NAME_MAG]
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
    print("{}: {} stars, {} names, about {} bytes".format(path, len(stars), len(names), size))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--empty", action="store_true", help="write the empty placeholder into the repo")
    ap.add_argument("--out", help="where to write the table (not the repo)")
    ap.add_argument("--licence-cleared", action="store_true",
                    help="write into lib/sky/src/stars.inc: only once docs/LICENSES.md clears the source")
    ap.add_argument("--src", help="a local copy of NEC.csv")
    ap.add_argument("--mag", type=float, default=6.0)
    args = ap.parse_args()

    if args.empty:
        write(args.out or REPO_OUT, [], ["No catalogue yet: none is cleared for a commercial app (docs/LICENSES.md, Sky)."])
        return
    if not args.out and not args.licence_cleared:
        sys.exit("give --out FILE (outside the repo), or --licence-cleared once docs/LICENSES.md says so")
    out = args.out or REPO_OUT
    if args.out and os.path.abspath(args.out).startswith(os.path.join(ROOT, "lib")) and not args.licence_cleared:
        sys.exit("refusing to write a catalogue into lib/ without --licence-cleared")
    stars = build(load_nec(args.src), args.mag)
    write(out, stars, ["IAU WGSN Naked Eye Catalogue (NEC) DR1, " + NEC_URL + ",",
                       "from SIMBAD (CDS). V <= {:.2f}; merged within {:.0f} arcsec.".format(args.mag, MERGE_ARCSEC)])


if __name__ == "__main__":
    main()
