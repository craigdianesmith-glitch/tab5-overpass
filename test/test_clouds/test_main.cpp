// Host unit tests for lib/clouds, live clouds' data side (docs/CLOUDS.md 4, 5):
//   ~/.platformio/penv/bin/pio test -e native -f test_clouds
// The PNG decode on small synthetic files (every colour type, filter and deflate block type, IDATs
// split; their grey is Pillow's, checked when tools/clouds_fixture.py made them) and on broken
// ones; the whole build on a real NOAA GMGSI frame (fixture/frame.png, 1024 x 512, its pixels
// doubled to the 2048 x 1024 the device asks for) against tools/clouds_fetch.py's results for the
// same input (fixture/ref.bin.z), within the tolerance below; the map's header and CRC; the frame
// time from the server's Warning header; the fetch schedule.
//
// With CLOUDS_FRAME=a 2048 x 1024 PNG and CLOUDS_REF=the clouds.bin clouds_fetch.py --png made from
// it (and CLOUDS_SOURCE=2 for a EUMETView frame), the whole of both levels is compared as well.
#include <unity.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "clouds.h"
#include "clouds_inflate.h"
#include "clouds_schedule.h"

using namespace clouds;

void setUp() {}
void tearDown() {}

static const char *kDir = "test/test_clouds/fixture/";

static std::vector<uint8_t> readFile(const std::string &path) {
    std::vector<uint8_t> v;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return v;
    fseek(f, 0, SEEK_END);
    v.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    if (fread(v.data(), 1, v.size(), f) != v.size()) v.clear();
    fclose(f);
    return v;
}

using Clock = std::chrono::steady_clock;
static double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

// --- PNG ----------------------------------------------------------------------------------------
// tools/clouds_fixture.py's synth() and alpha().
static int synth(int x, int y, int c) { return (x * (3 + c) + y * (5 + 2 * c) + ((x ^ y) & 15) * 9) & 255; }
static bool alpha0(int x, int y) { return (x + y) % 7 == 0; }
static int luma(int r, int g, int b) { return (r * 19595 + g * 38470 + b * 7471 + 0x8000) >> 16; }

static int expected(int type, int x, int y) {
    int v[3] = {synth(x, y, 0), synth(x, y, 1), synth(x, y, 2)};
    if (type == 3) v[1] = (v[0] * 3) & 255, v[2] = 255 - v[0], v[0] = v[0];
    if ((type == 4 || type == 6) && alpha0(x, y)) return 255;
    return (type == 0 || type == 4) ? v[0] : luma(v[0], v[1], v[2]);
}

static void checkSynthetic(const char *name, int type) {
    const std::vector<uint8_t> png = readFile(std::string(kDir) + name);
    TEST_ASSERT_TRUE_MESSAGE(!png.empty(), name);
    int w, h;
    TEST_ASSERT_TRUE(pngSize(png.data(), png.size(), w, h));
    TEST_ASSERT_EQUAL(64, w);
    TEST_ASSERT_EQUAL(32, h);
    std::vector<uint8_t> grey(pngGreyBytes(w, h));
    const char *err = decodePng(png.data(), png.size(), grey.data(), w, h);
    TEST_ASSERT_NULL_MESSAGE(err, err ? err : name);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (grey[(size_t)y * w + x] != expected(type, x, y)) {
                char m[96];
                snprintf(m, sizeof m, "%s: pixel (%d, %d) is %d, not %d", name, x, y, grey[(size_t)y * w + x], expected(type, x, y));
                TEST_FAIL_MESSAGE(m);
            }
        }
}

void png_grey_dynamic_blocks() { checkSynthetic("png_grey.png", 0); }
void png_rgb_fixed_huffman_split_idats() { checkSynthetic("png_rgb.png", 2); }
void png_palette_stored_blocks() { checkSynthetic("png_palette.png", 3); }
void png_grey_alpha_many_small_idats() { checkSynthetic("png_grey_alpha.png", 4); }
void png_rgba() { checkSynthetic("png_rgba.png", 6); }

