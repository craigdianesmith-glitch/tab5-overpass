#include "data/CloudData.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <esp_partition.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstring>

#include "app/AppState.h"
#include "clouds_inflate.h"
#include "clouds_schedule.h"
#include "overpass_config.h"
#include "wifi_watch.h"

namespace clouddata {
namespace {

// CLOUDS.md 2.2. No key, no account; GeoServer names the frame it chose in a Warning header.
constexpr const char *kNoaaUrl =
    "https://nowcoast.noaa.gov/geoserver/satellite/wms?SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap"
    "&LAYERS=global_longwave_imagery_mosaic&STYLES=&CRS=CRS:84&BBOX=-180,-90,180,90&FORMAT=image/png";
constexpr const char *kEumetsatUrl =
    "https://view.eumetsat.int/geoserver/wms?SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap"
    "&LAYERS=mumi:worldcloudmap_ir108&STYLES=&CRS=CRS:84&BBOX=-180,-90,180,90&FORMAT=image/png";
constexpr size_t kMaxBody = 4u << 20;  // NOAA's 2048 x 1024 is ~0.8 MB, EUMETView's RGB ~1.5 MB
constexpr esp_partition_subtype_t kSubtype = (esp_partition_subtype_t)0x41;
constexpr uint32_t kCacheEverySeconds = 3 * 3600;  // the flash cache: at most this often
constexpr size_t kSector = 4096;
constexpr int kSectors = (int)((clouds::kMapBytes + kSector - 1) / kSector);  // 412
constexpr int kSectorsAPass = 8;  // the cache written a few sectors a pass of the net task

std::atomic<const uint8_t *> g_map{nullptr};
std::atomic<uint32_t> g_version{0};
std::atomic<bool> g_onScreen{false};
// Flash writes stall the screen's pages (and vsyncs: the DPI ISR isn't cache-safe): held off
// while a page-flipping screen is up, the globe or the sky dome.
std::atomic<bool> g_holdWrites{false};
// After a failed cache write, the next try waits (a bad sector would otherwise be erased again
// every pass).
uint32_t g_cacheFailMs = 0;
constexpr uint32_t kCacheRetryMs = 3UL * 3600UL * 1000UL;
std::atomic<bool> g_enabled{true};
uint8_t *g_buf[2] = {nullptr, nullptr};
int g_front = -1;
uint32_t g_swapMs = 0;
uint32_t *g_land = nullptr;  // made at the first build, kept (256 KB)
clouds::Schedule g_sched;
bool g_began = false;
const esp_partition_t *g_part = nullptr;
uint32_t g_cachedFrame = 0;  // the frame the flash holds (0: none, or a write in progress)
int g_writeSector = -1;      // the cache write: the next sector (-1: none in progress)
uint32_t g_writeVersion = 0;
uint32_t g_writeStartMs = 0;
int64_t g_lastYieldUs = 0;
char g_why[64];

void *psramAlloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
void psramFree(void *p) { heap_caps_free(p); }

// lib/clouds' long loops call this every few rows: a tick off every 50 ms, so that core 0's idle
// task (and its watchdog) runs under the net task's priority 1.
void yieldTick() {
    const int64_t t = esp_timer_get_time();
    if (t - g_lastYieldUs > 50000) {
        vTaskDelay(1);
        g_lastYieldUs = esp_timer_get_time();
    }
}

unsigned psramFreeKb() { return (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024); }

void publish(int buf) {
    g_front = buf;
    g_map.store(g_buf[buf], std::memory_order_release);
    g_swapMs = millis();
    g_version.fetch_add(1);
}

// "02:00 UTC 28 Nov" for the log.
const char *frameText(uint32_t t, char *out, size_t n) {
    const time_t tt = (time_t)t;
    struct tm tm;
    gmtime_r(&tt, &tm);
    strftime(out, n, "%H:%M UTC %d %b", &tm);
    return out;
}

// The body of an answer, into the PSRAM.
class BufferSink : public Stream {
  public:
    BufferSink(uint8_t *p, size_t cap) : p_(p), cap_(cap) {}
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t *b, size_t len) override {
        const size_t k = len < cap_ - n_ ? len : cap_ - n_;
        memcpy(p_ + n_, b, k);
        n_ += k;
        return k;
    }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    size_t size() const { return n_; }

