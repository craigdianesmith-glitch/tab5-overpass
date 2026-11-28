#!/usr/bin/env bash
# Writes the globe's Earth texture (tools/gen_earth.py's earth.bin) into the Tab5's "earth"
# partition (partitions.csv: 0x720000, 0x6A0000 bytes), leaving the app alone.
#   tools/flash_earth.sh PORT EARTH_BIN
# Flash it on its own, with the device idle; it takes about a minute.
set -euo pipefail
port="$1"
bin="$2"
size=$(stat -c %s "$bin")
if [ "$size" -gt $((0x6A0000)) ]; then
    echo "earth.bin is $size bytes: more than the partition's $((0x6A0000))" >&2
    exit 1
fi
if [ "$(head -c 4 "$bin")" != "OVPE" ]; then
    echo "$bin does not start with OVPE: not an Earth texture" >&2
    exit 1
fi
py="${PIO_PYTHON:-$HOME/.platformio/penv/bin/python}"
exec "$py" -m esptool --chip esp32p4 --port "$port" --baud 921600 write-flash 0x720000 "$bin"
