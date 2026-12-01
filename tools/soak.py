#!/usr/bin/env python3
"""A soak test of Overpass on the Tab5: drives it round its screens with the ## dev commands for
hours, logs everything (stamped with the laptop's time), and writes a summary at the end - or of an
existing log with --summary. Never resets the Tab5 (DTR/RTS left as the kernel raises them, as
tools/serial_log.py). Needs a development build (the ## commands); a release build only logs.

    soak.py PORT OUTDIR [--hours 6] [--quiet]     drive and log, then summarise
    soak.py --summary LOG                         summarise a log already made

The round (about 25 minutes): the next place of the walk round the world (##W: the location
set as the Location screen sets it - the light map's Bortle class, the passes again - see WALK),
home, the satellite's view (live), from outside at 60x, the sky
domes of the next naked-eye pass, the next that vanishes and the next that comes out of the
shadow, the ISS's details, Settings, the credits, home again; a prediction rerun every third round.
--quiet leaves the Tab5 on its home screen instead (an idle soak). Stop early: touch OUTDIR/STOP.
At the end (not --quiet) ##w puts the location back where the walk began.

What the summary counts: restarts (and why, from the boot line), panics and watchdog resets, the
[health] lines' least-ever memory and smallest stack margins (and whether the least-ever internal
heap keeps falling: a leak), the walk's places (each one's Bortle class as the map has it, its
zone's name and its clock's offset from UTC, and the prediction after it run with that class), the
globe's and the dome's frame times by mode, the cloud fetches
(answered, broken off, failed), the WiFi watchdog's episodes and steps, and the prediction runs.
"""
import argparse
import os
import re
import statistics
import sys
import time

ROUND = [  # (command, seconds on it)
    ("##W", 5),
    ("##H", 120),
    ("##V", 60),
    ("##Q", 240),  # a whole cloud fetch with the PSRAM squeezed (1 Dec 2026), the view still up
    ("##O", 300),
    ("##D", 180),
    ("##E", 120),
    ("##F", 120),
    ("##I", 60),
    ("##T", 45),
    ("##C", 30),
    ("##C", 30),
    ("##H", 60),
]


# The walk (src/main.cpp devWalk, in that order): each place's class from the light map
# (lib/lightmap, as test/test_lightmap's tables give it) and its zone's names with their offsets
# from UTC in minutes.
WALK = {
    "Galloway Forest": (3, {"GMT": 0, "BST": 60}),
    "New York": (9, {"EST": -300, "EDT": -240}),
    "Mumbai": (8, {"IST": 330}),
    "Auckland": (8, {"NZDT": 780, "NZST": 720}),
    "NamibRand": (1, {"CAT": 120}),
}
WALK_RE = re.compile(r"\[walk\] (\d+)/(\d+) (home: )?(.+?) near (-?[\d.]+), (-?[\d.]+): Bortle (\d) \((map|hand)\), "
                     r"utc (\d\d):(\d\d), clock (\d\d):(\d\d) (\S+), zone (\d+)")


def check_walk(lines, say):
    """The walk's steps against WALK, and the prediction after each run with its class."""
    steps = [(i, m) for i, l in enumerate(lines) for m in [WALK_RE.search(l)] if m]
    if not steps:
        return
    bad = []
    for n, (i, m) in enumerate(steps):
        home, label, bortle, src = m.group(3), m.group(4), int(m.group(7)), m.group(8)
        utc = int(m.group(9)) * 60 + int(m.group(10))
        local = int(m.group(11)) * 60 + int(m.group(12))
        name = m.group(13)
        if not home:
            want, zones = WALK.get(label, (None, {}))
            if want is None:
                bad.append(f"{label}: not a place of WALK")
                continue
            if bortle != want or src != "map":
                bad.append(f"{label}: Bortle {bortle} ({src}), the map's is {want}")
            if name not in zones:
                bad.append(f"{label}: zone {name}, wanted one of {', '.join(zones)}")
            elif (local - utc) % 1440 != zones[name] % 1440:
                bad.append(f"{label}: clock {m.group(11)}:{m.group(12)} {name} at {m.group(9)}:{m.group(10)} UTC")
        # The last prediction before the next step - the table that stands - run with this class.
        # (Not the first: a run the round's ##P started a second before the step finishes after
        # it with the old place's class, and the move's own run replaces it 2-3 s later.)
        end = steps[n + 1][0] if n + 1 < len(steps) else len(lines)
        pred = next((p for p in reversed(lines[i + 1:end]) if "[predict]" in p and "Bortle" in p), None)
        if pred is None:
            if n + 1 < len(steps):
                bad.append(f"{label}: no prediction before the next step")
        else:
            pm = re.search(r"\(Bortle (\d)\)", pred)
            if pm and int(pm.group(1)) != bortle:
                bad.append(f"{label}: the prediction after it used Bortle {pm.group(1)}, not {bortle}")
    homes = sum(1 for _, m in steps if m.group(3))
    say(f"\nWalk: {len(steps)} steps ({homes} home), {len(bad)} wrong")
    for b in bad[:20]:
        say("  ** " + b)
    last = steps[-1][1]
    if not last.group(3):
        say(f"  ** the walk ended away from home, at {last.group(4)}: send ##w (or set the location again)")


