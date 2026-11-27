// Copied from overhead (github.com/craigdianesmith-glitch/overhead-desktop, desktop @ 0af7c1b) src/clock_zone.cpp; changes: only the world table's timeZoneAt()/timeZoneFormat() kept - the fixed ClockZone list and clockZoneFor() (which needed regions_table.inc) removed; timeZoneLocal() and timeZoneRule() added.
#include "clock_zone.h"

#include <stdio.h>
#include <string.h>


namespace {

// The world's zones' clocks - see tools/gen_timezones.py: each a zone's
// offset and name in 2025 and its changes after, to 2037; then its rules.
struct ZoneChange {
    uint32_t at;   // seconds since 1970, UTC
    int16_t east;  // the offset after it, minutes east of UTC
    uint8_t name;  // and its name, in ZONE_NAMES
};
struct ZoneClock {
    int16_t east;  // in 2025
    uint8_t name;
    uint16_t first, count;  // its changes in ZONE_CHANGES
    const char *rule;       // a POSIX TZ string: its rules from 2037
};

#include "timezone_table.inc"

// Days since 1970-01-01 of a date in the Gregorian calendar.
int64_t daysFromCivil(int y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int yoe = (int)(y - era * 400);
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

// 1970-01-01 was a Thursday; Sunday is 0.
int weekday(int64_t days) { return (int)(((days + 4) % 7 + 7) % 7); }

// The day, as days since 1970, of the month's `week`th weekday `day` -
// Sunday 0 - or, for week 5, its last.
int64_t weekdayIn(int y, int m, int week, int day) {
    if (week >= 5) {
        int64_t last = daysFromCivil(m == 12 ? y + 1 : y, m == 12 ? 1 : m + 1, 1) - 1;
        return last - ((weekday(last) - day + 7) % 7);
    }
    int64_t first = daysFromCivil(y, m, 1);
    return first + (day - weekday(first) + 7) % 7 + 7 * (week - 1);
}

// A zone's rules from its POSIX TZ string, "CET-1CEST,M3.5.0,M10.5.0/3":
// the names and offsets of its standard time and - if it has one - its
// summer time, and the day and time each starts.
struct Posix {
    char name[2][8];  // standard, summer
    int east[2];      // seconds east of UTC
    bool summer;
    struct When {
        char kind;  // 'M': a month's nth weekday; 'J': a day 1-365, February 29th never; 'D': a day 0-365
        int month, week, day, seconds;
    } begins, ends;
};

const char *number(const char *s, int &n) {
    n = 0;
    while (*s >= '0' && *s <= '9') {
        n = n * 10 + (*s++ - '0');
    }
    return s;
}

// A name: letters, or anything between < and >, as "<+03>".
const char *name(const char *s, char *out) {
    int n = 0;
    bool quoted = *s == '<';
    s += quoted;
    for (; *s != 0 && (quoted ? *s != '>' : ((*s | 32) >= 'a' && (*s | 32) <= 'z')); s++) {
        if (n < 7) {
            out[n++] = *s;
        }
    }
    out[n] = 0;
    return s + (quoted && *s == '>');
}

// [+-]hh[:mm[:ss]], in seconds.
const char *clock(const char *s, int &seconds) {
    int sign = *s == '-' ? -1 : 1, h, m = 0, sec = 0;
    s += *s == '-' || *s == '+';
    s = number(s, h);
    if (*s == ':') {
        s = number(s + 1, m);
    }
    if (*s == ':') {
        s = number(s + 1, sec);
    }
    seconds = sign * (h * 3600 + m * 60 + sec);
    return s;
}

const char *when(const char *s, Posix::When &w) {
    w = {'D', 0, 0, 0, 7200};
    if (*s == 'M') {
        w.kind = 'M';
        s = number(s + 1, w.month);
        s = number(s + (*s == '.'), w.week);
        s = number(s + (*s == '.'), w.day);
    } else {
        w.kind = *s == 'J' ? 'J' : 'D';
        s = number(s + (*s == 'J'), w.day);
    }
    if (*s == '/') {
        s = clock(s + 1, w.seconds);
    }
    return s;
}

void parse(const char *s, Posix &p) {
    p = {};
    int west;
    s = clock(name(s, p.name[0]), west);
    p.east[0] = -west;  // POSIX counts west of UTC
    p.summer = *s != 0 && *s != ',';
    if (!p.summer) {
        return;
    }
    s = name(s, p.name[1]);
    p.east[1] = p.east[0] + 3600;
    if (*s != 0 && *s != ',') {
        s = clock(s, west);
        p.east[1] = -west;
    }
    if (*s == ',') {
        s = when(s + 1, p.begins);
    }
    if (*s == ',') {
        when(s + 1, p.ends);
    }
}

int64_t dayOf(const Posix::When &w, int year) {
    if (w.kind == 'M') {
        return weekdayIn(year, w.month, w.week, w.day);
    }
    int64_t jan1 = daysFromCivil(year, 1, 1);
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return w.kind == 'J' ? jan1 + w.day - 1 + (leap && w.day >= 60) : jan1 + w.day;
}

// Whether it is summer time there at `utc`: from its start, at standard
// time's hour, to its end, at summer time's - the other way round across
// the new year south of the equator.
bool inSummer(const Posix &p, time_t utc) {
    if (!p.summer) {
        return false;
    }
    time_t standard = utc + p.east[0];
    struct tm tm;
    gmtime_r(&standard, &tm);
    int year = tm.tm_year + 1900;
    int64_t t = (int64_t)utc, start = dayOf(p.begins, year) * 86400 + p.begins.seconds - p.east[0],
            end = dayOf(p.ends, year) * 86400 + p.ends.seconds - p.east[1];
    return start < end ? t >= start && t < end : !(t >= end && t < start);
}

}  // namespace

int timeZoneAt(double lat, double lon) {
    int row = (int)((90 - lat) / ZONE_STEP), col = (int)((lon + 180) / ZONE_STEP);
    row = row < 0 ? 0 : row >= ZONE_ROWS ? ZONE_ROWS - 1 : row;
    col = ((col % ZONE_COLS) + ZONE_COLS) % ZONE_COLS;
    const uint8_t *p = ZONE_RUNS + ZONE_ROW_AT[row], *end = ZONE_RUNS + ZONE_ROW_AT[row + 1];
    for (int at = 0; p < end;) {
        int length = *p++;
        if (length & 0x80) {
            length = (length & 0x7F) << 8 | *p++;
        }
        int rule = *p++;
        if (col < (at += length)) {
            return rule;
        }
    }
    return 0;
}

void timeZoneLocal(time_t utc, int zone, struct tm &local, const char *&name) {
    constexpr int CLOCKS = (int)(sizeof ZONE_CLOCKS / sizeof ZONE_CLOCKS[0]);
    const ZoneClock &z = ZONE_CLOCKS[zone >= 0 && zone < CLOCKS ? zone : 0];
    int east;  // seconds
    if ((int64_t)utc >= ZONE_UNTIL) {
        // Past the changes the table has: by its rules. The name is kept in
        // a static, as the table's are static.
        static char ruleName[8];
        Posix p;
        parse(z.rule, p);
        bool summer = inSummer(p, utc);
        east = p.east[summer];
        memcpy(ruleName, p.name[summer], sizeof ruleName);
        name = ruleName;
    } else {
        east = z.east * 60;
        name = ZONE_NAMES[z.name];
        for (int i = z.first; i < z.first + z.count && (int64_t)ZONE_CHANGES[i].at <= (int64_t)utc; i++) {
            east = ZONE_CHANGES[i].east * 60;
            name = ZONE_NAMES[ZONE_CHANGES[i].name];
        }
    }
    time_t t = utc + east;
    gmtime_r(&t, &local);
}

void timeZoneFormat(time_t utc, int zone, char *out, size_t size) {
    struct tm tm;
    const char *name;
    timeZoneLocal(utc, zone, tm, name);
    snprintf(out, size, "%02d:%02d %s", tm.tm_hour, tm.tm_min, name);
}

const char *timeZoneRule(int zone) {
    constexpr int CLOCKS = (int)(sizeof ZONE_CLOCKS / sizeof ZONE_CLOCKS[0]);
    return ZONE_CLOCKS[zone >= 0 && zone < CLOCKS ? zone : 0].rule;
}
