// The light-pollution map (lib/lightmap, made by tools/gen_bortle.py): the table is whole, and a
// location gives its sky's Bortle class - within one of a well-known site's, as the tool's
// calibration claims - so moving from a city to a dark-sky park changes the class the passes are
// judged against.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unity.h>

#include "bortle_map.h"

namespace table {
#include "bortle_table.inc"
}

void setUp() {}
void tearDown() {}

namespace {

struct Site {
    const char *name;
    double lat, lon;
    int bortle;  // as known (tools/gen_bortle.py SITES)
};

// tools/gen_bortle.py's calibration sites.
const Site kSites[] = {
    {"Manhattan", 40.758, -73.985, 9}, {"London", 51.507, -0.128, 9}, {"Paris", 48.857, 2.352, 9},
    {"Tokyo", 35.69, 139.70, 9}, {"Hong Kong", 22.28, 114.16, 9}, {"Las Vegas", 36.11, -115.17, 9},
    {"Glasgow", 55.861, -4.252, 8}, {"Edinburgh", 55.953, -3.189, 8}, {"Manchester", 53.48, -2.24, 8},
    {"Croydon", 51.372, -0.099, 7}, {"Reading", 51.454, -0.973, 7}, {"Paisley", 55.846, -4.424, 7},
    {"Stirling", 56.117, -3.937, 6}, {"Inverness", 57.477, -4.224, 6},
    {"Flagstaff", 35.198, -111.651, 5}, {"Oban", 56.415, -5.472, 5},
    {"Cotswolds", 51.85, -1.80, 4}, {"Lake District", 54.45, -3.08, 4},
    {"Exmoor", 51.16, -3.59, 3}, {"Brecon Beacons", 51.88, -3.43, 3},
    {"Galloway Forest", 55.10, -4.40, 2}, {"Kielder", 55.232, -2.616, 2}, {"Cherry Springs", 41.66, -77.82, 2},
    {"Death Valley", 36.23, -116.77, 2}, {"Mauna Kea", 19.82, -155.47, 2}, {"Mackenzie Basin", -43.99, 170.46, 2},
    {"Coll", 56.63, -6.55, 2},
    {"NamibRand", -24.95, 16.0, 1}, {"Paranal", -24.63, -70.40, 1}, {"Big Bend", 29.27, -103.30, 1},
    {"Sahara", 23.0, 12.0, 1},
};

}  // namespace

// Every row's runs cover its 3600 columns exactly, with classes 1..9, and end where the next begins.
static void the_table_is_whole() {
    using namespace table;
    TEST_ASSERT_EQUAL(BORTLE_ROWS + 1, (int)(sizeof BORTLE_ROW_AT / sizeof BORTLE_ROW_AT[0]));
    TEST_ASSERT_EQUAL((uint32_t)sizeof BORTLE_RUNS, BORTLE_ROW_AT[BORTLE_ROWS]);
    int seen[10] = {};
    for (int r = 0; r < BORTLE_ROWS; r++) {
        const uint8_t *p = BORTLE_RUNS + BORTLE_ROW_AT[r], *end = BORTLE_RUNS + BORTLE_ROW_AT[r + 1];
        int cols = 0;
        while (p < end) {
            const int b = 1 + (*p >> 4);
            int n = *p++ & 0x0F;
            if (n == 0) {
                n = p[0] | p[1] << 8;
                p += 2;
            }
            TEST_ASSERT_TRUE(b >= 1 && b <= 9);
            TEST_ASSERT_TRUE(n > 0);
            seen[b]++;
            cols += n;
        }
        TEST_ASSERT_TRUE(p == end);
        TEST_ASSERT_EQUAL(BORTLE_COLS, cols);
    }
    for (int b = 1; b <= 9; b++) TEST_ASSERT_TRUE_MESSAGE(seen[b] > 0, "every class somewhere");
}

// The calibration's claim: within one class of every site but Hong Kong (Central on the water's
// edge, its glow spread over the harbour: 7, two off - see tools/gen_bortle.py).
static void known_sites_within_a_class() {
    for (const Site &s : kSites) {
        const int got = lightmap::bortleAt(s.lat, s.lon);
        const int off = abs(got - s.bortle);
        char msg[64];
        snprintf(msg, sizeof msg, "%s: %d, known %d", s.name, got, s.bortle);
        TEST_ASSERT_TRUE_MESSAGE(off <= (strcmp(s.name, "Hong Kong") ? 1 : 2), msg);
    }
}

// What a move does: Glasgow to Galloway Forest is city to rural; London to the Sahara, 9 to 1.
static void a_location_change_changes_the_class() {
    TEST_ASSERT_TRUE(lightmap::bortleAt(55.861, -4.252) >= 7);
    TEST_ASSERT_TRUE(lightmap::bortleAt(55.10, -4.40) <= 3);
    TEST_ASSERT_EQUAL(9, lightmap::bortleAt(51.507, -0.128));
    TEST_ASSERT_EQUAL(1, lightmap::bortleAt(23.0, 12.0));
    TEST_ASSERT_EQUAL(9, lightmap::bortleAt(51.507, -0.128));  // and back: nothing kept
    // The mid-ocean and the ice are dark.
    TEST_ASSERT_EQUAL(1, lightmap::bortleAt(-30.0, -120.0));  // South Pacific
    TEST_ASSERT_EQUAL(1, lightmap::bortleAt(-80.0, 30.0));    // Antarctica
}

// Edges: the poles, the date line both ways, out of range, and NaN (a suburban 5).
static void edges_are_safe() {
    TEST_ASSERT_EQUAL(1, lightmap::bortleAt(90, 0));
    TEST_ASSERT_EQUAL(1, lightmap::bortleAt(-90, 0));
    TEST_ASSERT_EQUAL(lightmap::bortleAt(0, -180), lightmap::bortleAt(0, 180));
    TEST_ASSERT_EQUAL(lightmap::bortleAt(51.507, -0.128), lightmap::bortleAt(51.507, 359.872));
    TEST_ASSERT_EQUAL(1, lightmap::bortleAt(95, 0));
    TEST_ASSERT_EQUAL(5, lightmap::bortleAt(NAN, 0));
    TEST_ASSERT_EQUAL(5, lightmap::bortleAt(0, NAN));
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(the_table_is_whole);
    RUN_TEST(known_sites_within_a_class);
    RUN_TEST(a_location_change_changes_the_class);
    RUN_TEST(edges_are_safe);
    return UNITY_END();
}
