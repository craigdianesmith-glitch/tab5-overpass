#pragma once

#include <stdint.h>

#define FIRMWARE_VERSION "1.0.0"
// Sent with every HTTP request (geocoding now, CelesTrak from M1): CelesTrak
// asks clients to say who they are.
#define OVERPASS_USER_AGENT "Overpass-Tab5/" FIRMWARE_VERSION

// Where a device that has never been given a location starts: a generic
// test point in the centre of Glasgow (DESIGN.md section 11), not anyone's home.
constexpr double DEFAULT_LAT = 55.8642;
constexpr double DEFAULT_LON = -4.2518;
constexpr double DEFAULT_ALT_M = 40.0;
constexpr const char *DEFAULT_LABEL = "Glasgow";

// Pass filters (DESIGN.md 6.4, 6.5), stored from M0, used from M1.
constexpr float DEFAULT_MIN_ELEVATION_DEG = 10.0f;
constexpr float DEFAULT_TWILIGHT_DEG = -6.0f;
// 1.0 (as bright as the brightest stars), not DESIGN's first 3.0: at 3.0 Glasgow had 147 alerts in
// 48 hours, mostly rocket bodies and Starlinks; the favourites alert whatever their brightness.
constexpr float DEFAULT_MAX_MAGNITUDE = 1.0f;

constexpr uint8_t DEFAULT_BRIGHTNESS_PCT = 80;

// Pass alerts (DESIGN.md 8): 5 minutes before and at rise (alerts::kLead5 | alerts::kLeadRise),
// half volume, quiet from 23:00 until 07:00 local time.
constexpr uint8_t DEFAULT_ALERT_LEADS = 2 | 8;
constexpr uint8_t DEFAULT_ALERT_VOLUME_PCT = 50;
constexpr uint8_t DEFAULT_QUIET_FROM_H = 23;
constexpr uint8_t DEFAULT_QUIET_UNTIL_H = 7;

// The favourites: always in the pass table's highlights and always alerted, however faint:
// the ISS, Tiangong (CSS Tianhe), Hubble.
constexpr uint32_t FAVOURITE_NORADS[] = {25544, 48274, 20580};
inline bool isFavouriteSatellite(uint32_t norad) {
    for (uint32_t f : FAVOURITE_NORADS)
        if (f == norad) return true;
    return false;
}

// The sky where the light map can't say (a NaN location) or a saved class is out of range: Bortle 5.
constexpr uint8_t DEFAULT_BORTLE = 5;
// A satellite's standard magnitude when none is known: typical of CelesTrak's visual group
// (its brightest objects), shown as approximate. Provisional: docs/DECISIONS.md.
constexpr float TYPICAL_STD_MAG = 4.0f;

// Boot waits this long for the WiFi, from when it is begun, as overhead does.
constexpr uint32_t WIFI_BOOT_TIMEOUT_MS = 15000;
// The net task's rejoin of a dropped link: first after this, doubling to the cap.
constexpr uint32_t WIFI_RETRY_MIN_MS = 10000;
constexpr uint32_t WIFI_RETRY_MAX_MS = 300000;
// NTP: at boot, then every 6 hours (DESIGN.md 6.1).
constexpr uint32_t NTP_RESYNC_MS = 6UL * 3600UL * 1000UL;
