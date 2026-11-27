#!/usr/bin/env python3
"""Build Overpass's offline facts pack (lib/facts/src/facts.inc) from Wikidata.

    python3 tools/gen_facts.py VISUAL.csv [--cache DIR] [--out lib/facts/src/facts.inc]
                               [--dump FILE.json]

VISUAL.csv is CelesTrak's visual group as OMM CSV (OBJECT_NAME, OBJECT_ID = COSPAR, NORAD_CAT_ID);
it is only read for the list of objects and is not shipped. Every fact comes from Wikidata (CC0,
docs/LICENSES.md), looked up on query.wikidata.org with a handful of batched SPARQL queries whose
answers are cached in --cache (default: $TMPDIR/overpass-facts-cache), so a rerun makes no requests.
Nothing is copied from Wikipedia.

Rules (docs/DECISIONS.md, "Facts pack"):
- An object's item is the one whose COSPAR ID (P247) is the object's, else whose NORAD number (P377)
  is. A space-station module that is part of a station (ISS's Zarya, Tiangong's Tianhe) is
  described as the station; the launch fields stay the module's.
- A rocket body (a name with "R/B") is described from the payload of the same launch (same COSPAR
  launch number, the lowest-lettered piece that is not itself a rocket body): "Upper stage of the
  <vehicle> that launched <payload> on <date>". The vehicle is the payload's launch vehicle (P375),
  else STAGE_NAMES below (CelesTrak's / the US catalogue's names for the rocket, general knowledge).
  Any other object with no item of its own gets "Launched with <payload> ...".
- Cross-section area (for the size -> standard magnitude estimate, DESIGN.md 6.5) is estimated
  from the dimensions and recorded with its method and a quality flag; see area_of(). Wikidata
  has no sizes for the upper stages, so rocket bodies have none unless --stage-sizes gives a
  checked table (stage_size()); none is shipped.
- storyLine is one line composed from a single statement (named after, service entry or
  retirement, part of a programme), or empty.
Standard library only.
"""

import argparse
import csv
import hashlib
import json
import os
import re
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request

ENDPOINT = "https://query.wikidata.org/sparql"
USER_AGENT = "Overpass-facts-builder/0.1 (development)"
ENT = "http://www.wikidata.org/entity/"

# CelesTrak / US catalogue rocket names -> the vehicle, used only when the payload's item has no
# launch vehicle (P375). General knowledge (the US DoD "SL-n" designations of Soviet rockets).
STAGE_NAMES = [
    (r"^SL-3\b", "Vostok"),
    (r"^SL-4\b", "Soyuz"),
    (r"^SL-6\b", "Molniya"),
    (r"^SL-8\b", "Kosmos-3M"),
    (r"^SL-12\b", "Proton-K"),
    (r"^SL-14\b", "Tsyklon-3"),
    (r"^SL-16\b", "Zenit-2"),
    (r"^THOR AGENA D\b", "Thor-Agena D"),
    (r"^ATLAS CENTAUR\b", "Atlas-Centaur"),
    (r"^DELTA 1\b", "Delta"),
    (r"^DELTA 2\b", "Delta II"),
    (r"^TITAN 4B\b", "Titan IVB"),
    (r"^ARIANE 40\+", "Ariane 40"),
    (r"^ARIANE 40\b", "Ariane 40"),
    (r"ARIANE 42P\b", "Ariane 42P"),
    (r"^ARIANE 44L\b", "Ariane 44L"),
    (r"^ARIANE 5\b", "Ariane 5"),
    (r"^H-2A\b", "H-IIA"),
    (r"^GSLV\b", "GSLV"),
    (r"^PSLV\b", "PSLV"),
    (r"^CZ-(\w+)", r"Long March \1"),
]

# Classes too general to name what an object is.
GENERIC_KINDS = {"artificial satellite of the Earth", "artificial satellite", "satellite",
                 "spacecraft", "space probe", "artificial object"}

UNITS_M = {"Q11573": 1.0, "Q174728": 0.01, "Q174789": 0.001, "Q828224": 1000.0,
           "Q3710": 0.3048, "Q218593": 0.0254}
UNITS_KG = {"Q11570": 1.0, "Q191118": 1000.0, "Q41803": 0.001, "Q100995": 0.45359237}