void png_rejects_what_it_cannot_read() {
    std::vector<uint8_t> png = readFile(std::string(kDir) + "png_rgb.png");
    TEST_ASSERT_FALSE(png.empty());
    std::vector<uint8_t> grey(pngGreyBytes(64, 32));
    TEST_ASSERT_NOT_NULL(decodePng(png.data(), png.size(), grey.data(), 64, 33));  // the wrong size
    TEST_ASSERT_NOT_NULL(decodePng(png.data(), 20, grey.data(), 64, 32));          // not even a header
    TEST_ASSERT_NOT_NULL(decodePng(png.data(), png.size() / 2, grey.data(), 64, 32));  // cut short
    std::vector<uint8_t> p = png;
    p[28] = 1;  // interlaced
    TEST_ASSERT_NOT_NULL(decodePng(p.data(), p.size(), grey.data(), 64, 32));
    p = png;
    p[24] = 16;  // 16 bits a channel
    TEST_ASSERT_NOT_NULL(decodePng(p.data(), p.size(), grey.data(), 64, 32));
    p = png;
    p[0] = 'X';
    TEST_ASSERT_NOT_NULL(decodePng(p.data(), p.size(), grey.data(), 64, 32));
    // A byte of the compressed data changed: a bad code, a bad distance or the Adler-32.
    std::vector<uint8_t> g2 = readFile(std::string(kDir) + "png_grey.png");
    size_t idat = 0;
    for (size_t i = 8; i + 8 < g2.size(); ++i)
        if (!memcmp(&g2[i], "IDAT", 4)) {
            idat = i + 4;
            break;
        }
    TEST_ASSERT_TRUE(idat > 0);
    g2[idat + 40] ^= 0x55;
    TEST_ASSERT_NOT_NULL(decodePng(g2.data(), g2.size(), grey.data(), 64, 32));
}

// --- The build on a real frame ------------------------------------------------------------------
struct Diff {
    int maxd = 0;
    size_t n = 0, over1 = 0;
    double sum = 0;
    void add(int a, int b) {
        const int d = a > b ? a - b : b - a;
        maxd = d > maxd ? d : maxd;
        over1 += d > 1;
        sum += d;
        ++n;
    }
    void report(const char *what) const {
        char m[160];
        snprintf(m, sizeof m, "%s: %zu values, max |diff| %d, %zu over 1 (%.4f%%), mean %.4f", what, n, maxd, over1,
                 100.0 * over1 / (n ? n : 1), n ? sum / n : 0.0);
        TEST_MESSAGE(m);
    }
    // The tolerance (CLOUDS.md 4.6): the C++ rounds the cloudiness to 8 bits before the cube's
    // bilinear samples (clouds_fetch.py keeps it in float), so most texels match and the rest are
    // 1 out; single precision and the land mask's float bilinear move a handful of pixels on a
    // coast across land/sea, which moves the few texels around them further.
    void check(const char *what) const {
        report(what);
        TEST_ASSERT_TRUE_MESSAGE(maxd <= 24, what);
        TEST_ASSERT_TRUE_MESSAGE(over1 <= 4 + n / 10000, what);
        TEST_ASSERT_TRUE_MESSAGE(sum / n <= 0.15, what);
    }
};

static bool inflateFile(const std::vector<uint8_t> &z, std::vector<uint8_t> &out) {
    struct Ctx {
        const std::vector<uint8_t> *z;
        bool given;
        std::vector<uint8_t> *out;
    } ctx{&z, false, &out};
    InflateIo io{[](void *c, const uint8_t **p) -> size_t {
                     Ctx &x = *(Ctx *)c;
                     if (x.given) return 0;
                     x.given = true;
                     *p = x.z->data();
                     return x.z->size();
                 },
                 [](void *c, const uint8_t *p, size_t n) {
                     Ctx &x = *(Ctx *)c;
                     x.out->insert(x.out->end(), p, p + n);
                     return true;
                 },
                 &ctx};
    std::vector<uint8_t> scratch(kInflateScratch);
    return inflateZlib(io, scratch.data()) == nullptr;
}

