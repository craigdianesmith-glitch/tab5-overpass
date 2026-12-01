#!/usr/bin/env python3
"""The whole release image, one file written at 0x0 (M5Burner, esptool): the release build's
firmware.factory.bin (bootloader, partition table, app; a blank settings area) and the globe's
Earth texture in its own partition (partitions.csv "earth", 0x5E0000), the gap between filled
with 0xFF as erased flash. Without the texture the globe draws the Earth in flat colours; it is
not in the app image (EARTH_TEXTURE.md 9), so a release that left it out would be missing it on
every Tab5 but the developer's.

    python3 tools/make_release_image.py FACTORY_BIN EARTH_BIN OUT_BIN

EARTH_BIN: tools/gen_earth.py's earth.bin, or the earth partition read back from a Tab5 (only
its header's length is taken: the rest of the partition is erased flash).
"""
import hashlib
import struct
import sys

EARTH_AT, EARTH_SIZE, FLASH = 0x5E0000, 0xA20000, 0x1000000

factory, earth_path, out = sys.argv[1:4]
img = bytearray(open(factory, "rb").read())
earth = open(earth_path, "rb").read()
if earth[:4] != b"OVPE":
    sys.exit(earth_path + ": no OVPE header: not an Earth texture")
total = struct.unpack_from("<I", earth, 28)[0]  # the header's total length
if not 8192 < total <= EARTH_SIZE or total > len(earth):
    sys.exit("{}: header length {} doesn't fit".format(earth_path, total))
earth = earth[:total]
if len(img) > EARTH_AT:
    sys.exit("the app image runs into the earth partition")
img += b"\xff" * (EARTH_AT - len(img))
img += earth
assert len(img) <= FLASH
open(out, "wb").write(img)
print("{}: {} bytes ({:.1f} MB); earth {} bytes at 0x{:X}; SHA-256 {}".format(
    out, len(img), len(img) / 1e6, total, EARTH_AT, hashlib.sha256(img).hexdigest()))