PROPS = ["P31", "P137", "P17", "P495", "P176", "P619", "P375", "P448", "P1427", "P2067",
         "P2043", "P2049", "P2048", "P2386", "P729", "P730", "P582", "P576", "P621", "P138",
         "P361", "P527", "P377", "P247"]

MONTHS = ["January", "February", "March", "April", "May", "June", "July", "August",
          "September", "October", "November", "December"]


# --- Wikidata, politely ------------------------------------------------------------------------

class Wikidata:
    def __init__(self, cache):
        self.cache = cache
        os.makedirs(cache, exist_ok=True)
        self.fetched = 0

    def query(self, sparql):
        key = hashlib.sha1(sparql.encode()).hexdigest()[:16]
        path = os.path.join(self.cache, key + ".json")
        if os.path.exists(path):
            with open(path) as f:
                return json.load(f)["results"]["bindings"]
        body = urllib.parse.urlencode({"query": sparql}).encode()
        for attempt in range(4):
            if self.fetched:
                time.sleep(2)  # a few seconds between requests
            req = urllib.request.Request(ENDPOINT, data=body, headers={
                "User-Agent": USER_AGENT, "Accept": "application/sparql-results+json"})
            try:
                with urllib.request.urlopen(req, timeout=180) as r:
                    data = json.load(r)
                break
            except urllib.error.HTTPError as e:
                if e.code in (429, 503) and attempt < 3:
                    wait = int(e.headers.get("Retry-After", "30") or 30)
                    print(f"Wikidata busy ({e.code}); waiting {wait} s", file=sys.stderr)
                    time.sleep(wait)
                    continue
                raise
        self.fetched += 1
        with open(path, "w") as f:
            json.dump(data, f)
        with open(os.path.join(self.cache, key + ".rq"), "w") as f:
            f.write(sparql)
        return data["results"]["bindings"]


def qid(uri):
    return uri[len(ENT):] if uri.startswith(ENT) else None


def chunks(seq, n):
    seq = list(seq)
    for i in range(0, len(seq), n):
        yield seq[i:i + n]


def match_items(wd, prefixes, norads):
    """Items whose COSPAR ID has one of the launch prefixes, or whose NORAD number is listed."""
    pre = " ".join(f'"{p}"' for p in sorted(prefixes))
    nums = " ".join(f'"{n}" "{n:05d}"' for n in sorted(norads))
    rows = wd.query(f"""SELECT ?item ?c ?n WHERE {{
  {{ VALUES ?pre {{ {pre} }} ?item wdt:P247 ?c . FILTER(SUBSTR(STR(?c), 1, 8) = ?pre) }}
  UNION {{ VALUES ?nn {{ {nums} }} ?item wdt:P377 ?nn . }}
  OPTIONAL {{ ?item wdt:P247 ?c }}
  OPTIONAL {{ ?item wdt:P377 ?n }}
}}""")
    out = {}
    for b in rows:
        q = qid(b["item"]["value"])
        e = out.setdefault(q, {"cospar": set(), "norad": set()})
        if "c" in b:
            e["cospar"].add(b["c"]["value"].strip())
        if "n" in b:
            try:
                e["norad"].add(int(b["n"]["value"]))
            except ValueError:
                pass
    return out


def statements(wd, qids):
    """{qid: {pid: [stmt]}} with stmt = dict(value, label, amount, unit, time, prec, rank, part)."""
    out = {}
    props = " ".join("wd:" + p for p in PROPS)
    for batch in chunks(sorted(qids, key=lambda q: int(q[1:])), 120):
        items = " ".join("wd:" + q for q in batch)
        rows = wd.query(f"""SELECT ?item ?prop ?v ?vLabel ?amt ?unit ?time ?prec ?rank ?part WHERE {{
  VALUES ?item {{ {items} }}
  VALUES ?prop {{ {props} }}
  ?prop wikibase:claim ?c ; wikibase:statementProperty ?ps .
  ?item ?c ?st . ?st ?ps ?v ; wikibase:rank ?rank .
  FILTER(?rank != wikibase:DeprecatedRank)
  OPTIONAL {{ ?prop wikibase:statementValue ?psv . ?st ?psv ?vn .
    OPTIONAL {{ ?vn wikibase:quantityAmount ?amt ; wikibase:quantityUnit ?unit }}
    OPTIONAL {{ ?vn wikibase:timeValue ?time ; wikibase:timePrecision ?prec }} }}
  OPTIONAL {{ ?st pq:P518 ?part }}
  SERVICE wikibase:label {{ bd:serviceParam wikibase:language "en". }}
}}""")
        seen = set()
        for b in rows:
            q = qid(b["item"]["value"])
            pid = b["prop"]["value"].rsplit("/", 1)[1]
            g = lambda k: b[k]["value"] if k in b else None
            s = {"value": g("v"), "label": g("vLabel"), "amount": g("amt"),
                 "unit": qid(g("unit") or ""), "time": g("time"), "prec": g("prec"),
                 "preferred": (g("rank") or "").endswith("PreferredRank"),
                 "part": qid(g("part") or "")}
            if s["value"] and s["value"].startswith(ENT):
                s["qid"] = qid(s["value"])
            k = (q, pid, json.dumps(s, sort_keys=True))
            if k in seen:
                continue
            seen.add(k)
            out.setdefault(q, {}).setdefault(pid, []).append(s)
    return out