def drive(port, outdir, hours, quiet):
    import serial

    os.makedirs(outdir, exist_ok=True)
    log = os.path.join(outdir, "soak.log")
    stop = os.path.join(outdir, "STOP")
    end = time.time() + hours * 3600
    with serial.Serial(port, 115200, timeout=0.5) as p, open(log, "a", buffering=1) as out:
        out.write(f"--- soak opened {time.strftime('%Y-%m-%d %H:%M:%S')} for {hours} h{' (quiet)' if quiet else ''}\n")
        buf = b""
        step, rounds = 0, 0
        next_at = time.time()
        if quiet:
            p.write(b"##H")
        while time.time() < end and not os.path.exists(stop):
            if not quiet and time.time() >= next_at:
                cmd, dwell = ROUND[step]
                if step == 0 and rounds % 3 == 2:
                    p.write(b"##P")
                    out.write(time.strftime("%H:%M:%S ") + "--- sent ##P\n")
                    time.sleep(1)
                p.write(cmd.encode())
                out.write(time.strftime("%H:%M:%S ") + f"--- sent {cmd}\n")
                next_at = time.time() + dwell
                step = (step + 1) % len(ROUND)
                if step == 0:
                    rounds += 1
            try:
                buf += p.read(4096)
            except serial.SerialException as e:  # the Tab5 restarting: the port goes and comes back
                out.write(time.strftime("%H:%M:%S ") + f"--- port lost ({e}); reopening\n")
                time.sleep(3)
                for _ in range(60):
                    try:
                        p.close()
                        p.open()
                        break
                    except serial.SerialException:
                        time.sleep(2)
                continue
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                out.write(time.strftime("%H:%M:%S ") + line.decode(errors="replace").rstrip("\r") + "\n")
        if not quiet:  # the location back where the walk began
            p.write(b"##w")
            out.write(time.strftime("%H:%M:%S ") + "--- sent ##w\n")
            stop_at = time.time() + 8
            while time.time() < stop_at:
                try:
                    buf += p.read(4096)
                except serial.SerialException:
                    break
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    out.write(time.strftime("%H:%M:%S ") + line.decode(errors="replace").rstrip("\r") + "\n")
        out.write(f"--- soak closed {time.strftime('%Y-%m-%d %H:%M:%S')}\n")
    return log


