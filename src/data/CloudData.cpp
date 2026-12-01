#include "data/CloudData.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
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

std::atomic<const uint8_t *> g_map{nullptr};
std::atomic<uint32_t> g_version{0};
std::atomic<bool> g_onScreen{false};
std::atomic<bool> g_enabled{true};
uint8_t *g_buf[2] = {nullptr, nullptr};
int g_front = -1;
uint32_t g_swapMs = 0;
uint32_t *g_land = nullptr;  // made at the first build, kept (256 KB)
clouds::Schedule g_sched;
bool g_began = false;
int64_t g_lastYieldUs = 0;
char g_why[64];
#ifndef RELEASE_BUILD
std::atomic<bool> g_devSqueeze{false};  // ##Q (devSqueezeFetch)
bool g_devForce = false;               // the check fetches even the frame held
#endif

void *psramAlloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
void psramFree(void *p) { heap_caps_free(p); }

// lib/clouds' scratch during a build: from the back map buffer while it is idle (after the PNG
// in it during the decode, all of it during the cloudiness pass), the PSRAM when that is full or
// off. Bump only: what is freed there comes back when the phase ends. With the globe's satellite
// view open the PSRAM can't spare the cloudiness pass's 0.6 MB beside the decode's image (##Q in
// the 1 Dec soak: 5 of 6 failed there).
struct Arena {
    uint8_t *lo = nullptr, *hi = nullptr;  // the back buffer, while a build runs
    uint8_t *top = nullptr, *end = nullptr;  // where the next comes from; top == end: off
} g_arena;

