#!/usr/bin/env python3
"""Periodic corrections to JPL's approximate planet elements, fitted to JPL Horizons, 1900-2100.

    python3 lib/sky/fit/fit_planets.py        # downloads (cached), writes lib/sky/src/planet_terms.inc

Standish's Keplerian elements (ssd.jpl.nasa.gov/planets/approx_pos.html, Table 1) leave Jupiter
10 and Saturn 14 arcminutes out at worst over 1900-2050 (and Saturn 22 by 2100): the planets
pull on each other (Jupiter and Saturn's 5:2 near-resonance most of all), which fixed ellipses
cannot follow. This fits, for each body, corrections to its heliocentric ecliptic longitude,
latitude and distance: a quadratic in time plus sine and cosine terms whose arguments are
integer combinations i M + j M' of its own mean anomaly and a perturber's (the elements' own
M = L - long. of perihelion), picked one at a time by the largest amplitude left in the
residuals. The target is JPL Horizons' DE440 heliocentric positions (ecliptic of J2000, every
10 days, 1899 Dec to 2100 Feb), fetched once into ~/.cache/overpass-sky. Python standard
library only. lib/sky/src/sky.cpp applies the terms; outside 1900-2100 it uses Standish's
Tables 2a/2b without them.
"""

import math
import os
import sys
import urllib.parse
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
OUT = os.path.join(ROOT, "lib", "sky", "src", "planet_terms.inc")
USER_AGENT = "overpass-fit/1.0 (Overpass satellite-pass tracker; host planet-fit tool)"
HORIZONS = "https://ssd.jpl.nasa.gov/api/horizons.api"

# Body order as in sky.cpp: Mercury, Venus, EM barycentre, Mars, Jupiter, Saturn.
NAMES = ["Mercury", "Venus", "EMB", "Mars", "Jupiter", "Saturn"]
HORIZONS_ID = ["199", "299", "3", "499", "599", "699"]
TABLE1 = [
    ([0.38709927, 0.20563593, 7.00497902, 252.25032350, 77.45779628, 48.33076593],
     [0.00000037, 0.00001906, -0.00594749, 149472.67411175, 0.16047689, -0.12534081]),
    ([0.72333566, 0.00677672, 3.39467605, 181.97909950, 131.60246718, 76.67984255],
     [0.00000390, -0.00004107, -0.00078890, 58517.81538729, 0.00268329, -0.27769418]),
    ([1.00000261, 0.01671123, -0.00001531, 100.46457166, 102.93768193, 0.0],
     [0.00000562, -0.00004392, -0.01294668, 35999.37244981, 0.32327364, 0.0]),
    ([1.52371034, 0.09339410, 1.84969142, -4.55343205, -23.94362959, 49.55953891],
     [0.00001847, 0.00007882, -0.00813131, 19140.30268499, 0.44441088, -0.29257343]),
    ([5.20288700, 0.04838624, 1.30439695, 34.39644051, 14.72847983, 100.47390909],
     [-0.00011607, -0.00013253, -0.00183714, 3034.74612775, 0.21252668, 0.20469106]),
    ([9.53667594, 0.05386179, 2.48599187, 49.95424423, 92.59887831, 113.66242448],
     [-0.00125060, -0.00050991, 0.00193609, 1222.49362201, -0.41897216, -0.28867794]),
]
PERTURBERS = {0: [1, 2, 4], 1: [2, 0, 4], 2: [1, 3, 4], 3: [2, 4, 1], 4: [5], 5: [4]}
# Per component: (unit name, scale from radians/AU, smallest amplitude kept, most terms).
# Longitude and latitude in arcseconds, distance in micro-AU.
COMPONENTS = [("lon", 180 / math.pi * 3600, 1.5, 24), ("lat", 180 / math.pi * 3600, 1.5, 12), ("r", 1e6, 4.0, 16)]
MAX_PERIOD_YEARS = 300.0   # slower terms are left to the quadratic


def cache_dir():
    d = os.environ.get("OVERPASS_CACHE") or os.path.join(os.path.expanduser("~"), ".cache", "overpass-sky")
    d = os.path.join(d, "horizons-vec")
    os.makedirs(d, exist_ok=True)
    return d