def summarise(log):
    lines = open(log, errors="replace").read().splitlines()
    out = []
    say = out.append
    first = next((l[:8] for l in lines if re.match(r"\d\d:\d\d:\d\d ", l)), "?")
    last = next((l[:8] for l in reversed(lines) if re.match(r"\d\d:\d\d:\d\d ", l)), "?")
    say(f"Soak log {log}: {first} to {last}, {len(lines)} lines")

    boots = [l for l in lines if "[boot] Overpass" in l]
    why = [l for l in lines if "[boot] started by" in l]
    resets = [l for l in lines if re.search(r"rst:0x[0-9a-f]+", l)]
    panics = [l for l in lines if re.search(r"Guru Meditation|abort\(\)|Backtrace|panic|task_wdt|Task watchdog", l)]
    say(f"\nRestarts: {len(boots)} boot lines, {len(resets)} reset lines, {len(panics)} panic/watchdog lines")
    for l in (resets + why + panics)[:20]:
        say("  " + l[:200])

    health = [l for l in lines if "[health]" in l]
    if health:
        def nums(key, l):
            m = re.search(key, l)
            return int(m.group(1)) if m else None
        least_int = [nums(r"internal \d+ free \(least (\d+)", l) for l in health]
        least_ps = [nums(r"PSRAM \d+ KB free \(least (\d+)", l) for l in health]
        stacks = {}
        for name in ("loop", "globe", "net", "predict"):
            v = [nums(name + r" (-?\d+)", l) for l in health]
            v = [x for x in v if x is not None and x >= 0]
            if v:
                stacks[name] = min(v)
        say(f"\nHealth: {len(health)} lines")
        li = [x for x in least_int if x is not None]
        lp = [x for x in least_ps if x is not None]
        if li:
            say(f"  internal heap least ever: {li[0]} first, {li[-1]} last, lowest {min(li)}")
            if len(li) >= 6 and li[-1] < li[len(li) // 2] < li[0]:
                say("  ** the least-ever internal heap is still falling late in the run: look for a leak")
        if lp:
            say(f"  PSRAM least ever: {lp[0]} KB first, {lp[-1]} KB last, lowest {min(lp)} KB")
        say("  smallest stack margins (bytes): " + ", ".join(f"{k} {v}" for k, v in stacks.items()))
        for k, v in stacks.items():
            if v < 1024:
                say(f"  ** {k}'s stack came within {v} bytes of its end")
        say("  last: " + health[-1][9:200])

    check_walk(lines, say)

    frames = {}
    for l in lines:
        m = re.search(r"\[globe\] (paged )?(satellite|chase) (full|quick).*?average (\d+) us", l)
        if m:
            frames.setdefault(f"globe {m.group(2)} {m.group(3)}", []).append(int(m.group(4)))
        m = re.search(r"\[dome\] 50-frame means:.*frame (\d+) us", l)
        if m:
            frames.setdefault("dome", []).append(int(m.group(1)))
    if frames:
        say("\nFrame times (us; each a window's average): median, worst window, windows")
        for k, v in sorted(frames.items()):
            say(f"  {k}: {int(statistics.median(v))}, {max(v)}, {len(v)}")

    got = [l for l in lines if re.search(r"\[clouds\] .*: \d+ bytes in \d+ ms", l)]
    broke = [l for l in lines if "[clouds]" in l and "broke off" in l]
    failed = [l for l in lines if "[clouds]" in l and re.search(r"HTTP \d+|no answer|isn't a PNG|too big|no room|failed", l)]
    say(f"\nClouds: {len(got)} downloads, {len(broke)} broken off, {len(failed)} other failures")
    for l in (broke + failed)[:10]:
        say("  " + l[:200])

    episodes = [l for l in lines if "[wifi] watchdog:" in l]
    steps = [l for l in episodes if "step " in l and " - " in l]
    restarts = [l for l in episodes if "restarting the Tab5" in l]
    say(f"\nWiFi watchdog: {len(episodes)} lines, {len(steps)} steps, {len(restarts)} restarts")
    for l in episodes[:15]:
        say("  " + l[:200])

    pred = [l for l in lines if "[predict]" in l]
    ms = [int(m.group(1)) for l in pred for m in [re.search(r"in (\d+) ms", l)] if m]
    if ms:
        say(f"\nPredictions: {len(ms)} runs, {min(ms)}-{max(ms)} ms")
    sent = [l for l in lines if "--- sent" in l]
    say(f"Commands sent: {len(sent)}")
    text = "\n".join(out)
    print(text)
    with open(os.path.splitext(log)[0] + "_summary.txt", "w") as f:
        f.write(text + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port", nargs="?")
    ap.add_argument("outdir", nargs="?")
    ap.add_argument("--hours", type=float, default=6)
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--summary")
    a = ap.parse_args()
    if a.summary:
        summarise(a.summary)
        return
    if not a.port or not a.outdir:
        sys.exit("soak.py PORT OUTDIR [--hours H] [--quiet]   or   soak.py --summary LOG")
    summarise(drive(a.port, a.outdir, a.hours, a.quiet))


if __name__ == "__main__":
    main()