void real_frame_matches_clouds_fetch() {
    const std::vector<uint8_t> png = readFile(std::string(kDir) + "frame.png");
    std::vector<uint8_t> ref;
    TEST_ASSERT_TRUE(inflateFile(readFile(std::string(kDir) + "ref.bin.z"), ref));
    const size_t nEq = 256 * 128, nL0s = 6 * 129 * 129, nL0p = 6 * 64 * 64, nL1 = 6 * 130 * 130;
    TEST_ASSERT_EQUAL(12 + nEq + nL0s + nL0p + nL1, ref.size());
    TEST_ASSERT_EQUAL_MEMORY("OVPR", ref.data(), 4);
    uint32_t wantCrc, wantLand;
    memcpy(&wantCrc, &ref[4], 4);
    memcpy(&wantLand, &ref[8], 4);

    // Decode the 1024 x 512 frame, then double its pixels to the device's 2048 x 1024.
    std::vector<uint8_t> small(pngGreyBytes(1024, 512));
    auto t = Clock::now();
    TEST_ASSERT_NULL(decodePng(png.data(), png.size(), small.data(), 1024, 512));
    const double decodeMs = msSince(t);
    TEST_ASSERT_EQUAL_HEX32(wantCrc, crc32(0, small.data(), 1024 * 512));
    const int w = kSrcW, h = kSrcH;
    std::vector<uint8_t> img(pngGreyBytes(w, h));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) img[(size_t)y * w + x] = small[(size_t)(y / 2) * 1024 + x / 2];

    std::vector<uint32_t> land((size_t)w * h / 32);
    t = Clock::now();
    TEST_ASSERT_TRUE(makeLand(land.data(), w, h));
    const double landMs = msSince(t);
    size_t landN = 0;
    for (uint32_t v : land) landN += __builtin_popcount(v);
    TEST_ASSERT_UINT32_WITHIN(8, wantLand, (uint32_t)landN);  // float against double: a few coast pixels

    t = Clock::now();
    TEST_ASSERT_NULL(cloudiness(img.data(), w, h, land.data(), kNoaa));
    const double cloudMs = msSince(t);
    std::vector<uint8_t> map(kMapBytes);
    t = Clock::now();
    TEST_ASSERT_NULL(buildCube(img.data(), w, h, map.data(), 1795831200u, kNoaa));
    const double cubeMs = msSince(t);
    char m[200];
    snprintf(m, sizeof m, "host: decode (1024 x 512) %.1f ms, land %.1f ms, cloudiness %.1f ms, cube %.1f ms", decodeMs,
             landMs, cloudMs, cubeMs);
    TEST_MESSAGE(m);

    const uint8_t *r = ref.data() + 12;
    Diff eq;
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 256; ++x) eq.add(img[(size_t)(8 * y) * w + 8 * x], r[y * 256 + x]);
    eq.check("cloudiness, every 8th pixel");
    r += nEq;
    const uint8_t *l0 = map.data() + kOffset0, *l1 = map.data() + kOffset1;
    Diff d0;
    for (int f = 0; f < 6; ++f)
        for (int j = 0; j < 129; ++j)
            for (int i = 0; i < 129; ++i) d0.add(l0[f * kFace0 + (size_t)(4 * j) * kStride0 + 4 * i], r[(f * 129 + j) * 129 + i]);
    d0.check("level 0, every 4th texel");
    r += nL0s;
    Diff dp;
    for (int f = 0; f < 6; ++f)
        for (int j = 0; j < 64; ++j)
            for (int i = 0; i < 64; ++i) dp.add(l0[f * kFace0 + (size_t)(225 + j) * kStride0 + 225 + i], r[(f * 64 + j) * 64 + i]);
    dp.check("level 0, 64 x 64 texels a face");
    r += nL0p;
    Diff d1;
    for (size_t i = 0; i < nL1; ++i) d1.add(l1[i], r[i]);
    d1.check("level 1, all");

    TEST_ASSERT_TRUE(mapLooksRight(map.data(), map.size()));
    TEST_ASSERT_EQUAL_UINT32(1795831200u, mapFrame(map.data()));
    TEST_ASSERT_EQUAL(kNoaa, mapSource(map.data()));
}