def fetch(hid):
    path = os.path.join(cache_dir(), "vec_{}.txt".format(hid))
    if not os.path.exists(path):
        q = {"format": "text", "COMMAND": "'{}'".format(hid), "OBJ_DATA": "'NO'", "MAKE_EPHEM": "'YES'",
             "EPHEM_TYPE": "'VECTORS'", "CENTER": "'500@10'", "REF_PLANE": "'ECLIPTIC'", "REF_SYSTEM": "'ICRF'",
             "VEC_TABLE": "'1'", "OUT_UNITS": "'AU-D'", "CSV_FORMAT": "'YES'", "START_TIME": "'1899-12-01'",
             "STOP_TIME": "'2100-02-01'", "STEP_SIZE": "'10 d'"}
        req = urllib.request.Request(HORIZONS + "?" + urllib.parse.urlencode(q), headers={"User-Agent": USER_AGENT})
        with urllib.request.urlopen(req, timeout=180) as resp:
            data = resp.read()
        with open(path + ".part", "wb") as fh:
            fh.write(data)
        os.replace(path + ".part", path)
    rows, on = [], False
    with open(path) as fh:
        for line in fh:
            if line.startswith("$$SOE"):
                on = True
            elif line.startswith("$$EOE"):
                break
            elif on:
                f = line.split(",")
                rows.append((float(f[0]), float(f[2]), float(f[3]), float(f[4])))
    if not rows:
        sys.exit("no rows from Horizons for " + hid)
    return rows


def elements(body, T):
    v, r = TABLE1[body]
    return [v[k] + r[k] * T for k in range(6)]


def mean_anomaly(body, T):
    x = elements(body, T)
    return math.radians(x[3] - x[4])


def kepler_ecliptic(body, T):
    a, e, I, L, peri, node = elements(body, T)
    I = math.radians(I)
    M = math.radians(((L - peri + 180) % 360) - 180)
    w, W = math.radians(peri - node), math.radians(node)
    E = M + e * math.sin(M)
    for _ in range(12):
        dE = (M - (E - e * math.sin(E))) / (1 - e * math.cos(E))
        E += dE
        if abs(dE) < 1e-12:
            break
    xp, yp = a * (math.cos(E) - e), a * math.sqrt(1 - e * e) * math.sin(E)
    cw, sw, cW, sW, cI, sI = math.cos(w), math.sin(w), math.cos(W), math.sin(W), math.cos(I), math.sin(I)
    x = (cw * cW - sw * sW * cI) * xp + (-sw * cW - cw * sW * cI) * yp
    y = (cw * sW + sw * cW * cI) * xp + (-sw * sW + cw * cW * cI) * yp
    z = (sw * sI) * xp + (cw * sI) * yp
    return x, y, z


def spherical(x, y, z):
    r = math.sqrt(x * x + y * y + z * z)
    return math.atan2(y, x), math.asin(z / r), r


def solve(A, b):
    """Gaussian elimination with partial pivoting."""
    n = len(b)
    M = [row[:] + [b[i]] for i, row in enumerate(A)]
    for c in range(n):
        p = max(range(c, n), key=lambda i: abs(M[i][c]))
        M[c], M[p] = M[p], M[c]
        if abs(M[c][c]) < 1e-300:
            raise ValueError("singular")
        for i in range(c + 1, n):
            f = M[i][c] / M[c][c]
            if f:
                for k in range(c, n + 1):
                    M[i][k] -= f * M[c][k]
    x = [0.0] * n
    for i in range(n - 1, -1, -1):
        x[i] = (M[i][n] - sum(M[i][k] * x[k] for k in range(i + 1, n))) / M[i][i]
    return x


def least_squares(cols, y):
    n = len(cols)
    A = [[sum(a * b for a, b in zip(cols[i], cols[j])) for j in range(n)] for i in range(n)]
    rhs = [sum(a * b for a, b in zip(cols[i], y)) for i in range(n)]
    return solve(A, rhs)


