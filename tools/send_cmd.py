#!/usr/bin/env python3
"""Send one ## command to the Tab5 and print what it logs for a while, without resetting it.
    send_cmd.py PORT CMD [--seconds 15]"""
import argparse, time, serial
ap = argparse.ArgumentParser(); ap.add_argument("port"); ap.add_argument("cmd"); ap.add_argument("--seconds", type=float, default=15)
a = ap.parse_args()
with serial.Serial(a.port, 115200, timeout=0.3) as p:
    p.reset_input_buffer(); p.write(a.cmd.encode())
    end = time.time() + a.seconds; buf = b""
    while time.time() < end:
        buf += p.read(4096)
print(buf.decode(errors="replace"))
