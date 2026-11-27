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
// (or missing), at most once a day. CelesTrak's usage policy (celestrak.org/usage-policy.php):
// on any HTTP answer but 200 it stops fetching until the user asks again (refusedCode); with
// no answer at all it waits 15 minutes, doubling to six hours. Returns true when a new copy
// was saved.
bool fetchIfDue();

// Bumped each time a new copy is saved, for the predictor.
uint32_t version();

// CelesTrak's last answer other than 200 (0 for none): fetching has stopped, for a person to
// look into. clearRefusal() lets it try again.
int refusedCode();
void clearRefusal();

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
