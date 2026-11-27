"""Compare tools/predict's passes with Skyfield's for the same elements and observer.
   python check_skyfield.py OMM.csv LAT LON ALT_M START_UNIX HOURS PREDICT_CSV [--norad N]
Reports, for each pass both find, the differences in rise, highest and set times (s) and in
highest elevation (deg), and the visible segment's start and end (s)."""
import csv, sys, datetime as dt
from skyfield.api import load, wgs84, EarthSatellite

omm, lat, lon, alt, start, hours, ours = sys.argv[1:8]
only = int(sys.argv[sys.argv.index("--norad") + 1]) if "--norad" in sys.argv else None
ts = load.timescale()
eph = load("de421.bsp")
here = wgs84.latlon(float(lat), float(lon), elevation_m=float(alt))
t0 = ts.from_datetime(dt.datetime.fromtimestamp(float(start), dt.timezone.utc))
t1 = ts.tt_jd(t0.tt + float(hours) / 24)

def parse(s):
    return dt.datetime.strptime(s, "%Y-%m-%d %H:%M:%S").replace(tzinfo=dt.timezone.utc)

mine = {}
for r in csv.DictReader(open(ours)):
    mine.setdefault(int(r["norad"]), []).append(r)

worst = dict(rise=0, max=0, set=0, el=0, vstart=0, vend=0)
n = matched = missing = extra = 0
vis_agree = vis_total = 0
for row in csv.DictReader(open(omm)):
    sat = EarthSatellite.from_omm(ts, row)
    norad = int(row["NORAD_CAT_ID"])
    if only and norad != only:
        continue
    t, ev = sat.find_events(here, t0, t1, altitude_degrees=0.0)
    passes, cur = [], {}
    for ti, e in zip(t, ev):
        if e == 0: cur = {"rise": ti}
        elif e == 1 and "rise" in cur: cur["max"] = ti
        elif e == 2 and "rise" in cur: cur["set"] = ti; passes.append(cur); cur = {}
    theirs = mine.get(norad, [])
    for p in passes:
        n += 1
        rise = p["rise"].utc_datetime()
        cand = [r for r in theirs if abs((parse(r["aos"]) - rise).total_seconds()) < 120]
        if not cand:
            missing += 1
            mx = p.get("max")
            el_max = (sat - here).at(mx).altaz()[0].degrees if mx is not None else float("nan")
            print(f"  missed by predict: {row['OBJECT_NAME']} rise {rise:%Y-%m-%d %H:%M:%S} set {p['set'].utc_datetime():%H:%M:%S} max el {el_max:.2f}")
            continue
        r = cand[0]; matched += 1
        d = lambda a, b: abs((parse(a) - b.utc_datetime()).total_seconds())
        worst["rise"] = max(worst["rise"], d(r["aos"], p["rise"]))
        worst["set"] = max(worst["set"], d(r["los"], p["set"]))
        if "max" in p:
            worst["max"] = max(worst["max"], d(r["max"], p["max"]))
            alt_deg = (sat - here).at(p["max"]).altaz()[0].degrees
            worst["el"] = max(worst["el"], abs(alt_deg - float(r["max_el"])))
        # Visibility by Skyfield: sunlit, sun <= -6, satellite >= 10 deg, sampled each second.
        ts_ = ts.linspace(p["rise"], p["set"], int((p["set"] - p["rise"]) * 86400) + 1)
        lit = sat.at(ts_).is_sunlit(eph)
        sun_alt = (eph["earth"] + here).at(ts_).observe(eph["sun"]).apparent().altaz()[0].degrees
        el = (sat - here).at(ts_).altaz()[0].degrees
        ok = lit & (sun_alt <= -6) & (el >= 10)
        vis = bool(ok.any())
        vis_total += 1
        vis_agree += vis == (r["visible"] == "1")
        if vis != (r["visible"] == "1"):
            i = int(abs(el).argmin()) if False else int(el.argmax())
            print(f"  visibility differs: {row['OBJECT_NAME']} rise {rise:%Y-%m-%d %H:%M:%S}, Skyfield {vis}, predict {r['visible']}; "
                  f"max el {el.max():.2f}, sun at max {sun_alt[i]:.2f}, sunlit seconds {int(lit.sum())}, ok seconds {int(ok.sum())}")
        if vis and r["visible"] == "1":
            idx = ok.nonzero()[0]
            vs, ve = ts_[idx[0]].utc_datetime(), ts_[idx[-1]].utc_datetime()
            worst["vstart"] = max(worst["vstart"], abs((parse(r["vis_start"]) - vs).total_seconds()))
            worst["vend"] = max(worst["vend"], abs((parse(r["vis_end"]) - ve).total_seconds()))
    if len(theirs) > len(passes):
        rises = [p["rise"].utc_datetime() for p in passes]
        for r in theirs:
            if not any(abs((parse(r["aos"]) - x).total_seconds()) < 120 for x in rises):
                print(f"  only predict: {row['OBJECT_NAME']} rise {r['aos']} set {r['los']} max {r['max_el']}")
    extra += max(0, len(theirs) - len(passes))
print(f"Skyfield passes {n}, matched {matched}, missed by predict {missing}, extra in predict {extra}")
print(f"visible/not agree {vis_agree} of {vis_total}")
print("worst differences: " + ", ".join(f"{k} {v:.2f}" for k, v in worst.items()))