def labels(wd, qids):
    """{qid: (label, description, [English short names])}."""
    out = {}
    for batch in chunks(sorted(qids, key=lambda q: int(q[1:])), 300):
        items = " ".join("wd:" + q for q in batch)
        rows = wd.query(f"""SELECT ?item ?l ?d ?s WHERE {{
  VALUES ?item {{ {items} }}
  OPTIONAL {{ ?item rdfs:label ?l FILTER(LANG(?l) IN ("en", "mul", "en-gb", "en-us")) }}
  OPTIONAL {{ ?item schema:description ?d FILTER(LANG(?d) = "en") }}
  OPTIONAL {{ ?item wdt:P1813 ?s FILTER(LANG(?s) = "en") }}
}}""")
        rank = {"en": 0, "mul": 1, "en-gb": 2, "en-us": 3}
        best = {}
        for b in rows:
            q = qid(b["item"]["value"])
            l, d, sh = out.get(q, (None, None, []))
            if "l" in b:  # English first, then the default for all languages ("mul")
                r = rank.get(b["l"].get("xml:lang"), 9)
                if r < best.get(q, 99):
                    best[q] = r
                    l = " ".join(b["l"]["value"].split())
            d = d or (" ".join(b["d"]["value"].split()) if "d" in b else None)
            if "s" in b and b["s"]["value"] not in sh and len(b["s"]["value"]) > 1:
                sh = sh + [b["s"]["value"]]
            out[q] = (l, d, sh)
    return out


# --- Reading statements ------------------------------------------------------------------------

def is_item_label(s):
    """A label the label service made up from a bare QID (no English label)."""
    return s is None or re.fullmatch(r"Q\d+", s) is not None


def date_of(s):
    if not s or not s.get("time"):
        return None
    t = s["time"]
    m = re.match(r"^(-?\d+)-(\d\d)-(\d\d)", t)
    if not m:
        return None
    y, mo, d = m.groups()
    prec = int(s.get("prec") or 11)
    if prec >= 11:
        return f"{y}-{mo}-{d}"
    if prec == 10:
        return f"{y}-{mo}"
    if prec == 9:
        return y
    return None


def human_date(iso):
    parts = iso.split("-")
    if len(parts) == 3:
        return f"{int(parts[2])} {MONTHS[int(parts[1]) - 1]} {parts[0]}"
    if len(parts) == 2:
        return f"{MONTHS[int(parts[1]) - 1]} {parts[0]}"
    return parts[0]


def pick(stmts):
    """Preferred-rank statements if there are any, else all."""
    pref = [s for s in stmts if s["preferred"]]
    return pref or stmts


def first_date(st, pid):
    ds = [date_of(s) for s in pick(st.get(pid, []))]
    ds = sorted(d for d in ds if d)
    return ds[0] if ds else None


def quantity(st, pid, units):
    """The value in SI, from the preferred statements, unqualified ones first, else the largest."""
    vals = []
    for s in pick(st.get(pid, [])):
        if s["amount"] is None or s["unit"] not in units:
            continue
        v = float(s["amount"]) * units[s["unit"]]
        if v > 0:
            vals.append((s["part"] in (None, "Q40218"), v))  # Q40218: spacecraft (the whole)
    if not vals:
        return 0.0
    whole = [v for w, v in vals if w]
    return max(whole) if whole else max(v for _, v in vals)


