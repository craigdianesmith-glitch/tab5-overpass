// Local time for display, from the time zone at the observer's location
// (lib/overhead_shared clock_zone: overhead's world zone table). The C
// library's TZ stays UTC, as in overhead.
#pragma once

#include <Arduino.h>
#include <time.h>

namespace timetext {

// "14:32:05 GMT"
String clock(time_t utc, int zone, bool seconds = true);
// "Fri 27 Nov"
String date(time_t utc, int zone);
// "GMT, UTC+0" / "CEST, UTC+2" / "+0530, UTC+5:30"
String zoneSummary(time_t utc, int zone);

}  // namespace timetext
