// Overpass's settings in NVS (Preferences namespace "overpass"). The pattern
// is overhead's settings.h/.cpp (load all at once, one save per group, isKey()
// before every string or double read); the fields are Overpass's own.
#pragma once

#include <Arduino.h>

// Pass alerts (DESIGN.md 7.5, 8; Settings, Alerts). Plain values, copied whole.
struct AlertPrefs {
    uint8_t leads;       // alerts::Lead bits: 15, 5, 1 minutes before, at rise
    uint8_t volumePct;   // 0..100
    bool mute;           // no sound (the banner still shows)
    bool quiet;          // quiet hours: no sound from quietFrom until quietUntil
    uint8_t quietFrom;   // whole hours, 0..23, in the location's time zone
    uint8_t quietUntil;
    bool skyView;        // "Sky view on alerts": the pass's sky dome opened when the Tab5 is idle
};

struct Settings {
    // Observer: WGS-84 geodetic, altitude above the ellipsoid in metres
    // (the geocoder's ground height; close enough for pass prediction).
    double lat;
    double lon;
    double altM;
    String label;

    // Empty ssid: none set on the device (a dev build may fall back to
    // include/secrets.h - see main.cpp).
    String wifiSsid;
    String wifiPass;

    uint8_t brightnessPct;  // 10..100

    // Pass filters (DESIGN.md 6.4/6.5); the settings screen gains them later.
    float minElevationDeg;
    float twilightDeg;
    float maxMagnitude;  // the alerts' brightness filter (DESIGN.md 6.5), set on the Alerts page

    // The sky's Bortle class, 1 (darkest) to 9 (inner city): the naked-eye limit passes are
    // judged against (docs/DECISIONS.md). From the light-pollution map (lib/lightmap) for the
    // location, set again by each new location; - and + in Settings override it until then.
    uint8_t bortle;
    bool bortleFromMap;  // the map's (and worked out again at boot), or set by hand

    // Live clouds over the globe (docs/CLOUDS.md): fetched and drawn, or neither. On by default.
    bool clouds;

    // Country names on the globe (lib/globe/src/globe_names.h). Off by default.
    bool names;

    AlertPrefs alerts;
};

Settings loadSettings();
void saveLocation(double lat, double lon, double altM, const String &label);
void saveWifi(const String &ssid, const String &pass);
void saveBrightness(uint8_t pct);
void saveBortle(uint8_t bortle, bool fromMap);
void saveClouds(bool on);
void saveNames(bool on);
void saveAlertPrefs(const AlertPrefs &a);
void saveMaxMagnitude(float mag);
