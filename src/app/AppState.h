// The state the UI loop (core 1) and the background tasks (core 0) share,
// behind one mutex. Everything is copied in and out under the lock, so no
// caller holds it while drawing or waiting on the network.
#pragma once

#include <Arduino.h>
#include <time.h>

#include <memory>
#include <new>
#include <vector>

#include <esp_heap_caps.h>

#include "app/Settings.h"
#include "passes.h"

struct Location {
    double lat;
    double lon;
    double altM;
    String label;
};

// One pass, as the predictor found it (lib/astro's Pass without its track), for the lists.
// (The name is held in the row, not a String, so a table of 1,700 rows is one block in
// PSRAM, not 1,700 small allocations in the scarce internal RAM.)
struct PassRow {
    uint32_t norad;
    char name[25];  // CelesTrak's names are 24 characters at most
    double aosJd, losJd, maxJd, visStartJd, visEndJd;
    float maxEl, aosAz, losAz, visStartAz, visEndAz, peakMag;
    float bestMargin;     // how far past the naked-eye limit it gets (NAN unknown)
    bool visible;
    bool nakedEye;        // brighter than the sky's limit at its best
    bool magApprox;       // its brightness from a typical standard magnitude, not its own
    double shadowInJd;    // the moment it vanishes into the Earth's shadow while up (0: doesn't)
    double shadowOutJd;   // the moment it comes out of the shadow while up (0: doesn't)
    uint8_t visibleEnds;  // astro::Pass::End: why its visible part ends
};

// The predictor's latest run: every pass reaching the minimum elevation in the next 48 hours,
// by rise time. Made whole off to the side and swapped in, so the UI never waits on the maths.
// A pass's track worked out up front (the user: "computed and cached up front of any pass to
// keep it smooth"): every 5 s from rise to set, for the sky dome and the views.
// A track is about 120 points (2.9 KB), under the 4 KB below which malloc takes the internal
// RAM first (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL): 50 of them were 150 KB of it, twice over
// while a new table was built beside the old, and the next file open's lock, which can only
// come from the internal RAM, aborted (the 29 Nov soak). So they are kept in the PSRAM.
template <class T>
struct PsramAllocator {
    using value_type = T;
    PsramAllocator() = default;
    template <class U>
    PsramAllocator(const PsramAllocator<U> &) {}
    T *allocate(size_t n) {
        void *p = heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p == nullptr) p = heap_caps_malloc(n * sizeof(T), MALLOC_CAP_8BIT);  // no PSRAM: anywhere
        if (p == nullptr) throw std::bad_alloc();
        return static_cast<T *>(p);
    }
    void deallocate(T *p, size_t) { heap_caps_free(p); }
    template <class U>
    bool operator==(const PsramAllocator<U> &) const { return true; }
    template <class U>
    bool operator!=(const PsramAllocator<U> &) const { return false; }
};
using PsramTrack = std::vector<astro::PassPoint, PsramAllocator<astro::PassPoint>>;

struct CachedTrack {
    uint32_t norad;
    double aosJd;
    PsramTrack points;
};

struct PassTable {
    time_t computedAt;
    uint32_t locationVersion;
    std::vector<PassRow> rows;
    std::vector<CachedTrack> tracks;  // the next naked-eye passes' (up to kCachedTracks)
};
constexpr int kCachedTracks = 50;

namespace AppState {

// Once, in setup(), before any task that uses it is started.
void begin(const Settings &settings);

Settings settings();
Location location();
// Bumped on every location change, for whoever caches work done for the old
// one (the pass predictor, from M1).
uint32_t locationVersion();
void setLocation(const Location &loc);
void setBrightness(uint8_t pct);
// The sky's class, and whether it is the light map's; bumps filtersVersion(), so the predictor
// works the passes out again.
void setBortle(uint8_t bortle, bool fromMap);
uint32_t filtersVersion();
// Settings' live clouds switch, cheap enough for every frame of the globe.
bool cloudsOn();
void setClouds(bool on);
// Settings' country names switch, as cheap.
bool namesOn();
void setNames(bool on);

// The pass alerts' settings (the Alerts page), and their brightness filter.
AlertPrefs alertPrefs();
void setAlertPrefs(const AlertPrefs &a);
float maxMagnitude();
void setMaxMagnitude(float mag);

// The network the net task joins and rejoins; ssid empty for none.
void credentials(String &ssid, String &pass);
void setCredentials(const String &ssid, const String &pass);

// Set while the WiFi screen has the radio: the net task then asks nothing of
// the C6 (see wifi_watch.h).
bool uiOwnsWifi();
void setUiOwnsWifi(bool owns);

// NTP. synced() stays true once the clock has been set; lastSync() is the
// UTC time of the latest sync (0 for none).
// The latest pass table (null before the first run), and a count bumped with each new one.
std::shared_ptr<const PassTable> passes();
uint32_t passesVersion();
void setPasses(std::shared_ptr<const PassTable> table);

bool timeSynced();
time_t lastSync();
void noteTimeSync(time_t now);

}  // namespace AppState
