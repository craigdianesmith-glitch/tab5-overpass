# Licences

Every third-party source in Overpass and its licence (DESIGN.md 12). The firmware may be sold,
so nothing GPL or non-commercial goes in it.

## In the firmware
- **lib/sgp4: dnwrnr/sgp4** (github.com/dnwrnr/sgp4 at b915de601a4af0a9c1c61c54efaafb168ba3defb),
  Copyright 2013 Daniel Warner, Apache License 2.0 (lib/sgp4/LICENSE). Unmodified, except
  CsvTleLoader.cpp/.h left out.
- **Orbital elements: CelesTrak** (celestrak.org), fetched by the device at run time, at most
  once a day, with an identifying User-Agent. Not shipped in the firmware or the repo.

## Test data only (never in the firmware)
- test/SGP4-VER.TLE: Vallado, Crawford, Hujsak and Kelso's SGP4 verification set (2006), as
  distributed with dnwrnr/sgp4 (Apache-2.0) and python-sgp4 (MIT).
- test/tcppver.out: Vallado's published C++ results for that set, as distributed with
  python-sgp4 (github.com/brandon-rhodes/python-sgp4, MIT).
- tools/check_skyfield.py uses Skyfield (MIT) and JPL's DE421 ephemeris, on the host only.

## From overhead and the device libraries (M0)
- **lib/overhead_shared: overhead** (github.com/craigdianesmith-glitch/overhead-desktop, desktop
  @ 0af7c1b), Copyright 2026 Craig Smith, MIT. Only files without a PolyForm SPDX header are
  copied (docs/REUSE.md lists them and what was excluded).
- **lib/overhead_shared/src/timezone_table.inc** (overhead's tools/gen_timezones.py): time zone
  boundaries (c) OpenStreetMap contributors and timezone-boundary-builder, **ODbL 1.0** (the
  table is a derived database under the ODbL too, so the credit must ship with the firmware and
  any changes to the table be offered under the ODbL); zone rules from the IANA tz database
  (public domain).
- **M5Unified, M5GFX** (M5Stack, MIT; M5GFX includes LovyanGFX, FreeBSD licence). Fonts: Font0
  (Adafruit GFX, BSD) and FreeSans/FreeSansBold (GNU FreeFont converted by Adafruit, shipped
  under M5GFX's GFXFF BSD notice; FreeFont itself is GPLv3+ with the font exception, which
  permits embedding). Overhead's THIRD-PARTY-NOTICES.txt treats them the same way.
- **ArduinoJson 7.4.3** (Benoit Blanchon, MIT). **Arduino-ESP32 / ESP-IDF** (Espressif, Apache-2.0
  and others) via pioarduino platform 55.03.312-1.

## Services the device calls
- **Open-Meteo geocoding API** (the location search; overhead's geocode.cpp). Open-Meteo's
  free API is for **non-commercial use**; a sold Overpass would need its commercial
  subscription or another geocoder. Its place data is from GeoNames (CC BY 4.0: credit due).
- **NTP**: pool.ntp.org and time.google.com.
- Natural Earth is not used yet (the globe, M7).

## Globe (lib/globe, M7)
- **lib/globe/src/coastlines.inc and landmask.inc: Natural Earth 1:110m** coastline and land
  (naturalearthdata.com), **public domain** (Natural Earth's terms: no permission needed, credit
  optional; a "Made with Natural Earth" line in About would be a courtesy). Taken from the GeoJSON
  copies in github.com/nvkelso/natural-earth-vector at ca96624a56bd078437bca8184e78163e5039ad19
  (data v4.1.0) by tools/gen_coastlines.py, which converts the coastlines to unit vectors and
  rasterises the land into a cube map. 31 KB + 48 KB of flash. This replaces the line above
  that says Natural Earth is not used yet.
- The renderer itself (lib/globe) is Overpass's own, written from scratch; none of overhead's
  3D code (scene3d/view3d, partly PolyForm Noncommercial) is in it.
- The star field behind the globe is generated (a fixed pseudo-random scatter), not a catalogue.