  private:
    uint8_t *p_;
    size_t cap_, n_ = 0;
};

struct Answer {
    uint32_t frame = 0;  // from the Warning header
    uint8_t *body = nullptr;
    size_t n = 0;
};

// One GET, holding the radio's turn (wifi_watch.h) for the whole of it, as Catalogue.cpp. The
// TLS as there: no certificate store on the device; the data is public and checked for shape
// before it is used. nullptr, or why not (g_why).
const char *get(const String &url, size_t maxBody, Answer &a) {
    if (WiFi.status() != WL_CONNECTED) return "no WiFi";
    WiFiClientSecure tls;
    tls.setInsecure();
    tls.setHandshakeTimeout(20);
    HTTPClient http;
    http.setConnectTimeout(10000);
    http.setTimeout(20000);
    http.setUserAgent(OVERPASS_USER_AGENT);
    http.setReuse(false);
    const char *keys[] = {"Warning", "Content-Type"};
    http.collectHeaders(keys, 2);
    const char *why = nullptr;
    {
        wifiwatch::RadioTurn turn;
        if (AppState::uiOwnsWifi()) return "the WiFi screen has the radio";
        if (!http.begin(tls, url)) return "couldn't start the request";
        const int code = http.GET();
        wifiwatch::noteFetch(code, "clouds");  // for the WiFi watchdog's count of fetches
        if (code != HTTP_CODE_OK) {
            snprintf(g_why, sizeof g_why, code > 0 ? "HTTP %d" : "no answer (%d)", code);
            why = g_why;
        } else if (!http.header("Content-Type").startsWith("image/png")) {
            why = "the answer isn't a PNG";
        } else {
            a.frame = clouds::frameFromWarning(http.header("Warning").c_str());
            const int len = http.getSize();
            if (len > (int)maxBody) {
                why = "the answer is too big";
            } else {
                const size_t cap = len > 0 ? (size_t)len : maxBody;
                a.body = (uint8_t *)psramAlloc(cap);
                if (!a.body) {
                    why = "no room for the download";
                } else {
                    BufferSink sink(a.body, cap);
                    const int wrote = http.writeToStream(&sink);
                    a.n = sink.size();
                    if (wrote < 0 || (len > 0 && a.n != (size_t)len)) why = "the download broke off";
                }
            }
        }
        http.end();
    }
    if (why && a.body) {
        psramFree(a.body);
        a.body = nullptr;
    }
    return why;
}

String urlFor(uint16_t src, int w, int h, uint32_t frame) {
    String u = src == clouds::kEumetsat ? kEumetsatUrl : kNoaaUrl;
    u += "&WIDTH=" + String(w) + "&HEIGHT=" + String(h);
    if (frame) {
        const time_t t = (time_t)frame;
        struct tm tm;
        gmtime_r(&t, &tm);
        char iso[24];
        strftime(iso, sizeof iso, "%Y-%m-%dT%H:%M:%SZ", &tm);
        u += "&TIME=";
        u += iso;
    }
    return u;
}

// PNG -> cloudiness -> cube into the buffer the renderer isn't using, then the swap.
const char *build(uint8_t *png, size_t n, uint16_t src, uint32_t frame) {
    const int w = clouds::kSrcW, h = clouds::kSrcH;
    int pw, ph;
    if (!clouds::pngSize(png, n, pw, ph) || pw != w || ph != h) {
        psramFree(png);
        return "not a 2048 x 1024 PNG";
    }
    const uint32_t t0 = millis();
    uint32_t landMs = 0;
    if (!g_land) {
        g_land = (uint32_t *)psramAlloc((size_t)w * h / 8);
        if (!g_land || !clouds::makeLand(g_land, w, h)) {
            psramFree(g_land);
            g_land = nullptr;
            psramFree(png);
            return "no room for the land bits";
        }
        landMs = millis() - t0;
    }
    uint8_t *img = (uint8_t *)psramAlloc(clouds::pngGreyBytes(w, h));
    if (!img) {
        psramFree(png);
        return "no room for the image";
    }
    const uint32_t t1 = millis();
    const char *why = clouds::decodePng(png, n, img, w, h);
    psramFree(png);
    const uint32_t t2 = millis();
    if (!why) why = clouds::cloudiness(img, w, h, g_land, src);
    const uint32_t t3 = millis();
    const int back = g_front == 0 ? 1 : 0;
    if (!why && !g_buf[back]) {
        g_buf[back] = (uint8_t *)heap_caps_aligned_alloc(64, clouds::kMapBytes, MALLOC_CAP_SPIRAM);
        if (!g_buf[back]) why = "no room for the map";
    }
    // The buffer about to be written was the renderer's until the last swap: a frame that took
    // it then has long finished, but wait if that swap was only just now.
    while (!why && g_front >= 0 && millis() - g_swapMs < kRetireMs) vTaskDelay(pdMS_TO_TICKS(100));
    const uint32_t t4 = millis();
    if (!why) why = clouds::buildCube(img, w, h, g_buf[back], frame, src);
    psramFree(img);
    if (why) return why;
    const uint32_t t5 = millis();
    clouds::setMapCrc(g_buf[back]);
    const uint32_t t6 = millis();
    publish(back);
    char ft[24];
    Serial.printf("[clouds] %s frame %s built: decode %u ms, cloudiness %u ms, cube %u ms, CRC %u ms, land bits %u ms "
                  "(the first build only); %u ms in all (net task, core 0); PSRAM free %u KB\n",
                  clouds::sourceName(src), frameText(frame, ft, sizeof ft), (unsigned)(t2 - t1), (unsigned)(t3 - t2),
                  (unsigned)(t5 - t4), (unsigned)(t6 - t5), (unsigned)landMs, (unsigned)(t6 - t0), psramFreeKb());
    return nullptr;
}

// One check: the newest frame's time from a 2 x 1 request, then the image if it is newer.
void check(clouds::Ask ask) {
    const uint16_t src = ask == clouds::Ask::Eumetsat ? clouds::kEumetsat : clouds::kNoaa;
    const char *name = clouds::sourceName(src);
    const uint32_t t0 = millis();
    Answer tiny;
    const char *why = get(urlFor(src, 2, 1, 0), 64 * 1024, tiny);
    if (tiny.body) psramFree(tiny.body);
    if (!why && !tiny.frame) why = "no frame time in the answer";
    if (why) {
        Serial.printf("[clouds] %s: %s\n", name, why);
        g_sched.done(time(nullptr), ask, clouds::Outcome::Failed, 0);
        return;
    }
    const time_t now = time(nullptr);
    const bool stale = now - (time_t)tiny.frame > clouds::kStaleSourceSeconds;
    const uint8_t *m = g_map.load();
    const uint32_t held = m ? clouds::mapFrame(m) : 0;
    char ft[24];
    if (tiny.frame <= held) {
        Serial.printf("[clouds] %s's newest frame is %s, the one held%s\n", name, frameText(tiny.frame, ft, sizeof ft),
                      stale ? " (over 3 hours old)" : "");
        g_sched.done(now, ask, stale ? clouds::Outcome::Stale : clouds::Outcome::Same, tiny.frame);
        return;
    }
    Answer img;
    why = get(urlFor(src, clouds::kSrcW, clouds::kSrcH, tiny.frame), kMaxBody, img);
    const uint32_t fetchMs = millis() - t0;
    if (!why) {
        // The frame the server answered with (it takes the nearest it has).
        const uint32_t frame = img.frame ? img.frame : tiny.frame;
        Serial.printf("[clouds] %s frame %s: %u bytes in %u ms\n", name, frameText(frame, ft, sizeof ft), (unsigned)img.n,
                      (unsigned)fetchMs);
        why = build(img.body, img.n, src, frame);  // frees the body
        if (!why) {
            g_sched.done(time(nullptr), ask, stale ? clouds::Outcome::Stale : clouds::Outcome::New, frame);
            return;
        }
    }
    Serial.printf("[clouds] %s: %s\n", name, why);
    g_sched.done(time(nullptr), ask, clouds::Outcome::Failed, 0);
}

// The flash cache (CLOUDS.md 5): the map as it is in the PSRAM, its CRC set, a few sectors a
// pass. Sector 0 (the header) is erased first and written last, so a write cut short leaves
// no cache rather than a bad one.
void cacheStep() {
    if (!g_part || g_holdWrites.load()) return;
    if (g_cacheFailMs && millis() - g_cacheFailMs < kCacheRetryMs) return;
    const uint8_t *m = g_map.load();
    if (!m) return;
    const uint32_t frame = clouds::mapFrame(m);
    if (g_writeSector < 0) {
        if (frame == g_cachedFrame) return;
        if (g_cachedFrame && frame < g_cachedFrame + kCacheEverySeconds) return;
        if (esp_partition_erase_range(g_part, 0, kSector) != ESP_OK) {
            Serial.println("[clouds] the cache erase failed: trying again in 3 h");
            g_cacheFailMs = millis() | 1;
            return;
        }
        g_cachedFrame = 0;
        g_writeSector = 1;
        g_writeVersion = g_version.load();
        g_writeStartMs = millis();
    }
    if (g_writeVersion != g_version.load()) {  // a newer map came in: start again with it
        g_writeSector = -1;
        return;
    }
    for (int k = 0; k < kSectorsAPass && g_writeSector < kSectors; ++k) {
        if (g_holdWrites.load()) return;  // carries on once the globe or the dome is closed
        const size_t off = (size_t)g_writeSector * kSector;
        const size_t len = clouds::kMapBytes - off < kSector ? clouds::kMapBytes - off : kSector;
        if (esp_partition_erase_range(g_part, off, kSector) != ESP_OK ||
            esp_partition_write(g_part, off, m + off, len) != ESP_OK) {
            Serial.println("[clouds] the cache write failed: trying again in 3 h");
            g_writeSector = -1;
            g_cacheFailMs = millis() | 1;
            return;
        }
        ++g_writeSector;
    }
    if (g_writeSector < kSectors) return;
    g_writeSector = -1;
    if (esp_partition_write(g_part, 0, m, kSector) != ESP_OK) {
        Serial.println("[clouds] the cache write failed: trying again in 3 h");
        g_cacheFailMs = millis() | 1;
        return;
    }
    g_cacheFailMs = 0;
    g_cachedFrame = frame;
    char ft[24];
    Serial.printf("[clouds] cached frame %s in the flash (%u ms)\n", frameText(frame, ft, sizeof ft),
                  (unsigned)(millis() - g_writeStartMs));
}

}  // namespace

