// Copied from overhead (github.com/craigdianesmith-glitch/overhead-desktop, desktop @ 0af7c1b) include/geocode.h; changes: GeoResult carries altM (Open-Meteo's "elevation", metres); geocodeSetUserAgent() added.
#pragma once

#include <Arduino.h>
#include <vector>

struct GeoResult {
    String label;
    double lat;
    double lon;
    double altM;  // ground height there, metres (Open-Meteo's "elevation"); 0 if not given
};

// The User-Agent the search sends, e.g. "Overpass-Tab5/0.1.0". Kept, not copied.
void geocodeSetUserAgent(const char *ua);

bool geocodeSearch(const String &query, std::vector<GeoResult> &out);
