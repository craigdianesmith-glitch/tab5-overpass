#include "data/Predictor.h"

#include <freertos/FreeRTOS.h>
#include <esp_heap_caps.h>
#include <freertos/task.h>
#include <time.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "app/AppState.h"
#include "data/Catalogue.h"
#include "overpass_config.h"
#include "fast_orbit.h"
#include "passes.h"
#include "satellite.h"

namespace predictor {
namespace {

constexpr uint32_t kEverySeconds = 6 * 3600;
volatile bool g_runAsked = false;
constexpr double kWindowDays = 2.0;

// The ISS's standard magnitude until the facts file (M6) gives each its own.
constexpr uint32_t kIss = 25544;
constexpr double kIssStdMag = -1.8;

void utc(double jd, char *out, size_t n) {
    const time_t t = (time_t)llround(astro::unixFromJd(jd));
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, n, "%Y-%m-%d %H:%M:%S", &tm);
}

void run(const String &csv, time_t fetchedAt) {
    const Location loc = AppState::location();
    const astro::Observer o{loc.lat, loc.lon, loc.altM};
    const int bortle = AppState::settings().bortle;
    const time_t now = time(nullptr);
    const double j0 = astro::jdFromUnix((double)now), j1 = j0 + kWindowDays;

    // The catalogue's lines, found once: where each starts and ends in csv. The satellites are
    // read from them one at a time below and let go, not all held for the run: each is about
    // 880 bytes (its SGP4 model 720), under the 1 KB below which malloc takes the internal RAM
    // first (heap_caps_malloc_extmem_enable in setup), so the 156 together held about 137 KB of
    // it for the whole run. After an hour of the globe and the dome that was all there was, and
    // the next file open's lock, which only the internal RAM can give, aborted (the 29 Nov soak).
    struct Line {
        int start, end;
    };
    uint32_t t0 = millis();
    std::vector<Line> lines;
    lines.reserve(256);
    int start = csv.indexOf('\n') + 1, skipped = 0;
    while (start > 0 && start < (int)csv.length()) {
        int end = csv.indexOf('\n', start);
        if (end < 0) end = csv.length();
        lines.push_back({start, end});
        start = end + 1;
    }
    // A line's satellite; null for a blank line (*blank set) or one that can't be read.
    auto readLine = [&](const Line &l, bool *blank) -> std::unique_ptr<astro::Satellite> {
        String line = csv.substring(l.start, l.end);
        line.trim();
        if (blank) *blank = line.length() == 0;
        if (line.length() == 0) return nullptr;
        return astro::Satellite::fromCsv(line.c_str());
    };
    uint32_t parseMs = 0;
    t0 = millis();
    auto table = std::make_shared<PassTable>();
    table->computedAt = now;
    table->locationVersion = AppState::locationVersion();
    int total = 0, visible = 0, stale = 0, nakedEye = 0;
    uint32_t slowest = 0, slowestNorad = 0;
    // The sky and the Sun and Moon from j0, once for every satellite (passes.h: PassSettings::sky).
    const astro::FastSky sky(o, j0);
    const astro::FastSunMoon sunMoon(j0);
    // The other tasks on core 0 (the idle task and its watchdog, 5 s) get a tick every 100 ms; until
    // 30 Nov one after every satellite, about 80 ms of sleep in an 800 ms run.
    uint32_t lastYield = millis();
    auto yieldNow = [&]() {
        if (millis() - lastYield >= 100) {
            vTaskDelay(1);
            lastYield = millis();
        }
    };
    int nRead = 0;
    struct Known {
        uint32_t norad;
        int line;  // its index in lines
    };
    std::vector<Known> known;  // the satellites read, for the tracks below
    known.reserve(lines.size());
    for (int li = 0; li < (int)lines.size(); ++li) {
        const uint32_t tr = millis();
        bool blank = false;
        const auto s = readLine(lines[li], &blank);
        parseMs += millis() - tr;
        if (!s) {
            if (!blank) ++skipped;
            continue;
        }
        ++nRead;
        known.push_back({s->norad(), li});
        yieldNow();
        // Elements more than 14 days old are left out (DESIGN.md 6.6).
        if (j0 - s->epochJd() > 14.0) {
            ++stale;
            continue;
        }
        astro::PassSettings set;
        const bool known = s->norad() == kIss;
        set.stdMag = known ? kIssStdMag : TYPICAL_STD_MAG;
        set.bortle = bortle;
        set.keepTrack = false;
        set.sky = &sky;
        set.sunMoon = &sunMoon;
        const uint32_t ts = millis();
        const auto passes = astro::findPasses(*s, o, j0, j1, set);
        const uint32_t took = millis() - ts;
        if (took > slowest) { slowest = took; slowestNorad = s->norad(); }
        total += passes.size();
        for (const auto &p : passes) {
            visible += p.visible;
            nakedEye += p.nakedEye;
            PassRow row{};
            row.norad = p.norad;
            strlcpy(row.name, s->name().c_str(), sizeof row.name);
            row.aosJd = p.aosJd;
            row.losJd = p.losJd;
            row.maxJd = p.maxJd;
            row.visStartJd = p.visStartJd;
            row.visEndJd = p.visEndJd;
            row.maxEl = p.maxEl;
            row.aosAz = p.aosAz;
            row.losAz = p.losAz;
            row.visStartAz = p.visStartAz;
            row.visEndAz = p.visEndAz;
            row.peakMag = p.peakMag;
            row.bestMargin = p.bestMargin;
            row.visible = p.visible;
            row.nakedEye = p.nakedEye;
            row.magApprox = !known;
            row.shadowInJd = p.shadowInJd;
            row.shadowOutJd = p.shadowOutJd;
            row.visibleEnds = (uint8_t)p.visibleEnds;
            table->rows.push_back(row);
            if (s->norad() == kIss) {
                char a[24], m[24], l[24];
                utc(p.aosJd, a, sizeof a);
                utc(p.maxJd, m, sizeof m);
                utc(p.losJd, l, sizeof l);
                if (p.visible) {
                    char vs[24], ve[24];
                    utc(p.visStartJd, vs, sizeof vs);
                    utc(p.visEndJd, ve, sizeof ve);
                    Serial.printf("[iss] rise %s  max %s el %.1f  set %s  SEEN %s to %s mag %.1f\n", a, m + 11, p.maxEl, l + 11,
                                  vs + 11, ve + 11, p.peakMag);
                } else {
                    Serial.printf("[iss] rise %s  max %s el %.1f  set %s\n", a, m + 11, p.maxEl, l + 11);
                }
            }
        }
    }
    std::sort(table->rows.begin(), table->rows.end(), [](const PassRow &a, const PassRow &b) {
        return (a.visible ? a.visStartJd : a.aosJd) < (b.visible ? b.visStartJd : b.aosJd);
    });
    // The next naked-eye passes' tracks, worked out now so that opening one is instant.
    const uint32_t tTracks = millis();
    for (const auto &r : table->rows) {
        if ((int)table->tracks.size() >= kCachedTracks) break;
        if (!r.nakedEye) continue;
        for (const auto &k : known) {
            if (k.norad != r.norad) continue;
            const auto sp = readLine(lines[k.line], nullptr);
            if (!sp) break;
            astro::PassSettings ts;
            ts.stdMag = r.norad == kIss ? kIssStdMag : TYPICAL_STD_MAG;
            const auto track = astro::passTrack(*sp, o, r.aosJd, r.losJd, ts);
            table->tracks.push_back({r.norad, r.aosJd, PsramTrack(track.begin(), track.end())});
            break;
        }
    }
    const uint32_t tracksMs = millis() - tTracks;
    AppState::setPasses(table);
    // The search alone: the reading and the tracks apart (until 30 Nov the tracks were inside it,
    // though the log printed them as if added).
    const uint32_t predictMs = tTracks - t0 - parseMs;
    Serial.printf("[predict] %u satellites (%d unreadable, %d with old elements), elements %ld h old: %d passes, %d visible, "
                  "%d naked-eye (Bortle %d), in %u ms (+%u ms reading, +%u ms for %u tracks), slowest %u ms (%u)\n",
                  (unsigned)nRead, skipped, stale, (long)((now - fetchedAt) / 3600), total, visible, nakedEye, bortle,
                  (unsigned)predictMs,
                  (unsigned)parseMs, (unsigned)tracksMs, (unsigned)table->tracks.size(), (unsigned)slowest, (unsigned)slowestNorad);
    // Memory after each run, for soak tests: what's free now, the largest block, the least
    // ever free.
    Serial.printf("[heap] internal %u free (largest %u, least ever %u), PSRAM %u free (largest %u, least ever %u)\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
}

// What one step of each kind costs on this processor (logged once at the first run): the
// predictor's budget depends on it (the P4 does double precision in software).
void benchmark(const String &csv) {
    const int nl = csv.indexOf('\n');
    const int nl2 = csv.indexOf('\n', nl + 1);
    String line = csv.substring(nl + 1, nl2 < 0 ? csv.length() : nl2);
    line.trim();
    auto s = astro::Satellite::fromCsv(line.c_str());
    if (!s) return;
    const Location loc = AppState::location();
    const astro::Observer o{loc.lat, loc.lon, loc.altM};
    const double j0 = astro::jdFromUnix((double)time(nullptr));
    constexpr int N = 500;
    astro::Vec3 r, v;
    volatile double sink = 0;
    uint32_t t0 = micros();
    for (int i = 0; i < N; ++i) { s->at(j0 + i * 0.001, r, v); sink = sink + r.x; }
    const uint32_t sgp4 = micros() - t0;
    t0 = micros();
    for (int i = 0; i < N; ++i) sink = sink + astro::look(o, j0 + i * 0.001, r, v).elDeg;
    const uint32_t look = micros() - t0;
    t0 = micros();
    for (int i = 0; i < N; ++i) sink = sink + std::sin(1.0 + i * 0.37);
    const uint32_t sinD = micros() - t0;
    t0 = micros();
    for (int i = 0; i < N; ++i) sink = sink + sinf(1.0f + i * 0.37f);
    const uint32_t sinF = micros() - t0;
    t0 = micros();
    for (int i = 0; i < N; ++i) sink = sink + std::sin(1e5 + i * 0.37);
    const uint32_t sinBig = micros() - t0;
    t0 = micros();
    double m = 1.0001;
    for (int i = 0; i < N; ++i) m = m * 1.0000001 + 1e-9;
    sink = sink + m;
    const uint32_t mul = micros() - t0;
    astro::FastOrbit fo;
    float fast = -1, fastEl = -1;
    if (fo.init(*s)) {
        fo.startAt((j0 - s->epochJd()) * 1440.0);
        const astro::FastSky sky(o, j0);
        astro::Vec3f q;
        t0 = micros();
        for (int i = 0; i < N; ++i) { fo.positionFrom(i * 1.44f, q); sink = sink + q.x; }
        fast = (micros() - t0) / (float)N;
        t0 = micros();
        for (int i = 0; i < N; ++i) sink = sink + sky.elevation(q, i * 86.4f);
        fastEl = (micros() - t0) / (float)N;
    }
    Serial.printf("[bench] float SGP4 %.1f us, float elevation %.1f us\n", fast, fastEl);
    Serial.printf("[bench] per call, us: SGP4 %.1f, look %.1f, sin(double) %.2f, sin(double, 1e5 rad) %.2f, sinf %.2f, "
                  "double mul+add %.3f (core %d, %u MHz)\n",
                  sgp4 / (float)N, look / (float)N, sinD / (float)N, sinBig / (float)N, sinF / (float)N, mul / (float)N,
                  xPortGetCoreID(), (unsigned)getCpuFrequencyMhz());
}

void predictorTask(void *) {
    uint32_t doneCatalogue = UINT32_MAX, doneLocation = UINT32_MAX, doneFilters = UINT32_MAX;
    time_t doneAt = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        if (!AppState::timeSynced()) continue;
        const time_t now = time(nullptr);
        const bool due = catalogue::version() != doneCatalogue || AppState::locationVersion() != doneLocation ||
                         AppState::filtersVersion() != doneFilters ||
                         now - doneAt >= (time_t)kEverySeconds || g_runAsked;
        g_runAsked = false;
        if (!due) continue;
        String csv;
        time_t fetchedAt = 0;
        if (!catalogue::loadCache(csv, fetchedAt)) continue;  // nothing fetched yet
        doneCatalogue = catalogue::version();
        doneLocation = AppState::locationVersion();
        doneFilters = AppState::filtersVersion();
        doneAt = now;
        static bool benched = false;
        if (!benched) { benchmark(csv); benched = true; }
        run(csv, fetchedAt);
    }
}

}  // namespace

void requestRun() { g_runAsked = true; }

void start() {
    // Below the net task (1) and the UI; SGP4 in soft double precision wants a generous stack.
    // Priority 1, not 0: at the idle task's priority it shared core 0 with it round robin
    // (ESP-IDF's idle task doesn't yield, configIDLE_SHOULD_YIELD 0), which took 1.56 s for
    // what ##A does in 0.64 s.
    xTaskCreatePinnedToCore(predictorTask, "predict", 16384, nullptr, 1, nullptr, 0);
}

}  // namespace predictor
