# What Overpass takes from overhead

The survey asked for by DESIGN.md section 3. The source is the user's own overhead firmware,
`github.com/craigdianesmith-glitch/overhead-desktop`, branch `desktop` at
`0af7c1b4c41018acb4d0b84dc123afb58a5cc218`, read-only. (DESIGN.md names the older public repo,
tab5-adsb-flight-tracker-cpp; the desktop fork is where the current Tab5 code lives.)

## The licence line

Overhead's files without an SPDX header are MIT (the user's own; overhead's LICENSE). Files
marked `SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0` are not, and Overpass may be
sold, so **none of them is copied, and nothing is ported from them**:

- engine_noise.h/.cpp (+ engine_noise_*.inc), engines3d.h, follow.h/.cpp, ground_follow,
  ground_pack, ground_pack_hd, ground_route, ground_taxi, takeoff.h, splash_takeoff.h,
  scene3d_march.S, scene3d_terrain.S;
- the PolyForm-marked sections of scene3d.cpp and view3d.cpp (both
  `MIT AND PolyForm-Noncommercial-1.0.0`).

sound.cpp is MIT but includes splash_takeoff.h, regions.h, aircraft_db.h and the voice tables,
so it is not copied either (see "Alert sounds" below).

Copied files live in `lib/overhead_shared/src/`, each starting with a
`// Copied from overhead (... desktop @ 0af7c1b) <file>; changes: ...` line.

## Capability by capability

