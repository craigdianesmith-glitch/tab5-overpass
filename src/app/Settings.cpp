#include "app/Settings.h"

#include <Preferences.h>

#include <algorithm>

#include "overpass_config.h"

namespace {
constexpr const char *NAMESPACE = "overpass";
}

Settings loadSettings() {
    Preferences prefs;
    // Read-write, so that the namespace is created on a first boot: opened
    // read-only, a missing namespace logs an error and every read fails.
    prefs.begin(NAMESPACE, false);
    Settings s;
    // isKey() first: a missing double or string logs an ESP error line rather
    // than quietly taking the default.
    s.lat = prefs.isKey("lat") ? prefs.getDouble("lat", DEFAULT_LAT) : DEFAULT_LAT;
    s.lon = prefs.isKey("lon") ? prefs.getDouble("lon", DEFAULT_LON) : DEFAULT_LON;
    s.altM = prefs.isKey("alt") ? prefs.getDouble("alt", DEFAULT_ALT_M) : DEFAULT_ALT_M;
    s.label = prefs.isKey("label") ? prefs.getString("label", DEFAULT_LABEL) : String(DEFAULT_LABEL);
    s.wifiSsid = prefs.isKey("ssid") ? prefs.getString("ssid") : String("");
    s.wifiPass = prefs.isKey("pass") ? prefs.getString("pass") : String("");
    s.brightnessPct = prefs.getUChar("bright", DEFAULT_BRIGHTNESS_PCT);
    s.minElevationDeg = prefs.getFloat("minel", DEFAULT_MIN_ELEVATION_DEG);
    s.twilightDeg = prefs.getFloat("twilight", DEFAULT_TWILIGHT_DEG);
    s.maxMagnitude = prefs.getFloat("maxmag", DEFAULT_MAX_MAGNITUDE);
    s.bortle = prefs.getUChar("bortle", DEFAULT_BORTLE);
    if (s.bortle < 1 || s.bortle > 9) s.bortle = DEFAULT_BORTLE;
    s.clouds = prefs.getBool("clouds", true);
    s.names = prefs.getBool("names", false);
    prefs.end();

    s.brightnessPct = std::min<uint8_t>(std::max<uint8_t>(s.brightnessPct, 10), 100);
    if (!(s.lat >= -90 && s.lat <= 90 && s.lon >= -180 && s.lon <= 180)) {
        s.lat = DEFAULT_LAT;
        s.lon = DEFAULT_LON;
        s.altM = DEFAULT_ALT_M;
        s.label = DEFAULT_LABEL;
    }
    return s;
}

void saveLocation(double lat, double lon, double altM, const String &label) {
    Preferences prefs;
    prefs.begin(NAMESPACE, false);
    prefs.putDouble("lat", lat);
    prefs.putDouble("lon", lon);
    prefs.putDouble("alt", altM);
    prefs.putString("label", label);
    prefs.end();
}

void saveWifi(const String &ssid, const String &pass) {
    Preferences prefs;
    prefs.begin(NAMESPACE, false);
    prefs.putString("ssid", ssid);
    prefs.putString("pass", pass);
    prefs.end();
}

void saveBrightness(uint8_t pct) {
    Preferences prefs;
    prefs.begin(NAMESPACE, false);
    prefs.putUChar("bright", pct);
    prefs.end();
}

void saveBortle(uint8_t bortle) {
    Preferences prefs;
    prefs.begin(NAMESPACE, false);
    prefs.putUChar("bortle", bortle);
    prefs.end();
}

void saveClouds(bool on) {
    Preferences prefs;
    prefs.begin(NAMESPACE, false);
    prefs.putBool("clouds", on);
    prefs.end();
}

void saveNames(bool on) {
    Preferences prefs;
    prefs.begin(NAMESPACE, false);
    prefs.putBool("names", on);
    prefs.end();
}
