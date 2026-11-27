// The state the UI loop (core 1) and the background tasks (core 0) share,
// behind one mutex. Everything is copied in and out under the lock, so no
// caller holds it while drawing or waiting on the network.
#pragma once

#include <Arduino.h>
#include <time.h>

#include "app/Settings.h"

struct Location {
    double lat;
    double lon;
    double altM;
    String label;
};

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

// The network the net task joins and rejoins; ssid empty for none.
void credentials(String &ssid, String &pass);
void setCredentials(const String &ssid, const String &pass);

// Set while the WiFi screen has the radio: the net task then asks nothing of
// the C6 (see wifi_link.h).
bool uiOwnsWifi();
void setUiOwnsWifi(bool owns);

// NTP. synced() stays true once the clock has been set; lastSync() is the
// UTC time of the latest sync (0 for none).
bool timeSynced();
time_t lastSync();
void noteTimeSync(time_t now);

}  // namespace AppState
