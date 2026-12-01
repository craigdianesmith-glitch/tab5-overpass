// The location's time zone (lib/overhead_shared clock_zone): every screen and the alerts work
// the clock out afresh from AppState::location() with timeZoneAt(), so a new location must give
// the new place's clock - its offset, its name, and its summer time - and an old one's comes back
// unchanged. clock_zone is plain C++, but overhead_shared as a whole needs Arduino (the native
// env ignores it), so its source is compiled in here.
#include <unity.h>

#include "../../lib/overhead_shared/src/clock_zone.cpp"

void setUp() {}
void tearDown() {}

namespace {

constexpr time_t kWinter = 1795905000;  // 28 Nov 2026, 22:30 UTC
constexpr time_t kSummer = 1782907200;  // 1 Jul 2026, 12:00 UTC
constexpr time_t kRules = 2225563200;   // 10 Jul 2040, 20:00 UTC: past the table, by its rules

struct Place {
    const char *name;
    double lat, lon;
    const char *winter, *summer;  // the clock at kWinter and kSummer
};

const Place kPlaces[] = {
    {"Glasgow", 55.8642, -4.2518, "22:30 GMT", "13:00 BST"},
    {"Paris", 48.8566, 2.3522, "23:30 CET", "14:00 CEST"},
    {"New York", 40.7128, -74.0060, "17:30 EST", "08:00 EDT"},
    {"Mumbai", 19.0760, 72.8777, "04:00 IST", "17:30 IST"},         // +5:30, the next day
    {"Kathmandu", 27.7172, 85.3240, "04:15 +0545", "17:45 +0545"},  // +5:45
    {"Adelaide", -34.9285, 138.6007, "09:00 ACDT", "21:30 ACST"},   // summer in November
    {"Auckland", -36.8485, 174.7633, "11:30 NZDT", "00:00 NZST"},
    {"Honolulu", 21.3069, -157.8583, "12:30 HST", "02:00 HST"},     // no summer time
    {"Reykjavik", 64.1466, -21.9426, "22:30 GMT", "12:00 GMT"},     // GMT all year
};


}  // namespace

static void clockText(char *out, double lat, double lon, time_t t) {
    timeZoneFormat(t, timeZoneAt(lat, lon), out, 16);
}

static void each_place_shows_its_own_clock() {
    char got[16];
    for (const Place &p : kPlaces) {
        clockText(got, p.lat, p.lon, kWinter);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(p.winter, got, p.name);
        clockText(got, p.lat, p.lon, kSummer);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(p.summer, got, p.name);
    }
}

// Moving from place to place and back: each move gives that place's clock, and nothing of the
// one before stays (timeZoneAt keeps no state; this pins that down).
static void a_location_change_changes_the_clock() {
    char got[16];
    const int n = (int)(sizeof kPlaces / sizeof kPlaces[0]);
    for (int round = 0; round < 2; round++) {
        for (int i = 0; i < n; i++) {
            const Place &p = kPlaces[(i * 4 + round) % n];  // a jumbled order, different each round
            clockText(got, p.lat, p.lon, kWinter);
            TEST_ASSERT_EQUAL_STRING_MESSAGE(p.winter, got, p.name);
        }
    }
    // Glasgow to Paris is a different zone; Glasgow to London isn't.
    TEST_ASSERT_NOT_EQUAL(timeZoneAt(55.8642, -4.2518), timeZoneAt(48.8566, 2.3522));
    TEST_ASSERT_EQUAL(timeZoneAt(55.8642, -4.2518), timeZoneAt(51.5074, -0.1278));
}

// The local struct tm (what the alerts' quiet hours read) agrees with the formatted clock, date
// included: Mumbai at 22:30 UTC on the 28th is 04:00 on the 29th.
static void local_time_carries_the_date() {
    struct tm tm;
    const char *name;
    timeZoneLocal(kWinter, timeZoneAt(19.0760, 72.8777), tm, name);
    TEST_ASSERT_EQUAL(29, tm.tm_mday);
    TEST_ASSERT_EQUAL(4, tm.tm_hour);
    TEST_ASSERT_EQUAL(0, tm.tm_min);
    TEST_ASSERT_EQUAL_STRING("IST", name);
    timeZoneLocal(kWinter, timeZoneAt(21.3069, -157.8583), tm, name);  // Honolulu: still the 28th
    TEST_ASSERT_EQUAL(28, tm.tm_mday);
    TEST_ASSERT_EQUAL(12, tm.tm_hour);
}

// Past 2037 the clock comes from the zone's POSIX rules, not the table: summer time still holds.
static void past_the_table_by_the_rules() {
    char got[16];
    clockText(got, 55.8642, -4.2518, kRules);
    TEST_ASSERT_EQUAL_STRING("21:00 BST", got);
    clockText(got, 40.7128, -74.0060, kRules);
    TEST_ASSERT_EQUAL_STRING("16:00 EDT", got);
    clockText(got, -36.8485, 174.7633, kRules);
    TEST_ASSERT_EQUAL_STRING("08:00 NZST", got);
    TEST_ASSERT_EQUAL_STRING("GMT0BST,M3.5.0/1,M10.5.0", timeZoneRule(timeZoneAt(55.8642, -4.2518)));
}

// The edges of the grid: the poles and both sides of the date line give a zone, not a stray read.
static void the_grid_edges_are_safe() {
    char got[16];
    clockText(got, 90, 0, kWinter);
    TEST_ASSERT_EQUAL_STRING("22:30 GMT", got);
    clockText(got, -90, 0, kWinter);  // the South Pole keeps New Zealand's time
    TEST_ASSERT_EQUAL_STRING("11:30 NZDT", got);
    clockText(got, 0, 180, kWinter);
    TEST_ASSERT_EQUAL_STRING("10:30 +12", got);
    clockText(got, 0, -180, kWinter);
    TEST_ASSERT_EQUAL_STRING("10:30 -12", got);
    // Out of range (a bad saved setting) still lands in the table.
    TEST_ASSERT_TRUE(timeZoneAt(95, 0) >= 0);
    TEST_ASSERT_TRUE(timeZoneAt(-95, 400) >= 0);
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(each_place_shows_its_own_clock);
    RUN_TEST(a_location_change_changes_the_clock);
    RUN_TEST(local_time_carries_the_date);
    RUN_TEST(past_the_table_by_the_rules);
    RUN_TEST(the_grid_edges_are_safe);
    return UNITY_END();
}