class Names:
    def __init__(self, lab):
        self.lab = lab

    def label(self, q):
        l = self.lab.get(q, (None, None, []))[0]
        return None if is_item_label(l) else l

    def short(self, q, limit=24):
        """The label, or the longest English short name that fits when the label is long."""
        l, _, sh = self.lab.get(q, (None, None, []))
        if l and len(l) <= limit:
            return l
        fit = [s for s in sh if len(s) <= limit]
        if fit:
            return max(fit, key=len)
        return l

    def shortest(self, q):
        l, _, sh = self.lab.get(q, (None, None, []))
        return min(sh, key=len) if sh else l

    def values(self, st, pid, short=True, limit=24):
        """Labels of the item values, sorted; with short, long labels give way to short names,
        and in a list of several the shortest English short name is used (NASA, ESA, JAXA)."""
        qs = [s.get("qid") for s in pick(st.get(pid, [])) if s.get("qid")]
        out = []
        for q in qs:
            if not short:
                n = self.label(q)
            elif len(qs) > 1:
                n = self.shortest(q)
            else:
                n = self.short(q, limit)
            if n and not is_item_label(n) and n not in out:
                out.append(n)
        return sorted(out) if len(out) > 1 else out


# --- Area --------------------------------------------------------------------------------------

AREA_NONE, AREA_MASS, AREA_ONE_DIM, AREA_DIMS, AREA_STAGE = 0, 1, 2, 3, 4
MASS_DENSITY = 300.0  # kg/m^3, a typical bulk density for a satellite (only for AREA_MASS)


def area_of(L, W, H, D, M, cylinder):
    """(area m^2, quality, method). Side-on silhouette for a cylinder (length x diameter), the
    two largest of length/width/height for a box (an envelope: open structures such as the ISS's
    truss and wings are overestimated), a disc for a lone diameter, and for mass alone the sphere
    of a typical satellite density."""
    dims = sorted([x for x in (L, W, H) if x > 0], reverse=True)
    if cylinder or (D > 0 and len(dims) <= 1):
        long_ = L or H or (dims[0] if dims else 0)
        if long_ > 0 and D > 0:
            return long_ * D, AREA_DIMS, "length x diameter"
    if len(dims) >= 2:
        return dims[0] * dims[1], AREA_DIMS, "envelope: two largest of length, width, height"
    if D > 0 and dims:
        return dims[0] * D, AREA_DIMS, "length x diameter"
    if D > 0:
        return 3.14159265 * D * D / 4, AREA_ONE_DIM, "disc of the diameter"
    if dims:
        return dims[0] * dims[0], AREA_ONE_DIM, "square of the one dimension"
    if M > 0:
        r = (3 * M / (4 * 3.14159265 * MASS_DENSITY)) ** (1 / 3)
        return 3.14159265 * r * r, AREA_MASS, f"sphere of the mass at {MASS_DENSITY:.0f} kg/m^3"
    return 0.0, AREA_NONE, ""


# --- Building ----------------------------------------------------------------------------------

def is_rocket_body(name):
    return "R/B" in name


def launch_prefix(cospar):
    return cospar[:8]


def piece_letters(cospar):
    return cospar[8:]


def article(word):
    return "an" if word[:1].upper() in "AEIOU" else "a"


def stage_vehicle(name):
    for pat, rep in STAGE_NAMES:
        m = re.search(pat, name)
        if m:
            return m.expand(rep)
    return None


def stage_size(name, table):
    """A rocket body's size from --stage-sizes: {"<regex on the CelesTrak name>": {"length_m",
    "diameter_m", optional "mass_kg", "source"}}. None is shipped: Wikidata has no sizes for these
    upper stages, so the table is for sizes the user has checked against a citable source."""
    for pat, size in (table or {}).items():
        if re.search(pat, name):
            return size
    return None


