// Copied from overhead (github.com/craigdianesmith-glitch/overhead-desktop, desktop @ 0af7c1b) include/clock_zone.h; changes: only the world zone table's functions kept (timeZoneAt, timeZoneFormat); timeZoneLocal() and timeZoneRule() added.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <time.h>

// The whole world's time zones, from timezone_table.inc (made by overhead's
// tools/gen_timezones.py; boundaries (c) OpenStreetMap contributors and
// timezone-boundary-builder, ODbL 1.0 - see docs/LICENSES.md). Worked out here
// rather than through the C library's TZ, which stays UTC.
//
// timeZoneAt(): the zone (lat, lon) is in - an index, the same for everywhere
// whose clocks agree all year round.
int timeZoneAt(double lat, double lon);
// The time in a zone, "22:47 CEST" or "06:12 +03", into `out` (16 bytes).
void timeZoneFormat(time_t utc, int zone, char *out, size_t size);
// The local time in a zone as a struct tm (its fields local, tm_isdst unset),
// and the zone's abbreviation then ("BST", "+03"; a static string).
void timeZoneLocal(time_t utc, int zone, struct tm &local, const char *&name);
// The zone's rules as a POSIX TZ string ("GMT0BST,M3.5.0/1,M10.5.0").
const char *timeZoneRule(int zone);