void whole_frame_matches_clouds_fetch_if_given() {
    const char *framePath = getenv("CLOUDS_FRAME"), *refPath = getenv("CLOUDS_REF");
    if (!framePath || !refPath) TEST_IGNORE_MESSAGE("set CLOUDS_FRAME and CLOUDS_REF to compare a whole frame");
    const uint16_t src = getenv("CLOUDS_SOURCE") && atoi(getenv("CLOUDS_SOURCE")) == 2 ? kEumetsat : kNoaa;
    const std::vector<uint8_t> png = readFile(framePath), ref = readFile(refPath);
    TEST_ASSERT_EQUAL(kMapBytes, ref.size());
    const int w = kSrcW, h = kSrcH;
    std::vector<uint8_t> img(pngGreyBytes(w, h));
    std::vector<uint32_t> land((size_t)w * h / 32);
    std::vector<uint8_t> map(kMapBytes);
    auto t = Clock::now();
    TEST_ASSERT_NULL(decodePng(png.data(), png.size(), img.data(), w, h));
    const double decodeMs = msSince(t);
    TEST_ASSERT_TRUE(makeLand(land.data(), w, h));
    t = Clock::now();
    TEST_ASSERT_NULL(cloudiness(img.data(), w, h, land.data(), src));
    const double cloudMs = msSince(t);
    t = Clock::now();
    TEST_ASSERT_NULL(buildCube(img.data(), w, h, map.data(), 0, src));
    const double cubeMs = msSince(t);
    char m[160];
    snprintf(m, sizeof m, "host, whole frame: decode %.1f ms, cloudiness %.1f ms, cube %.1f ms", decodeMs, cloudMs, cubeMs);
    TEST_MESSAGE(m);
    Diff d0, d1;
    for (size_t i = kOffset0; i < kOffset1; ++i) d0.add(map[i], ref[i]);
    for (size_t i = kOffset1; i < kMapBytes; ++i) d1.add(map[i], ref[i]);
    d0.check("whole frame, level 0");
    d1.check("whole frame, level 1");
}

// --- The map ------------------------------------------------------------------------------------
void a_uniform_image_gives_a_uniform_cube_and_a_checked_header() {
    const int w = 256 * 4, h = 512;
    std::vector<uint8_t> img((size_t)w * h, 200);
    std::vector<uint8_t> map(kMapBytes, 0xAA);
    TEST_ASSERT_NULL(buildCube(img.data(), w, h, map.data(), 123456789u, kEumetsat));
    for (size_t i = kOffset0; i < kMapBytes; ++i)
        if (map[i] != 200) TEST_FAIL_MESSAGE("a texel isn't the image's value");
    TEST_ASSERT_TRUE(mapLooksRight(map.data(), map.size()));
    TEST_ASSERT_FALSE(mapLooksRight(map.data(), map.size() - 1));
    TEST_ASSERT_EQUAL_UINT32(123456789u, mapFrame(map.data()));
    TEST_ASSERT_EQUAL(kEumetsat, mapSource(map.data()));
    TEST_ASSERT_EQUAL_STRING("EUMETSAT", sourceName(mapSource(map.data())));
    setMapCrc(map.data());
    TEST_ASSERT_TRUE(mapLooksRight(map.data(), map.size()));
    map[kOffset1 + 77] ^= 1;  // a texel changed under a set CRC
    TEST_ASSERT_FALSE(mapLooksRight(map.data(), map.size()));
    map[kOffset1 + 77] ^= 1;
    map[0] = 'X';
    TEST_ASSERT_FALSE(mapLooksRight(map.data(), map.size()));
    // The layout clouds_fetch.py writes (CLOUDS.md 5).
    TEST_ASSERT_EQUAL(1686640u, kMapBytes);
}

