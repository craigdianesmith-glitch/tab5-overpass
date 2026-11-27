// The orbital elements (DESIGN.md 5.1): CelesTrak's visual group as OMM CSV, fetched at most
// once a day and kept in LittleFS (/littlefs/gp_visual.csv, its fetch time beside it), so the
// device starts from the cache when offline. Fetching is the net task's; reading the cache is
// anyone's.
#pragma once

#include <Arduino.h>
#include <time.h>

#include <memory>
#include <vector>

#include "satellite.h"

namespace catalogue {

// The cached CSV (header line first) and the UTC time it was fetched; false if there is none.
bool loadCache(String &csv, time_t &fetchedAt);

// On the net task, with the WiFi up and the clock set: fetches when the cache is a day old
// (or missing), at most once a day and backing off after a failure (from a minute, doubling
// to six hours). Returns true when a new copy was saved.
bool fetchIfDue();

// Bumped each time a new copy is saved, for the predictor.
uint32_t version();

// One satellite's name and catalogue number, for the search.
struct Entry {
    uint32_t norad;
    String name;
};
// Every satellite in the cached copy, in its order; false with none cached.
bool entries(std::vector<Entry> &out);
// One satellite from the cached copy, ready to propagate; null if it isn't there.
std::unique_ptr<astro::Satellite> satellite(uint32_t norad);
// The cached copy's fetch time (UTC), 0 for none.
time_t fetchedAt();

}  // namespace catalogue
