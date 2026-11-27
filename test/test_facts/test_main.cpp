// Host unit tests for lib/facts, the offline facts pack (DESIGN.md 5.6, 7.3):
//   ~/.platformio/penv/bin/pio test -e native
// The ISS, Hubble and Tiangong found with sensible facts, a rocket body described from its
// launch, unknown numbers not found, the table sorted and its strings sane, and the flash budget.
#include <unity.h>

#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "facts.h"

void setUp() {}
void tearDown() {}

static bool contains(const char* s, const char* part) { return s && std::strstr(s, part) != nullptr; }

void iss_found() {
    const facts::Facts* f = facts::find(25544);
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_UINT32(25544, f->norad);
    TEST_ASSERT_EQUAL_UINT32(25271, f->qid);  // the station, not its Zarya module (Q331785)
    TEST_ASSERT_EQUAL_STRING("International Space Station", f->name);
    TEST_ASSERT_TRUE(contains(f->operatorName, "NASA"));
    TEST_ASSERT_TRUE(contains(f->operatorName, "ESA"));
    TEST_ASSERT_EQUAL_STRING("1998-11-20", f->launchDate);  // Zarya's launch
    TEST_ASSERT_TRUE(f->massKg > 300000.0f && f->massKg < 500000.0f);
    TEST_ASSERT_TRUE(f->areaM2 > 1000.0f);
    TEST_ASSERT_EQUAL_UINT8(facts::AreaDimensions, f->areaQuality);
    TEST_ASSERT_TRUE(f->storyLine[0] != '\0');
    TEST_ASSERT_TRUE(contains(f->source, "Wikidata Q25271"));
}

void hubble_found() {
    const facts::Facts* f = facts::find(20580);
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_UINT32(2513, f->qid);
    TEST_ASSERT_EQUAL_STRING("Hubble Space Telescope", f->name);
    TEST_ASSERT_EQUAL_STRING("1990-04-24", f->launchDate);
    TEST_ASSERT_EQUAL_STRING("Space Shuttle", f->launchVehicle);
    // 13.25 m long, 4.2 m across (the spacecraft's diameter, not its mirrors').
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 13.25f, f->lengthM);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 4.2f, f->diameterM);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 13.25f * 4.2f, f->areaM2);
    TEST_ASSERT_EQUAL_STRING("Named after Edwin Hubble", f->storyLine);
}

void tiangong_found() {
    const facts::Facts* f = facts::find(48274);
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_TRUE(contains(f->name, "Tiangong"));
    TEST_ASSERT_EQUAL_STRING("2021-04-29", f->launchDate);  // Tianhe's launch
    TEST_ASSERT_TRUE(contains(f->launchVehicle, "Long March 5B"));
}

void rocket_body_has_its_launch() {
    // SL-16 R/B 1987-027B, the Zenit-2 stage from the launch of Cosmos 1833 (1987-027A).
    const facts::Facts* f = facts::find(17590);
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_STRING("rocket body", f->kind);
    TEST_ASSERT_EQUAL_STRING("Upper stage of the Zenit-2 that launched Cosmos 1833 on 18 March 1987",
                             f->description);
    TEST_ASSERT_EQUAL_STRING("1987-03-18", f->launchDate);
    TEST_ASSERT_EQUAL_UINT32(0, f->qid);
    // Every rocket body says what it is.
    int rocketBodies = 0, withLaunch = 0;
    for (size_t i = 0; i < facts::count(); ++i) {
        const facts::Facts& r = facts::at(i);
        if (std::strcmp(r.kind, "rocket body") != 0) continue;
        ++rocketBodies;
        TEST_ASSERT_TRUE(std::strncmp(r.description, "Upper stage of ", 15) == 0);
        if (std::strncmp(r.description, "Upper stage of the ", 19) == 0) ++withLaunch;
    }
    char msg[96];
    std::snprintf(msg, sizeof msg, "%d rocket bodies, %d with their launch", rocketBodies, withLaunch);
    TEST_MESSAGE(msg);
    TEST_ASSERT_TRUE(rocketBodies > 50);
    TEST_ASSERT_TRUE(withLaunch > rocketBodies * 3 / 4);
}