// No data (grey 254-255) gives no cloud, and the cloud fades out near it.
void no_data_is_clear_and_the_edge_fades() {
    const int w = 1024, h = 512;
    std::vector<uint8_t> img(pngGreyBytes(w, h), 230);  // cold: cloud everywhere
    for (int y = 0; y < 60; ++y) memset(&img[(size_t)y * w], 255, w);  // the north cap: no data
    std::vector<uint32_t> land((size_t)w * h / 32);
    TEST_ASSERT_TRUE(makeLand(land.data(), w, h));
    TEST_ASSERT_NULL(cloudiness(img.data(), w, h, land.data(), kNoaa));
    TEST_ASSERT_EQUAL(0, img[(size_t)10 * w + 100]);   // no data
    TEST_ASSERT_EQUAL(0, img[(size_t)62 * w + 100]);   // eroded rim (4 pixels at 1024)
    const int edge = img[(size_t)70 * w + 100], inside = img[(size_t)300 * w + 100];
    TEST_ASSERT_TRUE(edge < inside);                   // fading towards the edge
    TEST_ASSERT_TRUE(inside > 128);                    // grey 230 is cloud whatever the surface
}

// --- The server's answer, the clock -------------------------------------------------------------
void frame_time_from_the_warning_header() {
    TEST_ASSERT_EQUAL_INT64(0, unixTime(1970, 1, 1, 0, 0, 0));
    TEST_ASSERT_EQUAL_INT64(951782400, unixTime(2000, 2, 29, 0, 0, 0));
    TEST_ASSERT_EQUAL_INT64(1795831200, unixTime(2026, 11, 28, 2, 0, 0));
    TEST_ASSERT_EQUAL_UINT32(1795831200u, frameFromWarning("99 Default value used: time=2026-11-28T02:00:00.000Z ISO8601 "
                                                           "(satellite:global_longwave_imagery_mosaic)"));
    TEST_ASSERT_EQUAL_UINT32(1795824000u, frameFromWarning("99 Nearest value used: time=2026-11-28T00:00:00.000Z ISO8601 "
                                                           "(mumi:worldcloudmap_ir108)"));
    TEST_ASSERT_EQUAL_UINT32(0, frameFromWarning("99 No nearest value found on satellite:global_longwave_imagery_mosaic"));
    TEST_ASSERT_EQUAL_UINT32(0, frameFromWarning("time=2026-13-28T00:00:00Z"));
    TEST_ASSERT_EQUAL_UINT32(0, frameFromWarning(nullptr));
}

// --- The schedule -------------------------------------------------------------------------------
static const int64_t kDay = 1795824000;  // 28 Nov 2026 00:00 UTC

