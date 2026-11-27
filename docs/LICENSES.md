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