void unknown_numbers_not_found() {
    TEST_ASSERT_NULL(facts::find(0));
    TEST_ASSERT_NULL(facts::find(1));
    TEST_ASSERT_NULL(facts::find(25543));
    TEST_ASSERT_NULL(facts::find(25545));
    TEST_ASSERT_NULL(facts::find(999999999u));
    TEST_ASSERT_NULL(facts::find(0xFFFFFFFFu));
}

// Valid UTF-8 with no control characters, and short enough for one line where it should be.
static bool validText(const char* s, size_t maxLen) {
    if (!s) return false;
    const size_t n = std::strlen(s);
    if (n > maxLen) return false;
    for (size_t i = 0; i < n;) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        int extra = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (extra < 0 || (c < 0x20)) return false;
        for (int k = 1; k <= extra; ++k)
            if (i + k >= n || (static_cast<unsigned char>(s[i + k]) >> 6) != 2) return false;
        i += extra + 1;
    }
    return true;
}

static bool isoDate(const char* s) {
    const size_t n = std::strlen(s);
    if (n == 0) return true;
    if (n != 4 && n != 7 && n != 10) return false;
    for (size_t i = 0; i < n; ++i) {
        if (i == 4 || i == 7) {
            if (s[i] != '-') return false;
        } else if (s[i] < '0' || s[i] > '9') {
            return false;
        }
    }
    return true;
}

void table_sorted_and_strings_valid() {
    TEST_ASSERT_TRUE(facts::count() >= 150);
    for (size_t i = 0; i < facts::count(); ++i) {
        const facts::Facts& f = facts::at(i);
        if (i) TEST_ASSERT_TRUE(facts::at(i - 1).norad < f.norad);
        TEST_ASSERT_EQUAL_PTR(&f, facts::find(f.norad));
        for (const char* s : {f.name, f.kind, f.description, f.operatorName, f.country, f.manufacturer,
                              f.launchVehicle, f.launchSite, f.areaMethod, f.source})
            TEST_ASSERT_TRUE_MESSAGE(validText(s, 200), f.name);
        TEST_ASSERT_TRUE(validText(f.storyLine, 80));
        TEST_ASSERT_TRUE(isoDate(f.launchDate));
        TEST_ASSERT_TRUE(isoDate(f.endDate));
        TEST_ASSERT_TRUE(f.source[0] != '\0' || f.description[0] == '\0');
        TEST_ASSERT_TRUE(f.massKg >= 0 && f.areaM2 >= 0);
        TEST_ASSERT_TRUE(f.areaQuality <= facts::AreaStageTable);
        TEST_ASSERT_EQUAL(f.areaQuality == facts::AreaNone, f.areaM2 == 0.0f);
        TEST_ASSERT_EQUAL(f.areaQuality == facts::AreaNone, f.areaMethod[0] == '\0');
    }
}

// DESIGN.md 9: the facts pack under 64 KB of flash (on the host, with 8-byte pointers).
void data_within_budget() {
    char msg[96];
    std::snprintf(msg, sizeof msg, "%u objects, %u bytes", static_cast<unsigned>(facts::count()),
                  static_cast<unsigned>(facts::dataBytes()));
    TEST_MESSAGE(msg);
    TEST_ASSERT_TRUE(facts::dataBytes() < 64 * 1024);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(iss_found);
    RUN_TEST(hubble_found);
    RUN_TEST(tiangong_found);
    RUN_TEST(rocket_body_has_its_launch);
    RUN_TEST(unknown_numbers_not_found);
    RUN_TEST(table_sorted_and_strings_valid);
    RUN_TEST(data_within_budget);
    return UNITY_END();
}