void *cloudAlloc(size_t n) {
    const size_t a = (n + 63) & ~(size_t)63;
    if (g_arena.top && (size_t)(g_arena.end - g_arena.top) >= a) {
        void *p = g_arena.top;
        g_arena.top += a;
        return p;
    }
    return psramAlloc(n);
}
void cloudFree(void *p) {
    if (p && !(p >= (void *)g_arena.lo && p < (void *)g_arena.hi)) psramFree(p);  // (the arena's: nothing)
}
void arenaPhase(uint8_t *from, uint8_t *to) {
    g_arena.top = from;
    g_arena.end = to;
}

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
// before it is used. nullptr, or why not (g_why). The body into a buffer of its own, or into
// `into` (maxBody bytes, the caller's: never freed here).
const char *get(const String &url, size_t maxBody, Answer &a, uint8_t *into = nullptr) {
    if (WiFi.status() != WL_CONNECTED) return "no WiFi";
    WiFiClientSecure tls;
    tls.setInsecure();
    tls.setHandshakeTimeout(20);
    HTTPClient http;
    http.setConnectTimeout(10000);
    http.setTimeout(20000);
    http.setUserAgent(OVERPASS_USER_AGENT);
    http.setReuse(false);
    // HTTP/1.0: the answer comes whole, to the connection's close, not chunked. GeoServer chunks its
    // PNG for HTTP/1.1, and HTTPClient's chunk reading timed out part way (-11) in three of the first
    // six fetches on the Tab5 (28 Nov 2026); the decoder still refuses a PNG cut short.
    http.useHTTP10(true);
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
                // No length (HTTP/1.0 to the close, as NOAA answers): room for maxBody, and an
                // answer that fills it is refused below.
                const size_t cap = into ? maxBody : len > 0 ? (size_t)len : maxBody;
                a.body = into ? into : (uint8_t *)psramAlloc(cap);
                if (!a.body) {
                    why = "no room for the download";
                } else {
                    BufferSink sink(a.body, cap);
                    const int wrote = http.writeToStream(&sink);
                    a.n = sink.size();
                    if (wrote < 0 || (len > 0 && a.n != (size_t)len)) {
                        // How far it got, for telling a slow link from a refused one.
                        snprintf(g_why, sizeof g_why, "the download broke off (%u of %d bytes; %d)",
                                 (unsigned)a.n, len, wrote);
                        why = g_why;
                    } else if (len <= 0 && a.n == cap) {
                        why = "the answer is too big";  // filled the room: cut short, maybe
                    }
                }
            }
        }
        http.end();
    }
    if (why && a.body) {
        if (a.body != into) psramFree(a.body);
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
// png is in the back buffer itself (see check), read whole before the cube is written over it;
// img (pngGreyBytes, taken before the download) is freed here.
const char *build(const uint8_t *png, size_t n, uint8_t *img, int back, uint16_t src, uint32_t frame) {
    const int w = clouds::kSrcW, h = clouds::kSrcH;
    int pw, ph;
    if (!clouds::pngSize(png, n, pw, ph) || pw != w || ph != h) {
        psramFree(img);
        return "not a 2048 x 1024 PNG";
    }
    const uint32_t t0 = millis();
    uint32_t landMs = 0;
    if (!g_land) {
        g_land = (uint32_t *)psramAlloc((size_t)w * h / 8);
        if (!g_land || !clouds::makeLand(g_land, w, h)) {
            psramFree(g_land);
            g_land = nullptr;
            psramFree(img);
            return "no room for the land bits";
        }
        landMs = millis() - t0;
    }
    uint8_t *const buf = g_buf[back];
    g_arena.lo = buf;
    g_arena.hi = buf + clouds::kMapBytes;
    const uint32_t t1 = millis();
    arenaPhase(buf + ((n + 63) & ~(size_t)63), g_arena.hi);  // after the PNG
    const char *why = clouds::decodePng(png, n, img, w, h);
    arenaPhase(buf, g_arena.hi);  // the PNG read: all of it
    const uint32_t t2 = millis();
    if (!why) why = clouds::cloudiness(img, w, h, g_land, src);
    const uint32_t t3 = millis();
    arenaPhase(nullptr, nullptr);  // the cube is written there: off, the scratch from the PSRAM
    g_arena.lo = g_arena.hi = nullptr;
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
#ifndef RELEASE_BUILD
    if (g_devForce) {
        // ##Q: fetch the frame held again (the schedule records it as a new one: harmless)
    } else
#endif
    if (tiny.frame <= held) {
        Serial.printf("[clouds] %s's newest frame is %s, the one held%s\n", name, frameText(tiny.frame, ft, sizeof ft),
                      stale ? " (over 3 hours old)" : "");
        g_sched.done(now, ask, stale ? clouds::Outcome::Stale : clouds::Outcome::Same, tiny.frame);
        return;
    }
    // The memory (the 30 Nov soak, then ##Q on 1 Dec 2026): with the globe's satellite view open
    // the PSRAM is 5.1 MB free, its largest block 2.4 MB, and a 4 MB download buffer, then the
    // decode's 2 MB beside a 0.8 MB one, then the second map's buffer, each found no room in
    // turn. So both maps' buffers are made at the first fetch and kept, the download goes into
    // the one the renderer isn't using (the PNG is decoded before the cube is written there),
    // and the decode's buffer is the only one asked for each time.
    for (int i = 0; i < 2 && !why; i++) {
        if (!g_buf[i]) g_buf[i] = (uint8_t *)heap_caps_aligned_alloc(64, clouds::kMapBytes, MALLOC_CAP_SPIRAM);
        if (!g_buf[i]) why = "no room for the map";
    }
    uint8_t *grey = why ? nullptr : (uint8_t *)psramAlloc(clouds::pngGreyBytes(clouds::kSrcW, clouds::kSrcH));
    if (!why && !grey) why = "no room for the image";
    if (why) {
        Serial.printf("[clouds] %s: %s\n", name, why);
        g_sched.done(time(nullptr), ask, clouds::Outcome::Failed, 0);
        return;
    }
    // The back buffer was the renderer's until the last swap: a frame that took it then has long
    // finished, but wait if that swap was only just now.
    const int back = g_front == 0 ? 1 : 0;
    while (g_front >= 0 && millis() - g_swapMs < kRetireMs) vTaskDelay(pdMS_TO_TICKS(100));
    Answer img;  // NOAA's PNG ~0.8 MB, EUMETView's ~1.5 MB, in the map's 1.69 MB
    why = get(urlFor(src, clouds::kSrcW, clouds::kSrcH, tiny.frame), clouds::kMapBytes, img, g_buf[back]);
    const uint32_t fetchMs = millis() - t0;
    if (!why) {
        // The frame the server answered with (it takes the nearest it has).
        const uint32_t frame = img.frame ? img.frame : tiny.frame;
        Serial.printf("[clouds] %s frame %s: %u bytes in %u ms\n", name, frameText(frame, ft, sizeof ft), (unsigned)img.n,
                      (unsigned)fetchMs);
        why = build(img.body, img.n, grey, back, src, frame);  // frees grey
        grey = nullptr;
        if (!why) {
            g_sched.done(time(nullptr), ask, stale ? clouds::Outcome::Stale : clouds::Outcome::New, frame);
            return;
        }
    }
    psramFree(grey);  // (null after build)
    Serial.printf("[clouds] %s: %s\n", name, why);
    g_sched.done(time(nullptr), ask, clouds::Outcome::Failed, 0);
}

#ifndef RELEASE_BUILD
// ##Q: the PSRAM as the 30 Nov soak found it with the satellite view open (largest block 2.4 MB,
// 5.1 MB free in all), made by holding blocks, and a whole NOAA fetch and build in it, the frame
// held or not; then the blocks let go. Before the fix this logged "no room for the download", then "for the image".
void squeezeAndFetch() {
    // Only what the largest blocks have over 2.4 MB held (the satellite view's resting state is
    // 5.1 MB free, the largest near 4 MB): the largest then 2.4 MB, as the soak's health lines had it.
    constexpr size_t kBlock = 2431u << 10;
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    void *held[16];
    int n = 0;
    for (size_t l; n < 16 && (l = heap_caps_get_largest_free_block(caps)) > kBlock;) {
        void *p = heap_caps_malloc(l - kBlock, caps);
        if (!p) break;
        held[n++] = p;
    }
    Serial.printf("[clouds] squeeze: %d blocks held; PSRAM %u KB free, largest %u KB\n", n, psramFreeKb(),
                  (unsigned)(heap_caps_get_largest_free_block(caps) / 1024));
    g_devForce = true;
    check(clouds::Ask::Noaa);
    g_devForce = false;
    for (int i = 0; i < n; i++)
        if (held[i]) psramFree(held[i]);
    Serial.printf("[clouds] squeeze over; PSRAM %u KB free, largest %u KB\n", psramFreeKb(),
                  (unsigned)(heap_caps_get_largest_free_block(caps) / 1024));
}
#endif

}  // namespace