def build(objects, wd, stage_sizes=None):
    prefixes = {launch_prefix(o["cospar"]) for o in objects}
    norads = {o["norad"] for o in objects}
    matched = match_items(wd, prefixes, norads)

    by_cospar, by_norad, by_prefix = {}, {}, {}
    for q, e in matched.items():
        for c in e["cospar"]:
            by_cospar.setdefault(c, set()).add(q)
            by_prefix.setdefault(launch_prefix(c), set()).add((piece_letters(c), q))
        for n in e["norad"]:
            by_norad.setdefault(n, set()).add(q)

    # Round 1: the objects' own items and their launch-mates (single-letter pieces only: the
    # ISS's launch number also covers hundreds of things deployed from it).
    want = set()
    for o in objects:
        own = by_cospar.get(o["cospar"], set()) | by_norad.get(o["norad"], set())
        o["own"] = sorted(own, key=lambda q: int(q[1:]))
        want |= own
        if is_rocket_body(o["name"]) or not own:
            want |= {q for letters, q in by_prefix.get(launch_prefix(o["cospar"]), set())
                     if len(letters) == 1}
    st = statements(wd, want)

    # Round 2: stations their modules belong to, and the vehicles (for the country of a stage).
    more = set()
    for q in want:
        for s in st.get(q, {}).get("P361", []):
            if s.get("qid"):
                more.add(s["qid"])
        for s in st.get(q, {}).get("P375", []):
            if s.get("qid"):
                more.add(s["qid"])
    st.update(statements(wd, more - want))

    refs = set(want) | more
    for q in list(st):
        for pid, ss in st[q].items():
            for s in ss:
                if s.get("qid"):
                    refs.add(s["qid"])
    names = Names(labels(wd, refs))

    def kind_of(q):
        ks = []
        for s in sorted(st.get(q, {}).get("P31", []), key=lambda s: int(s.get("qid", "Q0")[1:])):
            n = names.label(s.get("qid"))
            if n and n not in GENERIC_KINDS and n not in ks:
                ks.append(n)
        return ks[0] if ks else ""

    def whole_of(q):
        """The station a module belongs to, if it is a space station module."""
        s0 = st.get(q, {})
        if not any(s.get("qid") == "Q18812508" for s in s0.get("P31", [])):
            return None
        for s in s0.get("P361", []):
            w = s.get("qid")
            if w and any(p.get("qid") == q for p in st.get(w, {}).get("P527", [])) and \
               any(p.get("qid") in ("Q12832168", "Q25956") for p in st.get(w, {}).get("P31", [])):
                return w
        return None

    def is_rb_item(q):
        k = kind_of(q).lower()
        lab = (names.label(q) or "").lower()
        return "rocket stage" in k or "upper stage" in k or "rocket body" in lab

    def payload_for(o):
        mates = sorted((letters, q) for letters, q in by_prefix.get(launch_prefix(o["cospar"]), set())
                       if len(letters) == 1 and letters != piece_letters(o["cospar"])
                       and q not in o["own"] and not is_rb_item(q))
        mates = [m for m in mates if names.label(m[1])]
        return mates[0][1] if mates else None

    out = []
    for o in objects:
        f = {"norad": o["norad"], "qid": 0, "name": "", "kind": "", "description": "",
             "operator": "", "country": "", "manufacturer": "", "launchDate": "",
             "launchVehicle": "", "launchSite": "", "endDate": "", "massKg": 0.0,
             "lengthM": 0.0, "widthM": 0.0, "heightM": 0.0, "diameterM": 0.0,
             "areaM2": 0.0, "areaQuality": 0, "areaMethod": "", "storyLine": "", "source": "",
             "celestrak": o["name"], "cospar": o["cospar"], "rule": ""}
        rb = is_rocket_body(o["name"])
        own = list(o["own"])
        # Several items for one object: the station rather than its module (ISS / Zarya).
        main = None
        if own and not rb:
            wholes = [q for q in own if any(whole_of(m) == q for m in own)]
            main = wholes[0] if wholes else own[0]
        if main:
            module = None
            w = whole_of(main)
            if w:
                module, main = main, w
            elif len(own) > 1:
                module = next((m for m in own if whole_of(m) == main), None)
            s = st.get(main, {})
            sm = st.get(module, {}) if module else {}
            launch = lambda pid: (names.values(sm, pid) if module else []) or names.values(s, pid)
            f["qid"] = int(main[1:])
            f["name"] = names.label(main) or ""
            f["kind"] = kind_of(main)
            f["description"] = names.lab.get(main, (None, None, []))[1] or ""
            f["operator"] = " / ".join(names.values(s, "P137")[:5])
            f["country"] = " / ".join((names.values(s, "P17") or names.values(s, "P495"))[:3])
            f["manufacturer"] = " / ".join(names.values(s, "P176")[:3])
            f["launchDate"] = (first_date(sm, "P619") if module else None) or first_date(s, "P619") or ""
            f["launchVehicle"] = " / ".join(launch("P375")[:2])
            f["launchSite"] = ((names.values(sm, "P448", limit=40) or names.values(sm, "P1427", limit=40))
                               if module else []) or names.values(s, "P448", limit=40) or \
                names.values(s, "P1427", limit=40)
            f["launchSite"] = f["launchSite"][0] if f["launchSite"] else ""
            end = first_date(s, "P730") or first_date(s, "P582") or first_date(s, "P576")
            f["endDate"] = end or ""
            f["massKg"] = quantity(s, "P2067", UNITS_KG)
            f["lengthM"] = quantity(s, "P2043", UNITS_M)
            f["widthM"] = quantity(s, "P2049", UNITS_M)
            f["heightM"] = quantity(s, "P2048", UNITS_M)
            f["diameterM"] = quantity(s, "P2386", UNITS_M)
            f["source"] = "Wikidata " + main + (f" (tracked module {module})" if module else "")
            f["rule"] = "own item" + (" via module" if module else "")
            f["storyLine"] = story(f, s, names, module and names.label(module))
        else:
            pay = payload_for(o)
            vehicle, vq = None, None
            if pay:
                ps = st.get(pay, {})
                vs = names.values(ps, "P375", short=False)
                vehicle = vs[0] if vs else None
                vq = next((x.get("qid") for x in pick(ps.get("P375", []))), None)
            if not vehicle and rb:
                vehicle = stage_vehicle(o["name"])
                vq = None
            if rb:
                f["kind"] = "rocket body"
                f["name"] = f"{vehicle} rocket body" if vehicle else ""
            if pay:
                ps = st.get(pay, {})
                pname = names.label(pay)
                date = first_date(ps, "P619")
                f["launchDate"] = date or ""
                f["launchVehicle"] = vehicle or ""
                site = names.values(ps, "P448", limit=40) or names.values(ps, "P1427", limit=40)
                f["launchSite"] = site[0] if site else ""
                # No country: the vehicle's country of origin (Zenit-2: Soviet Union) is not
                # the launching state of a 2004 launch, and the payload's may not be either.
                on = f" on {human_date(date)}" if date else ""
                if rb:
                    if vehicle:
                        f["description"] = f"Upper stage of the {vehicle} that launched {pname}{on}"
                    else:
                        f["description"] = f"Upper stage of the rocket that launched {pname}{on}"
                    f["rule"] = "rocket body from payload"
                else:
                    by = f" by {article(vehicle)} {vehicle}" if vehicle else ""
                    f["description"] = f"Launched with {pname}{on}{by}"
                    f["rule"] = "launch-mate"
                f["source"] = f"Wikidata {pay} (payload of the same launch)"
            elif rb and vehicle:
                f["description"] = f"Upper stage of {article(vehicle)} {vehicle} rocket"
                f["launchVehicle"] = vehicle
                f["rule"] = "rocket body from name"
                f["source"] = "stage-name table"
            if rb and pay and not vq:
                f["source"] += "; vehicle from the stage-name table"
        a, qual, method = area_of(f["lengthM"], f["widthM"], f["heightM"], f["diameterM"],
                                  f["massKg"], "rocket" in f["kind"])
        size = stage_size(o["name"], stage_sizes) if rb and not qual else None
        if size:
            f["lengthM"], f["diameterM"] = size["length_m"], size["diameter_m"]
            f["massKg"] = size.get("mass_kg", 0.0)
            a, qual = f["lengthM"] * f["diameterM"], AREA_STAGE
            method = "length x diameter, stage size table"
            f["source"] += "; size: " + size["source"]
        f["areaM2"], f["areaQuality"], f["areaMethod"] = a, qual, method
        out.append(f)
    return out


