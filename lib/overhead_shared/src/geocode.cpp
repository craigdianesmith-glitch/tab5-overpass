// Copied from overhead (github.com/craigdianesmith-glitch/overhead-desktop, desktop @ 0af7c1b) src/geocode.cpp; changes: reads "elevation" into altM; the User-Agent is set by the app (geocodeSetUserAgent) rather than overhead's config.h; the request's outcome noted for Overpass's WiFi watchdog (wifiwatch::noteFetch).
#include "geocode.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ctype.h>

#include "wifi_watch.h"

namespace {

const char *g_userAgent = "Overpass-Tab5";

String urlEncode(const String &s) {
    String out;
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += c;
        } else if (c == ' ') {
            out += "%20";
        } else {
            char buf[4];
            snprintf(buf, sizeof(buf), "%%%02X", (unsigned char)c);
            out += buf;
        }
    }
    return out;
}

}  // namespace

void geocodeSetUserAgent(const char *ua) { g_userAgent = ua; }

bool geocodeSearch(const String &query, std::vector<GeoResult> &out) {
    String url = "https://geocoding-api.open-meteo.com/v1/search?name=" + urlEncode(query) + "&count=8&language=en&format=json";

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    if (!http.begin(client, url)) {
        return false;
    }
    http.setUserAgent(g_userAgent);
    int code = http.GET();
    wifiwatch::noteFetch(code, "place search");
    String payload = http.getString();
    http.end();
    if (code != 200) {
        return false;
    }

    JsonDocument doc;
    if (deserializeJson(doc, payload)) {
        return false;
    }

    std::vector<GeoResult> result;
    JsonVariantConst resultsV = doc["results"];
    if (!resultsV.isNull()) {
        for (JsonObjectConst r : resultsV.as<JsonArrayConst>()) {
            GeoResult g;
            String name = (const char *)(r["name"] | "");
            String label = name;
            if (!r["admin1"].isNull()) {
                label += ", " + String((const char *)r["admin1"]);
            }
            if (!r["country"].isNull()) {
                label += ", " + String((const char *)r["country"]);
            }
            g.label = label;
            g.lat = r["latitude"] | 0.0;
            g.lon = r["longitude"] | 0.0;
            g.altM = r["elevation"] | 0.0;
            result.push_back(g);
        }
    }
    out = std::move(result);
    return true;
}