def fit_body(body, rows):
    Ts = [(jd - 2451545.0) / 36525.0 for jd, _, _, _ in rows]
    Ms = {b: [mean_anomaly(b, T) for T in Ts] for b in [body] + PERTURBERS[body]}
    resid = {c[0]: [] for c in COMPONENTS}
    for (jd, x, y, z), T in zip(rows, Ts):
        l0, b0, r0 = spherical(*kepler_ecliptic(body, T))
        l1, b1, r1 = spherical(x, y, z)
        dl = (l1 - l0 + math.pi) % (2 * math.pi) - math.pi
        resid["lon"].append(dl * COMPONENTS[0][1])
        resid["lat"].append((b1 - b0) * COMPONENTS[1][1])
        resid["r"].append((r1 - r0) * COMPONENTS[2][1])
    # Candidate arguments: (i, j, perturber); frequencies in radians per century.
    n_self = math.radians(TABLE1[body][1][3] - TABLE1[body][1][4])
    cands = []
    for q in [body] + PERTURBERS[body]:
        n_q = math.radians(TABLE1[q][1][3] - TABLE1[q][1][4])
        for i in range(0, 7):
            for j in range(-9, 10):
                if q == body and j != 0:
                    continue
                if q != body and j == 0:
                    continue
                if i == 0 and j <= 0:
                    continue
                f = i * n_self + j * n_q
                if abs(f) < 1e-9 or 2 * math.pi / abs(f) * 100 > MAX_PERIOD_YEARS:
                    continue
                cands.append((i, j, q))
    cands = list(dict.fromkeys(cands))
    trig = {}

    def columns(arg):
        if arg not in trig:
            i, j, q = arg
            ang = [i * Ms[body][k] + j * Ms[q][k] for k in range(len(Ts))]
            trig[arg] = ([math.sin(a) for a in ang], [math.cos(a) for a in ang])
        return trig[arg]

    poly = [[1.0] * len(Ts), Ts, [T * T for T in Ts]]
    result = {}
    for name, _, thr, most in COMPONENTS:
        y = resid[name]
        chosen = []
        coef = least_squares(poly, y)
        r = [yy - sum(c * col[k] for c, col in zip(coef, poly)) for k, yy in enumerate(y)]
        while len(chosen) < most:
            best, bestamp = None, 0.0
            n = len(r)
            for arg in cands:
                if arg in chosen:
                    continue
                s, c = columns(arg)
                a = 2.0 / n * sum(rv * sv for rv, sv in zip(r, s))
                b = 2.0 / n * sum(rv * cv for rv, cv in zip(r, c))
                amp = math.hypot(a, b)
                if amp > bestamp:
                    best, bestamp = arg, amp
            if best is None or bestamp < thr:
                break
            chosen.append(best)
            cols = poly + [col for arg in chosen for col in columns(arg)]
            coef = least_squares(cols, y)
            r = [yy - sum(c * col[k] for c, col in zip(coef, cols)) for k, yy in enumerate(y)]
        rms = math.sqrt(sum(v * v for v in r) / len(r))
        before = math.sqrt(sum(v * v for v in y) / len(y))
        print("  {:8s} {:4s}: {:2d} terms, rms {:9.2f} -> {:7.2f}, max {:7.2f}".format(
            NAMES[body], name, len(chosen), before, rms, max(abs(v) for v in r)), file=sys.stderr)
        result[name] = (coef[:3], [(arg, coef[3 + 2 * k], coef[4 + 2 * k]) for k, arg in enumerate(chosen)])
    return result


def flt(v):
    s = "{:.6g}".format(v)
    if "." not in s and "e" not in s:
        s += ".0"
    return s + "f"


def main():
    fits = []
    for body in range(6):
        rows = fetch(HORIZONS_ID[body])
        fits.append(fit_body(body, rows))
    out = ["// Generated by lib/sky/fit/fit_planets.py - do not edit.",
           "// Corrections to Standish's Table 1 elements, fitted to JPL Horizons (DE440) heliocentric",
           "// positions, ecliptic of J2000, 1900-2100. Per body (Mercury, Venus, EMB, Mars, Jupiter,",
           "// Saturn) and component (longitude and latitude in arcseconds, distance in micro-AU):",
           "// c0 + c1 T + c2 T^2 (T Julian centuries from J2000, TDB) + sum S sin(A) + C cos(A),",
           "// A = i M + j M_q, M the body's mean anomaly and M_q body q's, from the same elements.",
           "#pragma once",
           "struct PlanetTerm { int8_t i, j, q, component; float s, c; };",
           "struct PlanetFit { float poly[3][3]; uint16_t first, count; };"]
    terms, heads = [], []
    for body, fit in enumerate(fits):
        first = len(terms)
        polys = []
        for ci, (name, _, _, _) in enumerate(COMPONENTS):
            p, ts = fit[name]
            polys.append(p)
            for (i, j, q), s, c in ts:
                terms.append((i, j, q, ci, s, c))
        heads.append((polys, first, len(terms) - first))
    out.append("static const PlanetTerm kPlanetTerms[{}] = {{".format(len(terms)))
    for i, j, q, ci, s, c in terms:
        out.append("    {{{}, {}, {}, {}, {}, {}}},".format(i, j, q, ci, flt(s), flt(c)))
    out.append("};")
    out.append("static const PlanetFit kPlanetFit[6] = {")
    for body, (polys, first, count) in enumerate(heads):
        ps = ", ".join("{" + ", ".join(flt(v) for v in p) + "}" for p in polys)
        out.append("    {{{{{}}}, {}, {}}},  // {}".format(ps, first, count, NAMES[body]))
    out.append("};")
    with open(OUT, "w") as fh:
        fh.write("\n".join(out) + "\n")
    print("{}: {} terms".format(os.path.relpath(OUT, ROOT), len(terms)))


if __name__ == "__main__":
    main()