def story(f, s, names, module_label):
    """One line from one statement, or empty."""
    named = names.values(s, "P138", short=False)
    if named:
        return "Named after " + " and ".join(named[:2])
    retired = first_date(s, "P730") or first_date(s, "P582") or first_date(s, "P576")
    if retired and retired <= time.strftime("%Y-%m-%d"):
        return "Out of service since " + human_date(retired)
    entry = first_date(s, "P729")
    if entry:
        return "Entered service on " + human_date(entry)
    if module_label:
        return f"Tracked by its {module_label} module"
    for p in names.values(s, "P361", short=False):
        if re.search(r"program|programme|series|constellation|mission", p, re.I):
            return "Part of the " + p
    return ""


# --- Output ------------------------------------------------------------------------------------

STR_FIELDS = ["name", "kind", "description", "operator", "country", "manufacturer",
              "launchDate", "launchVehicle", "launchSite", "endDate", "areaMethod",
              "storyLine", "source"]


def c_escape(s):
    out = []
    for ch in s:
        o = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif 32 <= o < 127:
            out.append(ch)
        else:
            out.append("".join(f"\\{b:03o}" for b in ch.encode("utf-8")))
    return "".join(out)


def c_float(v):
    t = f"{v:.6g}"
    return (t if ("." in t or "e" in t) else t + ".0") + "f"


