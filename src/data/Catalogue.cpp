#include "data/Catalogue.h"

#include <HTTPClient.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "overpass_config.h"
#include "wifi_watch.h"

namespace catalogue {
namespace {

constexpr const char *kUrl = "https://celestrak.org/NORAD/elements/gp.php?GROUP=visual&FORMAT=csv";
constexpr const char *kCsvPath = "/gp_visual.csv";
constexpr const char *kMetaPath = "/gp_visual.meta";
constexpr time_t kRefreshSeconds = 24 * 3600;  // CelesTrak asks for no more than this
constexpr uint32_t kBackoffMinMs = 15 * 60 * 1000;  // CelesTrak: stop for at least 15 minutes
constexpr uint32_t kBackoffMaxMs = 6 * 3600 * 1000;

volatile uint32_t g_version = 0;
uint32_t g_backoffMs = kBackoffMinMs;
uint32_t g_lastTryMs = 0;
bool g_tried = false;
int g_refusedCode = 0;  // CelesTrak's last answer other than 200: no more fetches until cleared

time_t cachedAt() {
    File f = LittleFS.open(kMetaPath, "r");
    if (!f) return 0;
    const time_t t = (time_t)f.readString().toInt();
    f.close();
    return t;
}

// A plausible copy: CelesTrak's header and at least one data line of 17 fields.
bool looksRight(const String &csv) {
    if (!csv.startsWith("OBJECT_NAME,OBJECT_ID,EPOCH,")) return false;
    const int nl = csv.indexOf('\n');
    if (nl < 0 || nl + 1 >= (int)csv.length()) return false;
    int commas = 0;
    for (int i = nl + 1; i < (int)csv.length() && csv[i] != '\n'; ++i) commas += csv[i] == ',';
    return commas == 16;
}

bool save(const String &csv, time_t now) {
    // Written aside, then renamed over the old copy, so a power cut never leaves half a file.
    File f = LittleFS.open("/gp_visual.tmp", "w");
    if (!f) return false;
    const size_t wrote = f.print(csv);
    f.close();
    if (wrote != csv.length()) return false;
    LittleFS.remove(kCsvPath);
    if (!LittleFS.rename("/gp_visual.tmp", kCsvPath)) return false;
    File m = LittleFS.open(kMetaPath, "w");
    if (!m) return false;
    m.print((long long)now);
    m.close();
    return true;
}

}  // namespace

bool loadCache(String &csv, time_t &fetchedAt) {
    File f = LittleFS.open(kCsvPath, "r");
    if (!f) return false;
    csv = f.readString();
    f.close();
    fetchedAt = cachedAt();
    return looksRight(csv);
}

uint32_t version() { return g_version; }

int refusedCode() { return g_refusedCode; }
void clearRefusal() {
    g_refusedCode = 0;
    g_tried = false;
}

time_t fetchedAt() { return cachedAt(); }

namespace {
// Each data line of the cached copy, with its name (field 0) and catalogue number (field 11).
template <class F>
bool eachLine(F f) {
    File file = LittleFS.open(kCsvPath, "r");
    if (!file) return false;
    file.readStringUntil('\n');  // the header
    while (file.available()) {
        String line = file.readStringUntil('\n');
        line.trim();
        if (line.length() == 0) continue;
        const int c1 = line.indexOf(',');
        int c = c1, field = 0;
        while (c >= 0 && field < 10) {
            c = line.indexOf(',', c + 1);
            ++field;
        }
        if (c1 < 0 || c < 0) continue;
        const uint32_t norad = (uint32_t)line.substring(c + 1, line.indexOf(',', c + 1)).toInt();
        if (!f(norad, line.substring(0, c1), line)) break;
    }
    file.close();
    return true;
}
}  // namespace

bool entries(std::vector<Entry> &out) {
    out.clear();
    return eachLine([&](uint32_t norad, const String &name, const String &) {
        out.push_back({norad, name});
        return true;
    });
}

std::unique_ptr<astro::Satellite> satellite(uint32_t norad) {
    std::unique_ptr<astro::Satellite> found;
    eachLine([&](uint32_t n, const String &, const String &line) {
        if (n != norad) return true;
        found = astro::Satellite::fromCsv(line.c_str());
        return false;
    });
    return found;
}

bool fetchIfDue() {
    if (WiFi.status() != WL_CONNECTED) return false;
    const time_t now = time(nullptr);
    if (now < 1700000000) return false;  // the clock isn't set yet
    const time_t at = cachedAt();
    if (at > 0 && now - at < kRefreshSeconds && now >= at) return false;
    if (g_refusedCode != 0) return false;
    if (g_tried && millis() - g_lastTryMs < g_backoffMs) return false;
    g_tried = true;
    g_lastTryMs = millis();

    WiFiClientSecure tls;
    // As overhead: no certificate store on the device. The data is public and checked for
    // shape before it replaces the cache.
    tls.setInsecure();
    HTTPClient http;
    http.setTimeout(15000);
    http.setUserAgent(OVERPASS_USER_AGENT);
    bool saved = false;
    {
        wifiwatch::RadioTurn turn;
        if (http.begin(tls, kUrl)) {
            const uint32_t t0 = millis();
            const int code = http.GET();
            wifiwatch::noteFetch(code, "CelesTrak");  // for the WiFi watchdog's count of fetches
            if (code == HTTP_CODE_OK) {
                const String csv = http.getString();
                if (looksRight(csv) && save(csv, now)) {
                    saved = true;
                    Serial.printf("[elements] fetched %u bytes in %u ms\n", (unsigned)csv.length(), (unsigned)(millis() - t0));
                } else {
                    Serial.printf("[elements] fetched %u bytes but they don't look like CelesTrak's CSV\n", (unsigned)csv.length());
                }
            } else if (code > 0) {
                // CelesTrak's usage policy: machine-to-machine software stops querying at once on
                // any response but 200 and reports it to a human. So fetching stops here until
                // the user asks again (Settings), and home says why; the cache is still used.
                Serial.printf("[elements] CelesTrak answered HTTP %d: fetching stopped until asked again\n", code);
                g_refusedCode = code;
            } else {
                Serial.printf("[elements] fetch failed: no answer (%d)\n", code);
            }
            http.end();
        } else {
            Serial.println("[elements] fetch failed: couldn't start the request");
        }
    }
    if (saved) {
        g_backoffMs = kBackoffMinMs;
        g_version = g_version + 1;
    } else {
        g_backoffMs = std::min(g_backoffMs * 2, kBackoffMaxMs);
        Serial.printf("[elements] trying again in %u s\n", (unsigned)(g_backoffMs / 1000));
    }
    return saved;
}

}  // namespace catalogue