void begin() {
    if (g_began) return;
    g_began = true;
    clouds::mem() = {psramAlloc, psramFree};
    clouds::yieldHook = yieldTick;
    // This device's minutes after HH:50 (CLOUDS.md 3: not every device at once).
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    g_sched.offsetMin = (int)(clouds::crc32(0, mac, 6) % 10);
    g_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, kSubtype, "clouds");
    if (!g_part || g_part->size < clouds::kMapBytes) {
        g_part = nullptr;
        Serial.println("[clouds] no clouds partition (an old partition table): no flash cache");
        return;
    }
    uint8_t hdr[clouds::kHeaderBytes];
    uint32_t magic = 0;
    if (esp_partition_read(g_part, 0, hdr, sizeof hdr) == ESP_OK) memcpy(&magic, hdr, 4);
    if (magic != clouds::kMagic) {
        Serial.printf("[clouds] no cached map; fetches at minute %d of the hour while the globe is in use\n",
                      50 + g_sched.offsetMin);
        return;
    }
    const uint32_t t0 = millis();
    g_buf[0] = (uint8_t *)heap_caps_aligned_alloc(64, clouds::kMapBytes, MALLOC_CAP_SPIRAM);
    if (!g_buf[0]) {
        Serial.println("[clouds] no room for the cached map");
        return;
    }
    uint32_t crc;
    memcpy(&crc, hdr + clouds::kHdrCrc, 4);
    if (esp_partition_read(g_part, 0, g_buf[0], clouds::kMapBytes) != ESP_OK || crc == 0 ||
        !clouds::mapLooksRight(g_buf[0], clouds::kMapBytes)) {
        Serial.println("[clouds] the cached map is damaged: ignored");
        heap_caps_free(g_buf[0]);
        g_buf[0] = nullptr;
        return;
    }
    publish(0);
    g_cachedFrame = clouds::mapFrame(g_buf[0]);
    g_sched.heldFrame = g_cachedFrame;
    g_sched.heldSource = clouds::mapSource(g_buf[0]);
    char ft[24];
    Serial.printf("[clouds] cached %s frame %s read in %u ms; fetches at minute %d while the globe is in use\n",
                  clouds::sourceName(g_sched.heldSource), frameText(g_cachedFrame, ft, sizeof ft),
                  (unsigned)(millis() - t0), 50 + g_sched.offsetMin);
}

const uint8_t *map() { return g_map.load(std::memory_order_acquire); }

time_t frameTime() {
    const uint8_t *m = map();
    return m ? (time_t)clouds::mapFrame(m) : 0;
}

const char *sourceName() {
    const uint8_t *m = map();
    return clouds::sourceName(m ? clouds::mapSource(m) : 0);
}

uint32_t version() { return g_version.load(); }

void setGlobeOnScreen(bool on) { g_onScreen.store(on); }
void setHoldWrites(bool hold) { g_holdWrites.store(hold); }

void setEnabled(bool on) { g_enabled.store(on); }

void service() {
    if (!g_began || !g_enabled.load()) return;
    const time_t now = time(nullptr);
    if (now < 1700000000) return;  // the clock isn't set yet
    const clouds::Ask ask = g_sched.next(now, g_onScreen.load());
    if (ask != clouds::Ask::Nothing) {
        check(ask);
        return;
    }
    cacheStep();
}

}  // namespace clouddata
