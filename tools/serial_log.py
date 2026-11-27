#!/usr/bin/env python3
"""Record the Tab5's serial log to a file without resetting it (DTR/RTS left as the kernel
raises them, as tools/screenshot.py in overhead does), each line stamped with the laptop's
time. Stops after --minutes, or when the file STOP appears beside the log.
    serial_log.py PORT LOGFILE [--minutes 20] [--send '##P' --every 20]
With --send, writes that command to the Tab5 every --every seconds (a soak test)."""
import argparse, os, time, serial
ap = argparse.ArgumentParser()
ap.add_argument("port"); ap.add_argument("log"); ap.add_argument("--minutes", type=float, default=20)
ap.add_argument("--send"); ap.add_argument("--every", type=float, default=20)
a = ap.parse_args()
stop = os.path.join(os.path.dirname(os.path.abspath(a.log)), "STOP")
end = time.time() + a.minutes * 60
with serial.Serial(a.port, 115200, timeout=0.5) as p, open(a.log, "a", buffering=1) as out:
    out.write(f"--- log opened {time.strftime('%H:%M:%S')}\n")
    buf = b""
    next_send = time.time() + a.every
    while time.time() < end and not os.path.exists(stop):
        if a.send and time.time() >= next_send:
            p.write(a.send.encode())
            next_send = time.time() + a.every
        buf += p.read(4096)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            out.write(time.strftime("%H:%M:%S ") + line.decode(errors="replace").rstrip("\r") + "\n")
    out.write(f"--- log closed {time.strftime('%H:%M:%S')}\n")