void schedule_hourly_slot_only_while_the_globe_is_in_use() {
    Schedule s;
    s.startAsked = true;  // the start's fetch: its own test
    s.offsetMin = 3;
    // The globe never opened: nothing, even at the slot.
    TEST_ASSERT_TRUE(s.next(kDay + 53 * 60, false) == Ask::Nothing);
    // Opened at 00:10 with no map: a check at once.
    TEST_ASSERT_TRUE(s.next(kDay + 10 * 60, true) == Ask::Noaa);
    s.done(kDay + 10 * 60, Ask::Noaa, Outcome::New, kDay - 3600);
    TEST_ASSERT_EQUAL_UINT32(kDay - 3600, s.heldFrame);
    TEST_ASSERT_TRUE(s.next(kDay + 20 * 60, true) == Ask::Nothing);
    TEST_ASSERT_TRUE(s.next(kDay + 52 * 60, true) == Ask::Nothing);  // before 00:53
    TEST_ASSERT_TRUE(s.next(kDay + 53 * 60, true) == Ask::Noaa);     // 00:50 + 3
    s.done(kDay + 53 * 60, Ask::Noaa, Outcome::New, kDay);
    TEST_ASSERT_TRUE(s.next(kDay + 54 * 60, true) == Ask::Nothing);  // once a slot
    // Closed at 01:00: it was in use after the 00:53 check, so 01:53 still asks; then no more.
    TEST_ASSERT_TRUE(s.next(kDay + 60 * 60, false) == Ask::Nothing);
    TEST_ASSERT_TRUE(s.next(kDay + 113 * 60, false) == Ask::Noaa);
    s.done(kDay + 113 * 60, Ask::Noaa, Outcome::Same, kDay);
    TEST_ASSERT_TRUE(s.next(kDay + 173 * 60, false) == Ask::Nothing);
    TEST_ASSERT_TRUE(s.next(kDay + 233 * 60, false) == Ask::Nothing);
    // Reopened 27 minutes after a check: fresh enough, not at once (the slot will come)...
    s.done(kDay + 233 * 60, Ask::Noaa, Outcome::Same, kDay);
    TEST_ASSERT_TRUE(s.next(kDay + 260 * 60, true) == Ask::Nothing);
    s.next(kDay + 265 * 60, false);
    // ...reopened an hour after the check: asked at once.
    TEST_ASSERT_TRUE(s.next(kDay + 296 * 60, true) == Ask::Noaa);
}

void schedule_backs_off_then_falls_back_after_three_failed_hours() {
    Schedule s;
    s.startAsked = true;  // the start's fetch: its own test
    s.offsetMin = 0;
    s.heldFrame = (uint32_t)(kDay - 2 * 3600);
    s.lastCheck = kDay + 30 * 60;
    int64_t t = kDay + 50 * 60;
    s.next(t - 600, true);  // the globe is in use throughout
    TEST_ASSERT_TRUE(s.next(t, true) == Ask::Noaa);
    s.done(t, Ask::Noaa, Outcome::Failed, 0);
    // Retries 1, 2, 5, 15 minutes after each failure, then the next slot.
    const int gaps[4] = {60, 120, 300, 900};
    for (int i = 0; i < 4; ++i) {
        TEST_ASSERT_TRUE(s.next(t + gaps[i] - 1, true) == Ask::Nothing);
        t += gaps[i];
        TEST_ASSERT_TRUE(s.next(t, true) == Ask::Noaa);
        s.done(t, Ask::Noaa, Outcome::Failed, 0);
    }
    TEST_ASSERT_EQUAL(1, s.failedHours);  // one hour's check, though its last retry was at 01:13
    for (int64_t k = t + 60; k < kDay + 110 * 60; k += 60) TEST_ASSERT_TRUE(s.next(k, true) == Ask::Nothing);
    // Hour 2 and 3 fail as well: the third failed hour asks EUMETView too.
    for (int hr = 1; hr <= 2; ++hr) {
        const int64_t slot = kDay + (hr * 60 + 50) * 60;
        TEST_ASSERT_TRUE(s.next(slot, true) == Ask::Noaa);
        s.done(slot, Ask::Noaa, Outcome::Failed, 0);
        if (hr == 1) TEST_ASSERT_TRUE(s.next(slot + 1, true) == Ask::Nothing);
    }
    TEST_ASSERT_EQUAL(3, s.failedHours);
    TEST_ASSERT_TRUE(s.next(kDay + 170 * 60 + 1, true) == Ask::Eumetsat);
    s.done(kDay + 170 * 60 + 2, Ask::Eumetsat, Outcome::New, (uint32_t)(kDay + 3600));
    TEST_ASSERT_EQUAL(2, s.heldSource);
    TEST_ASSERT_EQUAL_UINT32(kDay + 3600, s.heldFrame);
    // The next hour NOAA fails again: no EUMETView (within 3 hours of the last), retries resume.
    const int64_t slot4 = kDay + (3 * 60 + 50) * 60;
    TEST_ASSERT_TRUE(s.next(slot4, true) == Ask::Noaa);
    s.done(slot4, Ask::Noaa, Outcome::Failed, 0);
    TEST_ASSERT_FALSE(s.fallbackDue);
    // NOAA back: everything reset, its frame held.
    TEST_ASSERT_TRUE(s.next(slot4 + 60, true) == Ask::Noaa);
    s.done(slot4 + 60, Ask::Noaa, Outcome::New, (uint32_t)(kDay + 3 * 3600));
    TEST_ASSERT_EQUAL(0, s.failedHours);
    TEST_ASSERT_EQUAL(1, s.heldSource);
    TEST_ASSERT_TRUE(s.next(slot4 + 120, true) == Ask::Nothing);
}

