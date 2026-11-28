// When to ask for clouds (docs/CLOUDS.md 3), as plain logic the device's net task drives and
// the host tests check: hourly at minute 50 plus a per-device offset of 0-9 minutes while the
// globe is in use, once at the start when no map is held (there is no flash cache), and on
// opening the globe when the last check is an hour old (a minute with
// no map); a failure retried after 1, 2, 5 and 15 minutes, then at the next hour's slot; after
// three hours of failures in a row, EUMETView as well, at most every 3 hours. Not when the globe
// hasn't been on screen since the last check. Times are Unix seconds (UTC).
#pragma once

#include <cstdint>

namespace clouds {

enum class Ask : uint8_t { Nothing, Noaa, Eumetsat };
enum class Outcome : uint8_t {
    Failed,  // no answer, an error, a body that isn't the PNG asked for, a decode or build failure
    Same,    // the newest frame is the one held
    New,     // a newer frame was fetched, built and swapped in
    Stale,   // the source answered, but its newest frame is over 3 hours old (counts as a failure)
};

struct Schedule {
    int offsetMin = 0;  // 0-9: this device's minutes after HH:50

    uint32_t heldFrame = 0;  // the map in use (0: none)
    uint16_t heldSource = 0;
    int64_t lastCheck = 0;     // when the last check ended, whatever its outcome
    int64_t lastSlotHour = -1; // the hour (t / 3600) whose slot was last served
    bool globeSeen = false;    // the globe on screen since the last check
    bool wasOnScreen = false;
    int retries = 0;           // failures of this hour's check so far
    int64_t retryAt = 0;       // the next retry (0: none)
    int failedHours = 0;       // hourly checks in a row that failed (retries don't count again)
    int64_t lastFailHour = -1; // the hour of the check last counted as failed
    int64_t seriesHour = -1;   // the hour the current check (and its retries) began
    bool counted = false;      // the current check already counted as failed
    int64_t lastFallback = 0;  // the last EUMETView try (0: never)
    bool fallbackDue = false;
    bool startAsked = false;   // the first call has been made (the fetch at the start)

    // What to ask for now; call about once a second. globeOnScreen: the globe is showing.
    Ask next(int64_t now, bool globeOnScreen);
    // A check's end. frame: the frame the source offered (New and Stale: the one now held).
    void done(int64_t now, Ask asked, Outcome outcome, uint32_t frame);
};

constexpr int64_t kStaleSourceSeconds = 3 * 3600;  // a newest frame older than this: Stale
constexpr int64_t kFallbackEverySeconds = 3 * 3600;

}  // namespace clouds
