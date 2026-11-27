#include "ui/TimeText.h"

#include "clock_zone.h"

namespace timetext {
namespace {

// Seconds since 1970 of a broken-down time read as UTC (timegm(), which
// newlib lacks; mktime() would apply the C library's TZ).
int64_t asUtc(const struct tm &tm) {
    int y = tm.tm_year + 1900, m = tm.tm_mon + 1;
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int yoe = (int)(y - era * 400);
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + tm.tm_mday - 1;
    int64_t days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    return days * 86400 + tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
}

}  // namespace

String clock(time_t utc, int zone, bool seconds) {
    struct tm tm;
    const char *name;
    timeZoneLocal(utc, zone, tm, name);
    char out[24];
    if (seconds) {
        snprintf(out, sizeof out, "%02d:%02d:%02d %s", tm.tm_hour, tm.tm_min, tm.tm_sec, name);
    } else {
        snprintf(out, sizeof out, "%02d:%02d %s", tm.tm_hour, tm.tm_min, name);
    }
    return String(out);
}

String date(time_t utc, int zone) {
    struct tm tm;
    const char *name;
    timeZoneLocal(utc, zone, tm, name);
    char out[24];
    strftime(out, sizeof out, "%a %d %b", &tm);
    return String(out);
}

String zoneSummary(time_t utc, int zone) {
    struct tm tm;
    const char *name;
    timeZoneLocal(utc, zone, tm, name);
    long east = (long)((asUtc(tm) - (int64_t)utc) / 60);
    char out[32];
    long a = east < 0 ? -east : east;
    if (a % 60) {
        snprintf(out, sizeof out, "%s, UTC%c%ld:%02ld", name, east < 0 ? '-' : '+', a / 60, a % 60);
    } else {
        snprintf(out, sizeof out, "%s, UTC%c%ld", name, east < 0 ? '-' : '+', a / 60);
    }
    return String(out);
}

}  // namespace timetext
