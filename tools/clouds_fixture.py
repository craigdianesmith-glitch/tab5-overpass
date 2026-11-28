#!/usr/bin/env python3
"""test/test_clouds's fixtures (docs/CLOUDS.md 9): what lib/clouds' C++ is checked against.

    PY=VENV/bin/python   # numpy and Pillow, as clouds_fetch.py
    $PY -I tools/clouds_fixture.py --frame FRAME_1024x512.png --elev OUT/cloud_elev.bin [--out test/test_clouds/fixture]

Writes into --out:
- png_<type>.png: small synthetic PNGs (64 x 32), one for each colour type the decoder takes
  (grey, RGB, palette, grey + alpha, RGBA), every row's filter cycling through all five, the zlib
  stream stored, fixed-Huffman or dynamic and split over IDAT chunks of different sizes. Their
  pixels follow a formula the test repeats (synth() below and in test_main.cpp).
- ref.bin.z: the reference for FRAME (a real NOAA GMGSI frame asked for at 1024 x 512, about
  220 KB; copied beside it as frame.png): FRAME's pixels doubled to 2048 x 1024 (np.repeat, as the
  test does), then clouds_fetch.py's opacity() and build_level() as its main() runs them. zlib of:
    "OVPR", u32 the decoded frame's CRC-32 (Pillow's grey), u32 land pixels (equirect_land),
    the cloudiness round(255 a) every 8th pixel each way (256 x 128),
    level 0 every 4th texel each way (6 x 129 x 129), level 0's 64 x 64 texels from row and
    column 225 of each face (6 x 64 x 64), all of level 1 (6 x 130 x 130).
"""

import argparse
import os
import shutil
import struct
import sys
import zlib

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import clouds_fetch as cf  # noqa: E402

SW, SH = 64, 32


def synth(x, y, c):
    return (x * (3 + c) + y * (5 + 2 * c) + ((x ^ y) & 15) * 9) & 255


def alpha(x, y):
    return 0 if (x + y) % 7 == 0 else 200


def chunk(t, data):
    return struct.pack(">I", len(data)) + t + data + struct.pack(">I", zlib.crc32(t + data) & 0xffffffff)


def filt(raw, prev, bpp, ftype):
    out = bytearray(len(raw))
    for i in range(len(raw)):
        a = raw[i - bpp] if i >= bpp else 0
        b = prev[i]
        c = prev[i - bpp] if i >= bpp else 0
        if ftype == 0:
            p = 0
        elif ftype == 1:
            p = a
        elif ftype == 2:
            p = b
        elif ftype == 3:
            p = (a + b) >> 1
        else:
            pp = a + b - c
            pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - c)
            p = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
        out[i] = (raw[i] - p) & 255
    return bytes(out)


def write_png(path, ctype, compress, idat_size):
    ch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    rows, prev = [], bytes(SW * ch)
    for y in range(SH):
        raw = bytearray()
        for x in range(SW):
            if ctype in (0, 3):
                raw.append(synth(x, y, 0))
            elif ctype == 2:
                raw += bytes(synth(x, y, c) for c in range(3))
            elif ctype == 4:
                raw += bytes((synth(x, y, 0), alpha(x, y)))
            else:
                raw += bytes(synth(x, y, c) for c in range(3)) + bytes((alpha(x, y),))
        ft = y % 5
        rows.append(bytes((ft,)) + filt(bytes(raw), prev, ch, ft))
        prev = bytes(raw)
    data = b"".join(rows)
    z = compress(data)
    body = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", SW, SH, 8, ctype, 0, 0, 0))
    if ctype == 3:
        body += chunk(b"PLTE", bytes(v for i in range(256) for v in (i, (i * 3) & 255, 255 - i)))
    body += chunk(b"tEXt", b"Comment\x00a chunk the decoder skips")
    for i in range(0, len(z), idat_size):
        body += chunk(b"IDAT", z[i:i + idat_size])
    body += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(body)


def fixed(data):
    c = zlib.compressobj(9, zlib.DEFLATED, 15, 9, zlib.Z_FIXED)
    return c.compress(data) + c.flush()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--frame", required=True, help="a NOAA GMGSI frame at 1024 x 512 (WIDTH=1024&HEIGHT=512)")
    ap.add_argument("--elev", required=True, help="clouds_fetch.py --etopo's cloud_elev.bin")
    ap.add_argument("--out", default=os.path.join(HERE, "..", "test", "test_clouds", "fixture"))
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)

    write_png(os.path.join(args.out, "png_grey.png"), 0, lambda d: zlib.compress(d, 9), 1 << 20)
    write_png(os.path.join(args.out, "png_rgb.png"), 2, fixed, 1000)
    write_png(os.path.join(args.out, "png_palette.png"), 3, lambda d: zlib.compress(d, 0), 700)
    write_png(os.path.join(args.out, "png_grey_alpha.png"), 4, lambda d: zlib.compress(d, 1), 97)
    write_png(os.path.join(args.out, "png_rgba.png"), 6, lambda d: zlib.compress(d, 6), 1 << 20)
    # The test's expected grey (the formula, Pillow's luma, alpha 0 -> 255) must be Pillow's.
    for name, ctype in (("grey", 0), ("rgb", 2), ("palette", 3), ("grey_alpha", 4), ("rgba", 6)):
        got = cf.load_grey(os.path.join(args.out, "png_{}.png".format(name)))
        want = np.zeros((SH, SW), np.float32)
        for y in range(SH):
            for x in range(SW):
                v = [synth(x, y, k) for k in range(3)]
                if ctype == 3:
                    i = v[0]
                    v = [i, (i * 3) & 255, 255 - i]
                lum = v[0] if ctype in (0, 4) else (v[0] * 19595 + v[1] * 38470 + v[2] * 7471 + 0x8000) >> 16
                want[y, x] = 255 if ctype in (4, 6) and alpha(x, y) == 0 else lum
        if not np.array_equal(got, want):
            raise SystemExit("png_{}: Pillow's grey isn't the formula's".format(name))

    g = cf.load_grey(args.frame)
    if g.shape != (512, 1024):
        raise SystemExit("the frame is {}, not 1024 x 512".format(g.shape[::-1]))
    crc = zlib.crc32(g.astype(np.uint8).tobytes()) & 0xffffffff
    shutil.copyfile(args.frame, os.path.join(args.out, "frame.png"))
    g2 = np.repeat(np.repeat(g, 2, axis=0), 2, axis=1).astype(np.float32)
    H, W = g2.shape
    q = np.fromfile(args.elev, np.uint8).reshape(360, 720)
    land = cf.equirect_land(H, W)
    a, _ = cf.opacity(g2, land, np.where(land, cf.elev_km_at(q, H, W), 0.0))
    l0 = cf.build_level(a, 512, 2)
    l1 = cf.build_level(a, 128, 8)
    eq = np.round(a * 255).astype(np.uint8)
    ref = (b"OVPR" + struct.pack("<II", crc, int(land.sum())) + eq[::8, ::8].tobytes() +
           l0[:, ::4, ::4].tobytes() + l0[:, 225:289, 225:289].tobytes() + l1.tobytes())
    with open(os.path.join(args.out, "ref.bin.z"), "wb") as f:
        f.write(zlib.compress(ref, 9))
    print("frame CRC {:08x}, land {} px, ref {} bytes ({} compressed) -> {}".format(
        crc, int(land.sum()), len(ref), os.path.getsize(os.path.join(args.out, "ref.bin.z")), args.out))


if __name__ == "__main__":
    main()
