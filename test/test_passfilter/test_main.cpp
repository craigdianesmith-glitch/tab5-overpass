// Host unit tests for the home screen's pass filter (lib/passfilter):
//   ~/.platformio/penv/bin/pio test -e native -f test_passfilter
// The brightness range (inclusive ends, either end alone, unknown brightness left out only while
// a limit is on), the name (any case, any part, with the range), and the steppers (their start
// values, the range's ends, min never above max).
#include <unity.h>

#include <cmath>
#include <cstring>

#include "pass_filter.h"

using namespace passfilter;

void setUp() {}
void tearDown() {}

namespace {

void test_no_filter_keeps_everything() {
    Filter f;
    TEST_ASSERT_FALSE(f.active());
    TEST_ASSERT_TRUE(matches(f, "ISS (ZARYA)", -3.5f));
    TEST_ASSERT_TRUE(matches(f, "COSMOS 1408 DEB", 6.0f));
    TEST_ASSERT_TRUE(matches(f, "SL-16 R/B", NAN));
}

void test_range_is_inclusive() {
    Filter f;
    f.minMag = -2.0f;
    f.maxMag = 2.0f;
    TEST_ASSERT_TRUE(matches(f, "A", -2.0f));
    TEST_ASSERT_TRUE(matches(f, "A", 0.3f));
    TEST_ASSERT_TRUE(matches(f, "A", 2.0f));
    TEST_ASSERT_FALSE(matches(f, "A", -2.1f));
    TEST_ASSERT_FALSE(matches(f, "A", 2.1f));
}

void test_either_end_alone() {
    Filter f;
    f.maxMag = 1.0f;  // brighter than 1 only
    TEST_ASSERT_TRUE(matches(f, "A", -4.0f));
    TEST_ASSERT_FALSE(matches(f, "A", 1.5f));
    Filter g;
    g.minMag = 1.0f;  // the faint ones only
    TEST_ASSERT_FALSE(matches(g, "A", -4.0f));
    TEST_ASSERT_TRUE(matches(g, "A", 4.0f));
}

void test_unknown_brightness() {
    Filter f;
    TEST_ASSERT_TRUE(matches(f, "A", NAN));
    f.maxMag = 3.0f;
    TEST_ASSERT_FALSE(matches(f, "A", NAN));
    Filter g;
    setName(g, "zarya");
    TEST_ASSERT_TRUE(matches(g, "ISS (ZARYA)", NAN));  // the name alone doesn't need it
}

void test_name_any_case_any_part() {
    Filter f;
    setName(f, "iss");
    TEST_ASSERT_TRUE(matches(f, "ISS (ZARYA)", 0));
    setName(f, "Zarya)");
    TEST_ASSERT_TRUE(matches(f, "ISS (ZARYA)", 0));
    setName(f, "starlink");
    TEST_ASSERT_FALSE(matches(f, "ISS (ZARYA)", 0));
    TEST_ASSERT_TRUE(matches(f, "STARLINK-1007", 0));
    setName(f, "ISS (ZARYA) AND MORE");  // longer than the name
    TEST_ASSERT_FALSE(matches(f, "ISS (ZARYA)", 0));
    TEST_ASSERT_TRUE(nameContains("ANY", ""));
    TEST_ASSERT_FALSE(nameContains(nullptr, "A"));
}

void test_name_and_range_together() {
    Filter f;
    setName(f, "starlink");
    f.maxMag = 3.0f;
    TEST_ASSERT_TRUE(matches(f, "STARLINK-1007", 2.5f));
    TEST_ASSERT_FALSE(matches(f, "STARLINK-1007", 4.0f));
    TEST_ASSERT_FALSE(matches(f, "CSS (TIANHE)", 2.5f));
}

void test_name_is_capped() {
    Filter f;
    setName(f, "0123456789012345678901234567890123456789");
    TEST_ASSERT_EQUAL_UINT(kMaxName, std::strlen(f.name));
    setName(f, nullptr);
    TEST_ASSERT_EQUAL_STRING("", f.name);
}

void test_steppers_start_and_step() {
    Filter f;
    stepMin(f, +1);  // off -> its start, whichever way
    TEST_ASSERT_EQUAL_FLOAT(kMinStart, f.minMag);
    stepMin(f, +1);
    TEST_ASSERT_EQUAL_FLOAT(kMinStart + kStep, f.minMag);
    stepMax(f, -1);
    TEST_ASSERT_EQUAL_FLOAT(kMaxStart, f.maxMag);
    stepMax(f, -1);
    TEST_ASSERT_EQUAL_FLOAT(kMaxStart - kStep, f.maxMag);
}

void test_steppers_clamp_to_range() {
    Filter f;
    f.minMag = kLowest;
    stepMin(f, -1);
    TEST_ASSERT_EQUAL_FLOAT(kLowest, f.minMag);
    f.maxMag = kHighest;
    stepMax(f, +1);
    TEST_ASSERT_EQUAL_FLOAT(kHighest, f.maxMag);
    for (int i = 0; i < 100; ++i) stepMax(f, -1);
    TEST_ASSERT_EQUAL_FLOAT(kLowest, f.maxMag);
}

void test_min_never_above_max() {
    Filter f;
    f.minMag = 1.0f;
    f.maxMag = 1.5f;
    stepMin(f, +1);
    stepMin(f, +1);  // 2.0 pushes max up with it
    TEST_ASSERT_EQUAL_FLOAT(2.0f, f.minMag);
    TEST_ASSERT_EQUAL_FLOAT(2.0f, f.maxMag);
    stepMax(f, -1);  // 1.5 pulls min down with it
    TEST_ASSERT_EQUAL_FLOAT(1.5f, f.minMag);
    TEST_ASSERT_EQUAL_FLOAT(1.5f, f.maxMag);
    Filter g;
    g.maxMag = -3.0f;
    stepMin(g, +1);  // switched on at -2, above the max: the max follows
    TEST_ASSERT_EQUAL_FLOAT(kMinStart, g.minMag);
    TEST_ASSERT_EQUAL_FLOAT(kMinStart, g.maxMag);
}

void test_clear() {
    Filter f;
    f.minMag = 0;
    f.maxMag = 2;
    setName(f, "iss");
    TEST_ASSERT_TRUE(f.active());
    clear(f);
    TEST_ASSERT_FALSE(f.active());
    TEST_ASSERT_TRUE(std::isnan(f.minMag) && std::isnan(f.maxMag));
}

}  // namespace

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_no_filter_keeps_everything);
    RUN_TEST(test_range_is_inclusive);
    RUN_TEST(test_either_end_alone);
    RUN_TEST(test_unknown_brightness);
    RUN_TEST(test_name_any_case_any_part);
    RUN_TEST(test_name_and_range_together);
    RUN_TEST(test_name_is_capped);
    RUN_TEST(test_steppers_start_and_step);
    RUN_TEST(test_steppers_clamp_to_range);
    RUN_TEST(test_min_never_above_max);
    RUN_TEST(test_clear);
    return UNITY_END();
}
