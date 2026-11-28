// The fetch schedule (clouds_schedule.h).
#include "clouds_schedule.h"

namespace clouds {
namespace {
const int kRetrySeconds[4] = {60, 120, 300, 900};
int64_t hourOf(int64_t t) { return t >= 0 ? t / 3600 : (t - 3599) / 3600; }
}  // namespace

Ask Schedule::next(int64_t now, bool globeOnScreen) {
    const bool opening = globeOnScreen && !wasOnScreen;
    wasOnScreen = globeOnScreen;
    if (globeOnScreen) globeSeen = true;
    if (fallbackDue) return Ask::Eumetsat;

    const int64_t hour = hourOf(now);
    if (!startAsked) {  // the start: a map now, so the globe has one when it opens
        startAsked = true;
        if (!heldFrame && lastCheck == 0) {
            seriesHour = hour;
            counted = false;
            return Ask::Noaa;
        }
    }
    const int64_t slot = hour * 3600 + (50 + offsetMin) * 60;
    if (now >= slot && lastSlotHour < hour && globeSeen) {
        lastSlotHour = hour;
        retries = 0;
        retryAt = 0;
        globeSeen = globeOnScreen;
        seriesHour = hour;
        counted = false;
        return Ask::Noaa;
    }
    if (opening && (lastCheck == 0 || now - lastCheck >= (heldFrame ? 3600 : 60))) {
        globeSeen = globeOnScreen;
        seriesHour = hour;
        counted = false;
        return Ask::Noaa;
    }
    if (retryAt && now >= retryAt) {
        retryAt = 0;
        return Ask::Noaa;
    }
    return Ask::Nothing;
}

void Schedule::done(int64_t now, Ask asked, Outcome outcome, uint32_t frame) {
    lastCheck = now;
    if ((outcome == Outcome::New || outcome == Outcome::Stale) && frame > heldFrame) {
        heldFrame = frame;
        heldSource = asked == Ask::Eumetsat ? 2 : 1;
    }
    if (asked == Ask::Eumetsat) {
        fallbackDue = false;
        lastFallback = now;
        return;
    }
    if (asked != Ask::Noaa) return;
    if (outcome == Outcome::Same || outcome == Outcome::New) {
        failedHours = 0;
        lastFailHour = -1;
        retries = 0;
        retryAt = 0;
        return;
    }
    if (!counted && seriesHour != lastFailHour) {
        lastFailHour = seriesHour;
        ++failedHours;
    }
    counted = true;
    // A stale source isn't retried within the hour (it answered); a failure is.
    if (outcome == Outcome::Failed && retries < 4) retryAt = now + kRetrySeconds[retries++];
    else retryAt = 0;
    if (failedHours >= 3 && (lastFallback == 0 || now - lastFallback >= kFallbackEverySeconds)) fallbackDue = true;
}

}  // namespace clouds