void schedule_a_stale_source_counts_as_a_failure_but_is_not_retried() {
    Schedule s;
    s.startAsked = true;  // the start's fetch: its own test
    const int64_t slot = kDay + 50 * 60;
    s.next(slot - 10, true);
    TEST_ASSERT_TRUE(s.next(slot, true) == Ask::Noaa);
    s.done(slot, Ask::Noaa, Outcome::Stale, (uint32_t)(kDay - 5 * 3600));
    TEST_ASSERT_EQUAL(1, s.failedHours);
    TEST_ASSERT_EQUAL_UINT32(kDay - 5 * 3600, s.heldFrame);  // still better than nothing
    TEST_ASSERT_TRUE(s.next(slot + 30 * 60, true) == Ask::Nothing);
}


// The fetch at the start: once, at the first call, globe or not, when no map is held; failures
// retried as any; none when a map is held already.
void schedule_fetches_once_at_the_start() {
    using namespace clouds;
    const int64_t t0 = 1764288000 + 15 * 3600 + 4 * 60;  // 28 Nov 2026 15:04 UTC
    Schedule s;
    TEST_ASSERT_TRUE(s.next(t0, false) == Ask::Noaa);
    TEST_ASSERT_TRUE(s.next(t0 + 1, false) == Ask::Nothing);
    s.done(t0 + 5, Ask::Noaa, Outcome::Failed, 0);
    TEST_ASSERT_TRUE(s.next(t0 + 30, false) == Ask::Nothing);
    TEST_ASSERT_TRUE(s.next(t0 + 5 + 60, false) == Ask::Noaa);  // the first retry, a minute on
    Schedule held;
    held.heldFrame = 1764284400;
    TEST_ASSERT_TRUE(held.next(t0, false) == Ask::Nothing);
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(schedule_fetches_once_at_the_start);
    RUN_TEST(png_grey_dynamic_blocks);
    RUN_TEST(png_rgb_fixed_huffman_split_idats);
    RUN_TEST(png_palette_stored_blocks);
    RUN_TEST(png_grey_alpha_many_small_idats);
    RUN_TEST(png_rgba);
    RUN_TEST(png_rejects_what_it_cannot_read);
    RUN_TEST(real_frame_matches_clouds_fetch);
    RUN_TEST(whole_frame_matches_clouds_fetch_if_given);
    RUN_TEST(a_uniform_image_gives_a_uniform_cube_and_a_checked_header);
    RUN_TEST(no_data_is_clear_and_the_edge_fades);
    RUN_TEST(frame_time_from_the_warning_header);
    RUN_TEST(schedule_hourly_slot_only_while_the_globe_is_in_use);
    RUN_TEST(schedule_backs_off_then_falls_back_after_three_failed_hours);
    RUN_TEST(schedule_a_stale_source_counts_as_a_failure_but_is_not_retried);
    return UNITY_END();
}
