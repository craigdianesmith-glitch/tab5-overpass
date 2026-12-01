#!/usr/bin/env python3
"""A screenshot of the Tab5's screen as a PNG, by ##S (src/main.cpp; development and release
builds alike, refused while a WiFi password is shown).

    PY=~/.platformio/penv/bin/python   # pyserial and Pillow
    $PY -I tools/screenshot.py PORT OUT.png [--wait 0]

The Tab5 answers "SCREENSHOT 1280 720", then the canvas's raw RGB565 (big-endian, as M5GFX keeps
it), then "SCREENSHOT END" (lib/overhead_shared screen.cpp dumpToSerial). --wait: seconds to wait
before asking, for a Tab5 that restarts as the port opens.
"""
import argparse
import re
import sys
import time

import serial
from PIL import Image

ap = argparse.ArgumentParser()
ap.add_argument("port")
ap.add_argument("out")
ap.add_argument("--wait", type=float, default=0)
a = ap.parse_args()

with serial.Serial(a.port, 115200, timeout=0.5) as p:
    end = time.time() + a.wait
    while time.time() < end:
        p.read(4096)
    p.reset_input_buffer()
    p.write(b"##S")
    buf, start = b"", time.time()
    m = None
    while time.time() - start < 30:
        buf += p.read(65536)
        m = re.search(rb"\nSCREENSHOT (\d+) (\d+)\n", buf)
        if m:
            break
        if b"[screenshot] refused" in buf:
            sys.exit("refused: a WiFi password is on the screen")
    if not m:
        sys.exit("no screenshot header in 30 s")
    w, h = int(m.group(1)), int(m.group(2))
    need = w * h * 2
    data = buf[m.end():]
    start = time.time()
    while len(data) < need and time.time() - start < 60:
        data += p.read(need - len(data))
    if len(data) < need:
        sys.exit("cut short: {} of {} bytes".format(len(data), need))

px = data[:need]
img = Image.frombytes("RGB", (w, h), bytes(
    b for i in range(0, need, 2)
    for v in [px[i] << 8 | px[i + 1]]
    for b in ((v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31)))
img.save(a.out)
print("wrote", a.out, w, "x", h)