def write_inc(facts, path):
    pool, offs = [], {}
    size = 0

    def intern(s):
        nonlocal size
        if s not in offs:
            offs[s] = size
            pool.append(s)
            size += len(s.encode("utf-8")) + 1
        return offs[s]

    intern("")
    rows = []
    for f in sorted(facts, key=lambda f: f["norad"]):
        rows.append((f, {k: intern(f[k]) for k in STR_FIELDS}))
    lines = [
        "// Generated by tools/gen_facts.py from Wikidata (CC0). Do not edit.",
        "// One row per object of CelesTrak's visual group, sorted by NORAD number.",
        f"// {len(rows)} objects, {size} bytes of strings.",
        "",
        "static const char kPool[] =",
    ]
    for s in pool:
        lines.append(f'    "{c_escape(s)}\\0"')
    lines[-1] += ";"
    lines.append("")
    lines.append("#define S(o) (kPool + (o))")
    lines.append("static const Facts kFacts[] = {")
    for f, o in rows:
        strs = ", ".join(f"S({o[k]})" for k in STR_FIELDS)
        nums = ", ".join(c_float(f[k]) for k in ("massKg", "lengthM", "widthM", "heightM",
                                                     "diameterM", "areaM2"))
        lines.append(f"    {{{f['norad']}u, {f['qid']}u, {strs}, {nums}, {f['areaQuality']}}},")
    lines.append("};")
    lines.append("#undef S")
    lines.append(f"static const unsigned kFactsCount = {len(rows)};")
    lines.append(f"static const unsigned kPoolBytes = {size};")
    with open(path, "w") as fp:
        fp.write("\n".join(lines) + "\n")
    return size, len(rows)


def read_objects(path):
    objs = []
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            objs.append({"name": r["OBJECT_NAME"].strip(), "cospar": r["OBJECT_ID"].strip(),
                         "norad": int(r["NORAD_CAT_ID"])})
    return objs


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("csv")
    ap.add_argument("--cache", default=os.path.join(tempfile.gettempdir(), "overpass-facts-cache"))
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "lib", "facts",
                                                  "src", "facts.inc"))
    ap.add_argument("--dump", help="also write the facts as JSON, for review")
    ap.add_argument("--stage-sizes", help="JSON of checked rocket-stage sizes (see stage_size)")
    a = ap.parse_args()
    objs = read_objects(a.csv)
    wd = Wikidata(a.cache)
    sizes = None
    if a.stage_sizes:
        with open(a.stage_sizes) as f:
            sizes = json.load(f)
    facts = build(objs, wd, sizes)
    size, n = write_inc(facts, a.out)
    if a.dump:
        with open(a.dump, "w") as f:
            json.dump(facts, f, indent=1, ensure_ascii=False)
    own = sum(1 for f in facts if f["qid"])
    rbs = [f for f in facts if is_rocket_body(f["celestrak"])]
    rbstory = sum(1 for f in rbs if f["description"].startswith("Upper stage of the"))
    area = sum(1 for f in facts if f["areaQuality"])
    print(f"{n} objects: {own} with their own Wikidata item; {len(rbs)} rocket bodies, "
          f"{rbstory} with a launch story; {area} with an area "
          f"({sum(1 for f in facts if f['areaQuality'] == AREA_DIMS)} from dimensions); "
          f"{size} bytes of strings; {wd.fetched} Wikidata requests", file=sys.stderr)


if __name__ == "__main__":
    main()