void begin() {
    if (g_began) return;
    g_began = true;
    clouds::mem() = {cloudAlloc, cloudFree};
    clouds::yieldHook = yieldTick;
    // This device's minutes after HH:50 (CLOUDS.md 3: not every device at once).
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    g_sched.offsetMin = (int)(clouds::crc32(0, mac, 6) % 10);
    // No flash cache since 28 Nov 2026 (CLOUDS.md 5): each erase of the 412 sectors stalled the
    // DPI panel's vsync interrupt (not cache-safe in the prebuilt framework), and the pass table
    // flickered for the two minutes a write took. The map is fetched once at the start instead
    // (clouds::Schedule), so it is there by the time the globe is opened.
    Serial.printf("[clouds] fetching a map now, then at minute %d of the hour while the globe is in use\n",
                  50 + g_sched.offsetMin);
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

void setEnabled(bool on) { g_enabled.store(on); }

#ifndef RELEASE_BUILD
void devSqueezeFetch() { g_devSqueeze.store(true); }
#endif

void service() {
    if (!g_began || !g_enabled.load()) return;
    const time_t now = time(nullptr);
    if (now < 1700000000) return;  // the clock isn't set yet
    // Not before the first pass table: the start's fetch broke off three times in four alongside the
    // first prediction (and the sounds being made), both on core 0 (28 Nov 2026).
    if (AppState::passesVersion() == 0) return;
#ifndef RELEASE_BUILD
    if (g_devSqueeze.exchange(false)) {
        squeezeAndFetch();
        return;
    }
#endif
    const clouds::Ask ask = g_sched.next(now, g_onScreen.load());
    if (ask != clouds::Ask::Nothing) {
        check(ask);
    }
}

}  // namespace clouddata
