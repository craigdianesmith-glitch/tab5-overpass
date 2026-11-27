#include "data/Predictor.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <time.h>

#include <memory>
#include <vector>

#include "app/AppState.h"
#include "data/Catalogue.h"
#include "passes.h"
#include "satellite.h"

namespace predictor {
namespace {

constexpr uint32_t kEverySeconds = 6 * 3600;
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
    const time_t now = time(nullptr);
    const double j0 = astro::jdFromUnix((double)now), j1 = j0 + kWindowDays;

    uint32_t t0 = millis();
    std::vector<std::unique_ptr<astro::Satellite>> sats;
    int start = csv.indexOf('\n') + 1, skipped = 0;
    while (start > 0 && start < (int)csv.length()) {
        int end = csv.indexOf('\n', start);
        if (end < 0) end = csv.length();
        String line = csv.substring(start, end);
        line.trim();
        start = end + 1;
        if (line.length() == 0) continue;
        std::string why;
        auto s = astro::Satellite::fromCsv(line.c_str(), &why);
        if (s) sats.push_back(std::move(s));
        else ++skipped;
    }
    const uint32_t parseMs = millis() - t0;

    t0 = millis();
    int total = 0, visible = 0, stale = 0;
    uint32_t slowest = 0, slowestNorad = 0;
    for (const auto &s : sats) {
        // Elements more than 14 days old are left out (DESIGN.md 6.6).
        if (j0 - s->epochJd() > 14.0) {
            ++stale;
            continue;
        }
        astro::PassSettings set;
        set.stdMag = s->norad() == kIss ? kIssStdMag : NAN;
        set.keepTrack = false;
        const uint32_t ts = millis();
        const auto passes = astro::findPasses(*s, o, j0, j1, set);
        const uint32_t took = millis() - ts;
        if (took > slowest) { slowest = took; slowestNorad = s->norad(); }
        total += passes.size();
        for (const auto &p : passes) {
            visible += p.visible;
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
        vTaskDelay(1);  // let the idle task and the watchdog run between satellites
    }
    const uint32_t predictMs = millis() - t0;
    Serial.printf("[predict] %u satellites (%d unreadable, %d with old elements), elements %ld h old: %d passes, %d visible, "
                  "in %u ms (+%u ms reading), slowest %u ms (%u)\n",
                  (unsigned)sats.size(), skipped, stale, (long)((now - fetchedAt) / 3600), total, visible, (unsigned)predictMs,
                  (unsigned)parseMs, (unsigned)slowest, (unsigned)slowestNorad);
}

void predictorTask(void *) {
    uint32_t doneCatalogue = UINT32_MAX, doneLocation = UINT32_MAX;
    time_t doneAt = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        if (!AppState::timeSynced()) continue;
        const time_t now = time(nullptr);
        const bool due = catalogue::version() != doneCatalogue || AppState::locationVersion() != doneLocation ||
                         now - doneAt >= (time_t)kEverySeconds;
        if (!due) continue;
        String csv;
        time_t fetchedAt = 0;
        if (!catalogue::loadCache(csv, fetchedAt)) continue;  // nothing fetched yet
        doneCatalogue = catalogue::version();
        doneLocation = AppState::locationVersion();
        doneAt = now;
        run(csv, fetchedAt);
    }
}

}  // namespace

void start() {
    // Below the net task (1) and the UI; SGP4 in soft double precision wants a generous stack.
    xTaskCreatePinnedToCore(predictorTask, "predict", 16384, nullptr, 0, nullptr, 0);
}

}  // namespace predictor