| Capability (DESIGN.md 3) | Overhead's files and functions | In Overpass | Why |
|---|---|---|---|
| WiFi scan on first boot, credentials in NVS | `wifi_screen.h/.cpp` (`wifiScreenEnter/Draw/Tick/HandleTouch`, `WifiAction`; async scan, join, credentials saved only after a join is seen to work, `wifiScreenShowsPassword()`); `keyboard.h/.cpp`; setup() opening the screen when there are no credentials | **Copied**: wifi_screen, keyboard. `saveWifi()` became a hook (`wifiScreenSetSaver`), since settings are app code. | Works, and is subtle (ESP-Hosted request races, retries, WEP/WPA length checks). |
| | `wifi_watch.h/.cpp` (1815 lines: link watchdog, rejoin ladder, restart, tied to the ADS-B feed's health) | **Shimmed**: `wifi_link.h/.cpp` gives the WiFi screen the same `wifiwatch::radioFree()`, `wifiwatch::joinedNetwork()` (from the C6's own connected event, as overhead), plus `RadioTurn` for the net task. | The watchdog is tangled with the flight feed. A watchdog for CelesTrak fetches can come later if the stall reappears. |
| | `hosted_rx_rescue.c` (ESP-Hosted RX buffers given PSRAM, esp-hosted-mcu #243) | **Copied** unchanged, with `-Wl,--wrap=heap_caps_aligned_alloc` in platformio.ini; overhead_shared is built unarchived (library.json `libArchive: false`) so the `__wrap_` symbol always links. | Essential on the Tab5: without it the WiFi can stall silently. |
| Settings framework + NVS | `settings.h/.cpp` (`AppSettings`, `loadSettings()`, one `saveX()` per group, Preferences namespace "overhead", `isKey()` before string/double reads) | **Rewritten** as `src/app/Settings.*`: the same pattern, namespace **"overpass"**, only Overpass's fields (location + altitude, WiFi, brightness, min elevation, twilight, max magnitude). | Overhead's struct is all ADS-B (radius, sources, radar, receiver keys). |
| Settings screen | `settings_screen.cpp`: `drawToggle`, `drawNavButton`, `drawTrack`, `sectionLabel`, the slider drag rule (a finger keeps the slider it started on), two-column layout; `display_page.cpp` brightness slider and `displayApplyBrightness()` | **Rewritten** as `src/ui/SettingsScreen.*` with the widgets adapted into `src/ui/Widgets.*` (plus `drawGear` from display.cpp). | The screens are per-app; the widgets and geometry are kept so the two look alike. |
| Location (city search to lat/lon) | `geocode.h/.cpp` (`geocodeSearch()`, Open-Meteo geocoding over HTTPS, ArduinoJson); `location_screen.h/.cpp` | **Copied**. Changes: `GeoResult.altM` from Open-Meteo's `elevation` (altitude was missing); the screen returns it; User-Agent set by the app (`Overpass-Tab5/<version>`). | Works as is. See LICENSES.md on Open-Meteo's terms. |
| Background network task | main.cpp `pollTask` (core 0, 16 KB stack, `ensureWifi()` backoff, data mutex `g_dataMutex`) | **Rewritten** small as `src/net/NetTask.*` (rejoin with backoff, NTP) and `src/app/AppState.*` (the mutex-guarded shared state). CelesTrak fetching is added in M1/M4. | Overhead's poll task is ADS-B polling. |
| JSON parsing | ArduinoJson 7.4.3; `adsb_client.cpp` parses with `DeserializationOption::Filter` | **Same library, same version**; OMM parsing is written in M1. | Filters keep memory down for the ~150-object visual group. |
| HTTPS | `adsb_client.cpp` / `geocode.cpp`: `WiFiClientSecure` with `setInsecure()`, `HTTPClient`; TLS allocations moved to PSRAM by `mbedtls_platform_set_calloc_free` in setup() | TLS allocator **copied into main.cpp**; geocode copied as is (insecure TLS, as overhead). | M1 should consider a CA bundle for CelesTrak. |
| 3D renderer / globe / camera | `scene3d.cpp`, `view3d.cpp`, `scene3d_*.S`, `labels3d*` | **Not reused.** The globe (M7) needs a small new renderer: sphere, coastline polylines, markers, ground track. | Both files are partly PolyForm-Noncommercial, and are built around a terrain/runway scene; separating the MIT parts is not worth the risk. |
| Coastlines | `coast.cpp`, `coast_table.inc` (Natural Earth 1:10m, gridded for the radar's local map) | Not copied. M7 uses Natural Earth 110m per DESIGN 5.5. | 1:10m gridded for local maps is far more than a whole-globe view needs. |
| Alert sounds + playback | `sound.h/.cpp` (`soundInit`, `soundAlert`, chime/warble notes, click table, I2S via M5.Speaker) | **Not copied** (M5's job). The chime/warble synthesis can be rewritten from the MIT parts' ideas without the PolyForm includes. | sound.cpp includes PolyForm headers (splash_takeoff.h) and the ADS-B voice. |
| Touch, buttons, sliders, fonts | main.cpp loop: `M5.Touch.getDetail(0)`, `wasClicked()` for taps, every pass for slider screens; Font0 at sizes 2-3, FreeSans for big text; palette (bg 0x101418, buttons 0x2C3E50, on 0x27AE60, knob 0x2980B9, ...) | **Pattern copied** in main.cpp's loop; palette in `src/ui/Theme.h`. | |
| Screen drawing | `screen.h/.cpp`: one 1280x720 RGB565 canvas in PSRAM, dirty rects pushed by the P4's PPA rotated 90 degrees into the DSI panel's framebuffer, `dumpToSerial()` for tools/screenshot.py | **Copied**; its two serial constants come from `overhead_shared_config.h` instead of overhead's config.h. `##S` screenshots work as in overhead (refused with a password on screen). | 650 ms for a CPU push vs 42 ms through the PPA. |
| Screen routing | main.cpp `enum class Screen` + `g_screen`, each screen's free functions returning an action enum | **Pattern** in Overpass's main.cpp (Screen::HOME/SETTINGS/WIFI/LOCATION). | main.cpp (6.5k lines) is not liftable. |
| Rotation | main.cpp `checkRotation()` (IMU, flips 3 to 1) | **Copied** into main.cpp. | |
| Time sync + time zone | setup(): `configTime(0, 0, "pool.ntp.org", "time.google.com")`, the C library left in UTC; `clock_zone.h/.cpp` + `timezone_table.inc` (`timeZoneAt(lat, lon)`, `timeZoneFormat()`, every zone's offsets 2025-2037 and POSIX rules after) | **Copied** clock_zone, trimmed to the world table (the fixed `ClockZone` list and `clockZoneFor()`, which needs regions_table.inc, removed); `timeZoneLocal()` and `timeZoneRule()` added. NTP moved to the net task, with a 6 h interval and a sync callback for the "Time synced" flag. | The zone follows the location automatically, so DESIGN's TZ setting is shown, not picked. |
| PSRAM containers | `psram_alloc.h` (`PsramAllocator<T>`) | **Copied** unchanged. | For the pass tracks (DESIGN 9: < 2 MB in PSRAM). |
| Boot splash | `splash.cpp` (take-off art) | **Not copied**: `src/ui/Splash.*` is Overpass's own (satellite crossing an orbit). Only the pattern (play while WiFi joins, then a status line) is overhead's. | The art is overhead's theme; splash_takeoff.h is PolyForm. |
| Build | platformio.ini `[env:tab5]`, `[env:release]` | **Copied** (platform 55.03.312-1, esp32-p4-evboard, -O2, -fno-math-errno, the wrap, M5Unified/M5GFX pins, ArduinoJson 7.4.3); `[env:native]` added. | The M5GFX pin autodetects the newer ST7121 panel. |
