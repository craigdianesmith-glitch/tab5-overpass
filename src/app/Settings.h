// Overpass's settings in NVS (Preferences namespace "overpass"). The pattern
// is overhead's settings.h/.cpp (load all at once, one save per group, isKey()
// before every string or double read); the fields are Overpass's own.
#pragma once

#include <Arduino.h>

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
    float maxMagnitude;

    // The sky's Bortle class, 1 (darkest) to 9 (inner city): the naked-eye limit passes are
    // judged against (docs/DECISIONS.md). Set by hand until the light-pollution map is in.
    uint8_t bortle;

    // Live clouds over the globe (docs/CLOUDS.md): fetched and drawn, or neither. On by default.
    bool clouds;

    // Country names on the globe (lib/globe/src/globe_names.h). Off by default.
    bool names;
};

Settings loadSettings();
void saveLocation(double lat, double lon, double altM, const String &label);
void saveWifi(const String &ssid, const String &pass);
void saveBrightness(uint8_t pct);
void saveBortle(uint8_t bortle);
void saveClouds(bool on);
void saveNames(bool on);
