// Smoke test: the native environment builds lib/astro and runs a Unity test.
#include <unity.h>

#include "astro.h"

void setUp() {}
void tearDown() {}

static void unix_epoch_is_jd_2440587_5() { TEST_ASSERT_EQUAL_DOUBLE(2440587.5, astro::jdFromUnix(0)); }

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(unix_epoch_is_jd_2440587_5);
    return UNITY_END();
}
