// Live clouds on the device (docs/CLOUDS.md 3, 5, 8): the hourly fetch of NOAA's infrared mosaic
// (EUMETView's after three failed hours), its decode and build (lib/clouds) in the PSRAM on the
// net task, the finished map swapped in whole, and the last good map kept in the "clouds" flash
// partition for the next boot.
//
// For the renderer: map() once a frame, and everything from that one pointer (levelOf, the
// header's frame time and source). A pointer map() returned stays valid for at least
// kRetireMs after a newer map replaces it, far longer than a frame; the map it points at never
// changes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <ctime>

#include "clouds.h"

namespace clouddata {

constexpr uint32_t kRetireMs = 5000;

// Once, in setup(), after the PSRAM is up: reads the cached map, if there is a good one.
void begin();

// The current map (clouds.bin's layout: 64-byte header, level 0 then level 1), or nullptr for no
// clouds. Atomic: the map is whole.
const uint8_t *map();
// Level L's texels (face 0 first, (N + 2)^2 bytes a face, rows along b, as earth.bin's) of a
// map from map(); N kN0 or kN1.
inline const uint8_t *levelOf(const uint8_t *m, int L) {
    return m ? m + (L == 0 ? clouds::kOffset0 : clouds::kOffset1) : nullptr;
}
// The frame's UTC time and its source ("NOAA GMGSI", "EUMETSAT"), of map() (0, "none" for none).
time_t frameTime();
const char *sourceName();
// Bumped at each swap, for whoever caches work done with the old map.
uint32_t version();

// The UI loop, every pass: whether the globe is on screen (the fetch schedule depends on it).
void setGlobeOnScreen(bool on);
// Whether a page-flipping screen (the globe, the sky dome) is up: the flash cache isn't written
// meanwhile, as an erase stalls the screen.
void setHoldWrites(bool hold);
// The UI loop, every pass: Settings' live clouds switch. Off: no fetches and no cache writes at all;
// the map held stays (it is shown again as soon as the switch is on).
void setEnabled(bool on);

// The net task, every pass, with the WiFi up and the clock set: fetches, builds and swaps when
// the schedule says, and writes the flash cache when it is due and the globe isn't on screen.
void service();

}  // namespace clouddata
