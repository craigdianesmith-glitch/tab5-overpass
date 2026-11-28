// Host unit tests for lib/globe, the satellite's-view globe (DESIGN.md 7.4):
//   ~/.platformio/penv/bin/pio test -e native
// The camera's geometry (where the sub-point, the limb and the far side land, which way a
// pan moves things, east not mirrored), the footprint, the scene built from lib/astro for an
// invented orbit, the land mask, the pixel blend, the shading's bits against the P4's, a
// line's pixels, and whole renders in both view modes; with the Earth texture (a small synthetic
// one, synth_earth.h): its bits against the P4's, its level, its switches, the flat look when the
// file can't be read; and the live clouds over it (synth_clouds.h): their bits against the P4's, the
// picture as without them when there are none, what they cover, their shadows, the night side.
#include <unity.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "astro.h"
#include "globe.h"
#include "globe_kernels.h"
#include "globe_scene.h"
#include "satellite.h"
#include "shade_kat.h"
#include "synth_clouds.h"
#include "synth_earth.h"

using namespace globe;

void setUp() {}
void tearDown() {}

static constexpr int W = 1280, H = 720;

// A scene with the satellite `altKm` above the given point and the Sun over 0N 0E.
static Scene sceneOver(float lat, float lon, float altKm) {
    Scene s;
    s.satValid = true;
    s.sat = fromLatLon(lat, lon) * (1.0f + altKm / kEarthRadiusKm);
    s.satVel = normalize(cross(Vec3f{0, 0, 1}, s.sat));  // eastward
    s.sun = {1, 0, 0};
    s.hasHome = true;
    s.home = fromLatLon(55.8642f, -4.2518f);
    return s;
}

static float dist(float ax, float ay, float bx, float by) { return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by)); }

// --- The satellite's view ------------------------------------------------------------------

static void subpoint_at_screen_centre() {
    const Scene s = sceneOver(51.5f, -3.8f, 420);
    const Camera c = makeCamera(s, View{}, W, H);
    float x, y;
    TEST_ASSERT_TRUE(project(c, normalize(s.sat), x, y));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, W / 2.0f, x);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, H / 2.0f, y);
}

static void disc_radius_matches_the_earths_angular_radius() {
    for (float alt : {420.0f, 800.0f, 20200.0f, 35786.0f}) {
        const Scene s = sceneOver(10, 20, alt);
        const Camera c = makeCamera(s, View{}, W, H);
        const float r = length(c.eye);
        const float alpha = std::asin(1.0f / r);
        TEST_ASSERT_FLOAT_WITHIN(1e-5f, alpha, earthAngularRadius(c));
        TEST_ASSERT_FLOAT_WITHIN(0.01f, 2 * c.focal * std::tan(alpha / 2), discRadiusPx(c));
        // At zoom 1 the disc fills 88% of the screen's height.
        TEST_ASSERT_FLOAT_WITHIN(0.5f, 0.44f * H, discRadiusPx(c));
        // A point on the limb (where the line of sight grazes the sphere) lands on that circle.
        const Vec3f sub = normalize(s.sat);
        const Vec3f side = normalize(cross(sub, Vec3f{0, 0, 1}));
        const float g = std::acos(1.0f / r);  // the limb's angle from the sub-point
        const Vec3f limb = sub * std::cos(g) + side * std::sin(g);
        float x, y;
        TEST_ASSERT_TRUE(project(c, limb, x, y));
        TEST_ASSERT_FLOAT_WITHIN(0.5f, discRadiusPx(c), dist(x, y, c.cx, c.cy));
        // Just inside the circle is the Earth, just outside is not.
        const float dx = (x - c.cx) / discRadiusPx(c), dy = (y - c.cy) / discRadiusPx(c);
        Vec3f hit;
        TEST_ASSERT_TRUE(screenToGlobe(c, c.cx + dx * (discRadiusPx(c) - 2), c.cy + dy * (discRadiusPx(c) - 2), hit));
        TEST_ASSERT_FALSE(screenToGlobe(c, c.cx + dx * (discRadiusPx(c) + 2), c.cy + dy * (discRadiusPx(c) + 2), hit));
    }
}

static void far_side_is_hidden() {
    const Scene s = sceneOver(0, 0, 420);
    const Camera c = makeCamera(s, View{}, W, H);
    TEST_ASSERT_TRUE(facesEye(c, fromLatLon(0, 0)));
    TEST_ASSERT_TRUE(facesEye(c, fromLatLon(15, 10)));
    TEST_ASSERT_FALSE(facesEye(c, fromLatLon(0, 180)));
    TEST_ASSERT_FALSE(facesEye(c, fromLatLon(0, 90)));
    TEST_ASSERT_FALSE(facesEye(c, fromLatLon(45, 0)));  // beyond the ISS's 20-degree horizon
}

static void home_seen_from_overhead_not_from_the_far_side() {
    Scene s = sceneOver(55.8642f, -4.2518f, 420);
    TEST_ASSERT_TRUE(facesEye(makeCamera(s, View{}, W, H), s.home));
    s = sceneOver(-55.8642f, 175.7482f, 420);  // the antipode
    TEST_ASSERT_FALSE(facesEye(makeCamera(s, View{}, W, H), s.home));
    // And in a render, the marker is reported (or not).
    std::vector<uint16_t> px(320 * 180);
    Frame f{px.data(), 320, 180, 320, false};
    RenderInfo info;
    render(sceneOver(55.8642f, -4.2518f, 420), View{}, f, &info);
    TEST_ASSERT_TRUE(info.home.visible);
    render(s, View{}, f, &info);
    TEST_ASSERT_FALSE(info.home.visible);
    TEST_ASSERT_TRUE(info.subPoint.visible);
}

static void footprint_radius_is_acos_r_over_r_sat() {
    for (float alt : {420.0f, 1200.0f, 35786.0f}) {
        const Scene s = sceneOver(30, -60, alt);
        const float r = 1.0f + alt / kEarthRadiusKm;
        TEST_ASSERT_FLOAT_WITHIN(1e-5f, std::acos(1.0f / r), footprintRadius(s));
        // The footprint's edge is the satellite's horizon: inside it, the satellite sees the
        // ground (the eye at zoom 1 is the satellite), beyond it, not.
        const Camera c = makeCamera(s, View{}, W, H);
        const Vec3f sub = normalize(s.sat), side = normalize(cross(sub, Vec3f{0, 0, 1}));
        const float g = footprintRadius(s);
        TEST_ASSERT_TRUE(facesEye(c, sub * std::cos(g - 0.002f) + side * std::sin(g - 0.002f)));
        TEST_ASSERT_FALSE(facesEye(c, sub * std::cos(g + 0.002f) + side * std::sin(g + 0.002f)));
    }
}

static void east_is_right_and_north_is_up() {
    const Scene s = sceneOver(0, 0, 420);
    const Camera c = makeCamera(s, View{}, W, H);
    float x, y;
    TEST_ASSERT_TRUE(project(c, fromLatLon(0, 5), x, y));
    TEST_ASSERT_TRUE(x > c.cx + 10);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, c.cy, y);
    TEST_ASSERT_TRUE(project(c, fromLatLon(5, 0), x, y));
    TEST_ASSERT_TRUE(y < c.cy - 10);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, c.cx, x);
}

static void yaw_and_pitch_move_the_scene_consistently() {
    const Scene s = sceneOver(51.5f, -3.8f, 420);
    const Vec3f sub = normalize(s.sat);
    float x0, y0, x, y;
    const Camera c0 = makeCamera(s, View{}, W, H);
    project(c0, sub, x0, y0);
    View v;
    float prev = x0;
    for (float yaw : {10.0f, 20.0f, 40.0f}) {  // look further right: the sub-point further left
        v.yawDeg = yaw;
        TEST_ASSERT_TRUE(project(makeCamera(s, v, W, H), sub, x, y));
        TEST_ASSERT_TRUE(x < prev);
        TEST_ASSERT_FLOAT_WITHIN(0.5f, y0, y);
        prev = x;
    }
    v.yawDeg = -20;
    project(makeCamera(s, v, W, H), sub, x, y);
    TEST_ASSERT_TRUE(x > x0);
    v = View{};
    v.pitchDeg = 20;  // look up: the Earth goes down the screen
    project(makeCamera(s, v, W, H), sub, x, y);
    TEST_ASSERT_TRUE(y > y0);
    // A drag moves the scene with the finger, by about the drag near the centre.
    v = View{};
    panByDrag(v, c0, 40, 0);
    TEST_ASSERT_TRUE(v.yawDeg < 0);
    project(makeCamera(s, v, W, H), sub, x, y);
    TEST_ASSERT_FLOAT_WITHIN(2.0f, x0 + 40, x);
    // Pans are clamped.
    v.yawDeg = 500;
    clampView(v);
    TEST_ASSERT_EQUAL_FLOAT(kMaxPanDeg, v.yawDeg);
}

static void pulling_back_shrinks_the_disc_and_shows_more() {
    const Scene s = sceneOver(51.5f, -3.8f, 420);
    View v;
    float prevR = 1e9f, prevA = 0;
    for (float z : {1.0f, 1.5f, 3.0f, 8.0f}) {
        v.zoom = z;
        const Camera c = makeCamera(s, v, W, H);
        TEST_ASSERT_TRUE(discRadiusPx(c) < prevR + (z == 1.0f ? 0 : -1.0f));
        // More of the Earth: the horizon's angle from the sub-point grows.
        const float a = std::acos(1.0f / length(c.eye));
        TEST_ASSERT_TRUE(a > prevA);
        prevR = discRadiusPx(c), prevA = a;
    }
    // ... but not below 60% of the zoom-1 disc.
    v.zoom = kMaxZoom;
    TEST_ASSERT_TRUE(discRadiusPx(makeCamera(s, v, W, H)) > 0.55f * 0.44f * H);
    v.zoom = 0.2f;  // clamped to 1
    clampView(v);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, v.zoom);
    zoomByPinch(v, 0.5f);  // fingers closer: pulled back
    TEST_ASSERT_EQUAL_FLOAT(2.0f, v.zoom);
}

// --- The chase view ---------------------------------------------------------------------

static void chase_camera_behind_and_above() {
    Scene s = sceneOver(0, 0, 420);
    View v;
    v.mode = ViewMode::Chase;
    const Camera c = makeCamera(s, v, W, H);
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, kChaseDistance, length(c.eye - s.sat));
    // Behind (west of an eastbound satellite) and above it.
    TEST_ASSERT_TRUE(c.eye.y < s.sat.y);
    TEST_ASSERT_TRUE(length(c.eye) > length(s.sat));
    // The satellite above the middle of the screen, its sub-point below it.
    float x, y, sx, sy;
    TEST_ASSERT_TRUE(project(c, s.sat, x, y));
    TEST_ASSERT_FLOAT_WITHIN(1.0f, c.cx, x);
    TEST_ASSERT_TRUE(y < c.cy && y > 0);
    TEST_ASSERT_TRUE(project(c, normalize(s.sat), sx, sy));
    TEST_ASSERT_TRUE(sy > y);
    // Turning: any yaw, wrapped; a drag across the screen's height is 180 degrees.
    v.yawDeg = 270;
    clampView(v);
    TEST_ASSERT_FLOAT_WITHIN(1e-3f, -90.0f, v.yawDeg);
    v.yawDeg = 0;
    panByDrag(v, c, -H / 2.0f, 0);
    TEST_ASSERT_FLOAT_WITHIN(1e-3f, 90.0f, v.yawDeg);
    // From the side (yaw 90: the eye off to one side of the track, north or south of it).
    v.yawDeg = 90;
    v.pitchDeg = 0;
    const Camera side = makeCamera(s, v, W, H);
    TEST_ASSERT_TRUE(side.eye.z < s.sat.z - 0.5f * kChaseDistance || side.eye.z > s.sat.z + 0.5f * kChaseDistance);
}

// Track points alike, field by field (their padding may differ).
static void sameTrack(const TrackPoint* a, const TrackPoint* b, int n) {
    for (int i = 0; i < n; ++i) {
        TEST_ASSERT_EQUAL(a[i].valid, b[i].valid);
        TEST_ASSERT_EQUAL_FLOAT(a[i].dir.x, b[i].dir.x);
        TEST_ASSERT_EQUAL_FLOAT(a[i].dir.y, b[i].dir.y);
        TEST_ASSERT_EQUAL_FLOAT(a[i].dir.z, b[i].dir.z);
    }
}

// --- The scene from lib/astro --------------------------------------------------------------

// The invented orbit of test/test_astro (not real elements).
static const char* kTestStation =
    "TEST STATION,2000-001A,2026-11-27T03:00:00.000000,15.5,.0007,51.6,200.0,70.0,100.0,0,U,99999,999,1000,.0001,.00006,0";

static void scene_from_astro() {
    std::string why;
    auto sat = astro::Satellite::fromCsv(kTestStation, &why);
    TEST_ASSERT_NOT_NULL_MESSAGE(sat.get(), why.c_str());
    const astro::Observer glasgow{55.8642, -4.2518, 40};
    static Scene s;
    const double jd = astro::jdFromUnix(1795780800.0);  // 27 Nov 2026 12:00 UTC
    TEST_ASSERT_TRUE(buildScene(*sat, glasgow, jd, s));
    // The satellite where SGP4 puts it, in Earth radii, ECEF.
    astro::Vec3 r, v;
    sat->at(jd, r, v);
    const astro::Vec3 e = astro::temeToEcef(r, jd);
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, (float)(e.x / kEarthRadiusKm), s.sat.x);
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, (float)(e.z / kEarthRadiusKm), s.sat.z);
    TEST_ASSERT_TRUE(length(s.sat) > 1.05f && length(s.sat) < 1.08f);
    // Home on the unit sphere at Glasgow's geocentric latitude (a little under 55.86).
    float lat, lon;
    toLatLon(s.home, lat, lon);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, -4.2518f, lon);
    TEST_ASSERT_TRUE(lat < 55.8642f && lat > 55.6f);
    // The track: -1 to +1 orbit, the satellite's sub-point between past and future.
    TEST_ASSERT_EQUAL_INT(362, s.trackCount);
    TEST_ASSERT_EQUAL_INT(181, s.trackNow);
    const Vec3f now = normalize(s.sat);
    TEST_ASSERT_TRUE(dot(s.track[s.trackNow - 1].dir, now) > std::cos(2.5f * kDeg));
    TEST_ASSERT_TRUE(dot(s.track[s.trackNow].dir, now) > std::cos(2.5f * kDeg));
    // A period later the satellite is back near (but west of) the same place: the Earth turned.
    float lat0, lon0, lat1, lon1;
    toLatLon(s.track[0].dir, lat0, lon0);
    toLatLon(s.track[180].dir, lat1, lon1);
    TEST_ASSERT_FLOAT_WITHIN(2.0f, lat0, lat1);
    TEST_ASSERT_FLOAT_WITHIN(3.0f, 23.2f, std::remainder(lon0 - lon1, 360.0f));
    // A second later the track is reused, point for point.
    std::unique_ptr<Scene> copy(new Scene(s));
    buildScene(*sat, glasgow, jd + 1.0 / 86400, s);
    TEST_ASSERT_EQUAL_INT(copy->trackFirstIndex, s.trackFirstIndex);
    sameTrack(copy->track, s.track, s.trackCount);
    // Two minutes later it has moved on by whole steps; the shared points are the same.
    buildScene(*sat, glasgow, jd + 120.0 / 86400, s);
    const int64_t shift = s.trackFirstIndex - copy->trackFirstIndex;
    TEST_ASSERT_TRUE(shift >= 3 && shift <= 5);
    sameTrack(&copy->track[shift], s.track, (int)(s.trackCount - shift));
    static Scene fresh;
    buildScene(*sat, glasgow, jd + 120.0 / 86400, fresh);
    sameTrack(fresh.track, s.track, s.trackCount);
}

static void sun_over_the_right_place() {
    // March equinox 2026 (20 Mar 14:46 UTC): at 12:00 UTC the Sun is over about 0N, 0E (the
    // equation of time puts it 2 degrees west), so the day side is the one facing 0E.
    std::string why;
    auto sat = astro::Satellite::fromCsv(kTestStation, &why);
    static Scene s;
    buildScene(*sat, astro::Observer{55.8642, -4.2518, 40}, astro::jdFromUnix(1774008000.0), s);
    float lat, lon;
    toLatLon(s.sun, lat, lon);
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 0.0f, lat);
    TEST_ASSERT_FLOAT_WITHIN(3.0f, 0.0f, lon);
}

// --- Data, pixels, renders ------------------------------------------------------------------

static void land_mask_and_coastlines() {
    TEST_ASSERT_TRUE(coastlineCount() > 100);
    TEST_ASSERT_TRUE(coastlinePointCount() > 4000);
    TEST_ASSERT_EQUAL_INT(1, landAt(fromLatLon(23, 13)));       // Sahara
    TEST_ASSERT_EQUAL_INT(1, landAt(fromLatLon(-25, 135)));     // Australia
    TEST_ASSERT_EQUAL_INT(1, landAt(fromLatLon(-85, 0)));       // Antarctica
    TEST_ASSERT_EQUAL_INT(1, landAt(fromLatLon(56.5f, -4)));    // Scotland
    TEST_ASSERT_EQUAL_INT(0, landAt(fromLatLon(0, -150)));      // the Pacific
    TEST_ASSERT_EQUAL_INT(0, landAt(fromLatLon(30, -40)));      // the Atlantic
    TEST_ASSERT_EQUAL_INT(0, landAt(fromLatLon(-60, 90)));      // the Southern Ocean
    TEST_ASSERT_EQUAL_INT(65536, kernels::landCoverage(fromLatLon(23, 13)));
    TEST_ASSERT_EQUAL_INT(0, kernels::landCoverage(fromLatLon(0, -150)));
}

static void blend565_matches_per_channel_maths() {
    const uint16_t cs[] = {0x0000, 0xFFFF, 0xF800, 0x07E0, 0x001F, 0x1234, 0xBEEF, 0x8410, 0x7BEF};
    for (uint16_t d : cs)
        for (uint16_t s : cs)
            for (uint32_t a = 0; a <= 32; ++a) {
                const uint16_t got = kernels::blend565(d, s, a);
                auto ch = [&](int shift, int mask) {
                    const int dv = (d >> shift) & mask, sv = (s >> shift) & mask;
                    return dv + (((sv - dv) * (int)a) >> 5);
                };
                // The packed form rounds like an arithmetic shift of each channel.
                const int r = (got >> 11) & 31, g = (got >> 5) & 63, b = got & 31;
                TEST_ASSERT_INT_WITHIN(1, ch(11, 31), r);
                TEST_ASSERT_INT_WITHIN(1, ch(5, 63), g);
                TEST_ASSERT_INT_WITHIN(1, ch(0, 31), b);
            }
    TEST_ASSERT_EQUAL_HEX16(0xBEEF, kernels::blend565(0x1234, 0xBEEF, 32));
    TEST_ASSERT_EQUAL_HEX16(0x1234, kernels::blend565(0x1234, 0xBEEF, 0));
}

// The shading's C gives the P4's bits on this host too: globe_kernels.cpp spells out every
// fused multiply-add and turns the compiler's own off, and sqrt and divide round the same
// everywhere. tools/globe_pie_check (check kat) shades the same rays with the P4's C and its
// assembly under qemu, and both give this hash.
static void shading_gives_the_p4s_bits() {
    static shade_kat::Span sp[shade_kat::kSpans];
    shade_kat::spans(sp);
    uint32_t h = 2166136261u;
    for (const shade_kat::Span& s : sp) {
        int16_t r[400], g[400], b[400];
        kernels::shadeSpan(s.p, s.u0, s.du, s.n, r, g, b);
        h = shade_kat::hash(r, g, b, s.n, h);
    }
    TEST_ASSERT_EQUAL_HEX32(shade_kat::kExpected, h);
}

// A line's pixels: a horizontal line 1 wide through the pixel centres of row 10 is that row
// alone, at full strength; 2 wide on the boundary between rows 9 and 10, both rows; half
// strength, half way. Columns [i0, i1) only, and nothing off the frame or the band of rows.
static void line_pixels_cover_their_width() {
    constexpr int w = 40, h = 30;
    for (bool swap : {false, true}) {
        std::vector<uint16_t> px(w * h, 0);
        kernels::LineSpan l;
        l.px = px.data(), l.stride = w, l.w = w, l.ylo = 0, l.yhi = h;
        l.i0 = -5, l.i1 = 20;
        l.y0 = 10.5f, l.xoff = 0.0f, l.slope = 0.0f, l.hw = 0.5f, l.alpha32 = 32.0f;
        l.colour = 0xFFFF, l.swap = swap, l.steep = false;
        kernels::lineSpan(l);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) TEST_ASSERT_EQUAL_HEX16(y == 10 && x < 20 ? 0xFFFF : 0, px[y * w + x]);
        std::fill(px.begin(), px.end(), 0);
        l.y0 = 10.0f, l.hw = 1.0f, l.alpha32 = 16.0f, l.colour = 0xF800, l.i0 = 30, l.i1 = 99;
        kernels::lineSpan(l);
        const uint16_t half = swap ? 0x0078 : 0x7800;  // red 15 of 31
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) TEST_ASSERT_EQUAL_HEX16((y == 9 || y == 10) && x >= 30 ? half : 0, px[y * w + x]);
        // A band of rows (drawOverlay's): only row 10 of the two.
        std::fill(px.begin(), px.end(), 0);
        l.ylo = 10, l.yhi = 20;
        kernels::lineSpan(l);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) TEST_ASSERT_EQUAL_HEX16(y == 10 && x >= 30 ? half : 0, px[y * w + x]);
        l.ylo = 0, l.yhi = h;
    }
}

static uint16_t rgb565(uint32_t c) {
    return (uint16_t)((((c >> 16) & 0xf8) << 8) | (((c >> 8) & 0xfc) << 3) | ((c & 0xff) >> 3));
}

static void renders_every_pixel_in_both_modes_and_bands_agree() {
    const Scene s = sceneOver(51.5f, -3.8f, 420);
    for (int mode = 0; mode < 2; ++mode) {
        for (int step : {0, 1, 2, 3, 4}) {
            View v;
            v.mode = mode ? ViewMode::Chase : ViewMode::Satellite;
            Style st;
            st.shadeStep = step;
            std::vector<uint16_t> a(W * H, 0xDEAD), b(W * H, 0xDEAD);
            Frame fa{a.data(), W, H, W, false}, fb{b.data(), W, H, W, false};
            // The Earth in one pass, and in two bands (as on two cores) with their own scratch.
            renderEarth(s, v, fa, 0, H, &st);
            static EarthScratch s0, s1;
            renderEarth(s, v, fb, 0, 360, &st, &s0);
            renderEarth(s, v, fb, 360, H, &st, &s1);
            TEST_ASSERT_EQUAL_MEMORY(a.data(), b.data(), a.size() * 2);
            int unwritten = 0;
            for (uint16_t p : a) unwritten += p == 0xDEAD;
            TEST_ASSERT_EQUAL_INT(0, unwritten);
            // The corner is space; the middle (satellite mode) is the Earth, bluer than space.
            TEST_ASSERT_EQUAL_HEX16(rgb565(st.space), a[0]);
            if (!mode) TEST_ASSERT_TRUE((a[(H / 2) * W + W / 2] & 31) > (rgb565(st.space) & 31) + 4);
        }
    }
    // Byte-swapped frames (M5Canvas) hold the same picture, high byte first.
    View v;
    std::vector<uint16_t> a(W * H), b(W * H);
    Frame fa{a.data(), W, H, W, false}, fb{b.data(), W, H, W, true};
    render(s, v, fa);
    render(s, v, fb);
    for (size_t i = 0; i < a.size(); i += 97) TEST_ASSERT_EQUAL_HEX16(a[i], (uint16_t)((b[i] >> 8) | (b[i] << 8)));
    // A sub-rectangle through the stride: nothing written outside it.
    std::vector<uint16_t> big(W * H, 0x1111);
    Frame sub{big.data() + 100 * W + 200, 640, 360, W, false};
    render(s, v, sub);
    TEST_ASSERT_EQUAL_HEX16(0x1111, big[99 * W + 500]);
    TEST_ASSERT_EQUAL_HEX16(0x1111, big[200 * W + 199]);
    TEST_ASSERT_EQUAL_HEX16(0x1111, big[200 * W + 840]);
    TEST_ASSERT_EQUAL_HEX16(0x1111, big[460 * W + 500]);
    TEST_ASSERT_NOT_EQUAL(0x1111, big[280 * W + 520]);
}

static void day_side_brighter_than_night_side() {
    // Sun over 0N 0E; the eye far out over 0N 90E sees the terminator down the middle:
    // the day to the left (west), the night to the right (east).
    Scene s = sceneOver(0, 90, 30000);
    s.hasHome = false;
    std::vector<uint16_t> px(W * H);
    Frame f{px.data(), W, H, W, false};
    Style st;
    st.land = false;
    st.graticule = false;
    st.stars = false;
    render(s, View{}, f, nullptr, &st);
    const Camera c = makeCamera(s, View{}, W, H);
    const int r = (int)discRadiusPx(c);
    auto blue = [&](int x) { return px[(H / 2 - 40) * W + x] & 31; };
    TEST_ASSERT_TRUE(blue(W / 2 - r / 2) > blue(W / 2 + r / 2) + 4);
}


// A turned frame (page mode's) holds the screen frame's picture turned: every pixel compared
// through the turn, both turns, both views. Only the Earth's block order and dither and the
// lines' edges may differ a little.
static void turned_frames_hold_the_same_picture() {
    for (int mode = 0; mode < 2; ++mode) {
        const Scene s = sceneOver(52.0f, -2.0f, 420);
        View v;
        v.mode = mode ? ViewMode::Chase : ViewMode::Satellite;
        std::vector<uint16_t> a((size_t)W * H), b((size_t)W * H);
        Frame fa{a.data(), W, H, W, false};
        RenderInfo ia;
        render(s, v, fa, &ia);
        for (int turn = 1; turn <= 3; turn += 2) {
            Frame fb{b.data(), H, W, H, false, turn};
            RenderInfo ib;
            render(s, v, fb, &ib);
            int far = 0;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const int px = turn == 1 ? y : H - 1 - y, py = turn == 1 ? W - 1 - x : x;
                    const uint16_t p = a[(size_t)y * W + x], q = b[(size_t)py * H + px];
                    const int dr = std::abs((p >> 11) - (q >> 11)), dg = std::abs(((p >> 5) & 63) - ((q >> 5) & 63)),
                              db = std::abs((p & 31) - (q & 31));
                    if (dr > 2 || dg > 4 || db > 2) ++far;
                }
            printf("turn %d, %s: %d of %d pixels more than a step or two apart\n", turn, mode ? "chase" : "satellite", far,
                   W * H);
            TEST_ASSERT_TRUE(far < W * H / 200);
            // The markers come back where the screen frame puts them.
            TEST_ASSERT_EQUAL(ia.subPoint.visible, ib.subPoint.visible);
            if (ia.subPoint.visible) {
                float sx, sy;
                frameToScreen(fb, ib.subPoint.x, ib.subPoint.y, sx, sy);
                TEST_ASSERT_FLOAT_WITHIN(0.01f, ia.subPoint.x, sx);
                TEST_ASSERT_FLOAT_WITHIN(0.01f, ia.subPoint.y, sy);
                float fx, fy;
                screenToFrame(fb, sx, sy, fx, fy);
                TEST_ASSERT_FLOAT_WITHIN(0.01f, ib.subPoint.x, fx);
                TEST_ASSERT_FLOAT_WITHIN(0.01f, ib.subPoint.y, fy);
            }
        }
    }
}

// The overlay as a list drawn band by band (buildOverlay, drawOverlay), each band right after
// its Earth and the bands in any order, as the Tab5's two cores draw it: the same pixels as
// render(), the same markers, in both views, a page's layout and the canvas's, bands of 12 to 96
// rows; and a list too short for the frame says so and draws nothing.
static void overlay_drawn_in_bands_is_the_same_picture() {
    static OverlayList list;
    static EarthScratch s0, s1;
    for (int mode = 0; mode < 2; ++mode) {
        Scene s = sceneOver(53.0f, -6.0f, 420);
        s.trackCount = 0;
        View v;
        v.mode = mode ? ViewMode::Chase : ViewMode::Satellite;
        for (int turn : {0, 1}) {
            const int fw = turn ? H : W, fh = turn ? W : H;
            std::vector<uint16_t> a((size_t)fw * fh), b((size_t)fw * fh, 0x1234);
            const Frame fa{a.data(), fw, fh, fw, false, turn}, fb{b.data(), fw, fh, fw, false, turn};
            RenderInfo ia, ib;
            render(s, v, fa, &ia);
            for (int band : {12, 48, 96}) {
                TEST_ASSERT_TRUE(buildOverlay(s, v, fb, list, &ib));
                // The bands from the bottom up: any order gives the same picture.
                for (int k = (fh + band - 1) / band - 1; k >= 0; --k) {
                    renderEarth(s, v, fb, k * band, std::min(fh, (k + 1) * band), nullptr, (k & 1) ? &s1 : &s0);
                    drawOverlay(list, fb, k * band, std::min(fh, (k + 1) * band));
                }
                TEST_ASSERT_EQUAL_MEMORY(a.data(), b.data(), a.size() * 2);
                TEST_ASSERT_EQUAL(ia.home.visible, ib.home.visible);
                TEST_ASSERT_EQUAL_FLOAT(ia.subPoint.x, ib.subPoint.x);
                TEST_ASSERT_EQUAL_FLOAT(ia.subPoint.y, ib.subPoint.y);
                TEST_ASSERT_EQUAL_UINT32(ia.segments, ib.segments);
                TEST_ASSERT_TRUE(list.items > 50);
            }
        }
    }
}

// A page drawn into again and again with its memory (PageMemory): its plain space is written
// only where it wasn't space already - and each time the page holds the very frame a fresh
// buffer would, with the owner's words (marked) drawn over it, as the scene moves, the words move
// and someone else draws into a page behind its back (forgotten).
static void page_memory_keeps_the_picture() {
    static PageMemory mems[3];
    static OverlayList list;
    for (int mode = 0; mode < 2; ++mode) {
        const int fw = H, fh = W;  // a page: portrait, turned
        std::vector<uint16_t> pages[3];
        for (int p = 0; p < 3; ++p) pages[p].assign((size_t)fw * fh, (uint16_t)(0x2222 * (p + 1))), mems[p].forget();
        for (int fr = 0; fr < 8; ++fr) {
            Scene s = sceneOver(52.0f + fr * 0.4f, -2.0f + fr * 0.9f, 420);
            View v;
            v.mode = mode ? ViewMode::Chase : ViewMode::Satellite;
            const int p = fr % 3;
            if (fr == 6) {  // drawn over behind the memory's back: forgotten
                std::fill(pages[1].begin(), pages[1].end(), 0x0F0F);
                mems[1].forget();
            }
            Frame f{pages[p].data(), fw, fh, fw, false, 1};
            f.memory = &mems[p];
            prepareMemory(mems[p], f);
            TEST_ASSERT_TRUE(buildOverlay(s, v, f, list));
            for (int y = 0; y < fh; y += 48) {
                renderEarth(s, v, f, y, std::min(fh, y + 48));
                drawOverlay(list, f, y, std::min(fh, y + 48));
            }
            // The words: boxes that move from frame to frame, marked.
            const int bx = 10 + 37 * fr, by = 40 + 101 * fr, bw = 60, bh = 30;
            for (int y = by; y < by + bh; ++y)
                for (int x = bx; x < bx + bw; ++x) pages[p][(size_t)y * fw + x] = 0xFFE0;
            markDrawn(mems[p], f, bx, by, bw, bh);
            std::vector<uint16_t> ref((size_t)fw * fh);
            const Frame fr2{ref.data(), fw, fh, fw, false, 1};
            render(s, v, fr2);
            for (int y = by; y < by + bh; ++y)
                for (int x = bx; x < bx + bw; ++x) ref[(size_t)y * fw + x] = 0xFFE0;
            TEST_ASSERT_EQUAL_MEMORY(ref.data(), pages[p].data(), ref.size() * 2);
        }
        // Once the pages are in use, most of a row's plain space is known: the satellite's view's
        // rows above and below the disc wholly.
        if (!mode) {
            int known = 0;
            for (int y = 0; y < fh; ++y) known += mems[0].clean[y] != 0;
            TEST_ASSERT_TRUE(known > fh / 2);
        }
    }
}

// --- Covers: the owner's buttons over the pages ----------------------------------------------------
// The Tab5's canvas as the owner draws on it: M5GFX's fillRoundRect (LGFXBase.inl at the commit
// platformio.ini pins) verbatim but for where its spans go - into a frame, turned as the page is -
// and clipped as setClipRect() clips (every span cut to the clip). An opaque block for a label.
struct CoverPainter {
    uint16_t* px;
    int fw, fh, turn;              // the frame's; the screen is fh x fw turned, fw x fh not
    int sw, sh;                    // the screen's
    int cl, cr, ct, cb;            // the clip, inclusive
    uint16_t colour = 0;
    CoverPainter(uint16_t* p, int w, int h, int t) : px(p), fw(w), fh(h), turn(t) {
        sw = t ? h : w, sh = t ? w : h;
        noClip();
    }
    void noClip() { cl = 0, cr = sw - 1, ct = 0, cb = sh - 1; }
    void clip(int x, int y, int w, int h) {  // LGFXBase::setClipRect
        if (x < 0) { w += x; x = 0; }
        if (w > sw - x) w = sw - x;
        if (w < 1) { x = 0; w = 0; }
        cl = x, cr = x + w - 1;
        if (y < 0) { h += y; y = 0; }
        if (h > sh - y) h = sh - y;
        if (h < 1) { y = 0; h = 0; }
        ct = y, cb = y + h - 1;
    }
    void put(int X, int Y) {
        const int x = turn == 1 ? Y : turn == 3 ? fw - 1 - Y : X, y = turn == 1 ? fh - 1 - X : turn == 3 ? X : Y;
        px[(size_t)y * fw + x] = colour;
    }
    void writeFillRect(int32_t x, int32_t y, int32_t w, int32_t h) {
        if (x < cl) { w += x - cl; x = cl; }
        if (w > cr + 1 - x) w = cr + 1 - x;
        if (w < 1) return;
        if (y < ct) { h += y - ct; y = ct; }
        if (h > cb + 1 - y) h = cb + 1 - y;
        if (h < 1) return;
        for (int j = y; j < y + h; ++j)
            for (int i = x; i < x + w; ++i) put(i, j);
    }
    void writeFastHLine(int32_t x, int32_t y, int32_t w) {
        if (y < ct || y > cb) return;
        if (x < cl) { w += x - cl; x = cl; }
        if (w > cr + 1 - x) w = cr + 1 - x;
        if (w < 1) return;
        for (int i = x; i < x + w; ++i) put(i, y);
    }
    void fillRoundRect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r) {
        int32_t y2 = y + r;
        int32_t y1 = y + h - r - 1;
        int32_t ddF_y = -(r << 1);
        int32_t delta = w + ddF_y;
        writeFillRect(x, y2, w, h + ddF_y);
        int32_t x0 = x + r;
        int32_t f = 1 - r;
        int32_t ddF_x = 1;
        int32_t len = 0;
        for (int32_t i = 0; i <= r; i++) {
            len++;
            if (f >= 0) {
                writeFillRect(x0 - r, y2 - i, (r << 1) + delta, len);
                writeFillRect(x0 - r, y1 + i - len + 1, (r << 1) + delta, len);
                if (i == r) break;
                len = 0;
                writeFastHLine(x0 - i, y1 + r, (i << 1) + delta);
                ddF_y += 2;
                f += ddF_y;
                writeFastHLine(x0 - i, y2 - r, (i << 1) + delta);
                r--;
            }
            ddF_x += 2;
            f += ddF_x;
        }
    }
};

// GlobeScreen's buttons: Back, the two views, the three speeds; the label a white block the size of
// Font0's at size 2 (12 x 16 a letter), centred.
struct OwnerButton {
    int x, y, w, h, r, letters;
};
static const OwnerButton kOwnerButtons[] = {{1140, 8, 124, 44, 8, 4},   {24, 650, 300, 56, 10, 18},
                                            {336, 650, 300, 56, 10, 12}, {672, 650, 110, 56, 10, 4},
                                            {794, 650, 110, 56, 10, 3},  {916, 650, 110, 56, 10, 3}};
static void labelBox(const OwnerButton& b, int dx, int& x, int& y, int& w, int& h) {
    w = 12 * b.letters, h = 16, x = b.x + dx + b.w / 2 - (w >> 1), y = b.y + b.h / 2 - (h >> 1);
}
static void paintButton(CoverPainter& p, const OwnerButton& b, int dx, bool on) {
    p.colour = on ? 0x2C17 : 0x29EA;
    p.fillRoundRect(b.x + dx, b.y, b.w, b.h, b.r);
    int x, y, w, h;
    labelBox(b, dx, x, y, w, h);
    p.colour = 0xFFFF;
    p.writeFillRect(x, y, w, h);
}
// GlobeScreen's drawn(): a screen box (2 pixels more each way) marked in the turned frame.
static void ownerDrawn(PageMemory& m, const Frame& f, int x, int y, int w, int h) {
    x -= 2, y -= 2, w += 4, h += 4;
    if (f.turn == 1)
        markDrawn(m, f, y, f.height - x - w, h, w);
    else if (f.turn == 3)
        markDrawn(m, f, f.width - y - h, x, h, w);
    else
        markDrawn(m, f, x, y, w, h);
}

// A cover's pixels are M5GFX's: coverColumn() and coverHolds() against the painter's own, for every
// radius and a spread of sizes.
static void cover_columns_are_m5gfx_round_rects() {
    for (int r = 0; r <= PageMemory::kMaxRadius; ++r)
        for (int w : {2 * r + 1, 2 * r + 2, 2 * r + 6, 3 * r + 17})
            for (int h : {2 * r + 1, 2 * r + 3, 4 * r + 9}) {
                const int fw = w + 6, fh = h + 6;
                std::vector<uint16_t> px((size_t)fw * fh, 0);
                CoverPainter p(px.data(), fw, fh, 0);
                p.colour = 1;
                p.fillRoundRect(3, 3, w, h, r);
                const Cover c{3, 3, w, h, r, 1};
                for (int x = 0; x < fw; ++x) {
                    int top = -1, bottom = -1, n = 0;
                    for (int y = 0; y < fh; ++y)
                        if (px[(size_t)y * fw + x]) top = top < 0 ? y : top, bottom = y + 1, ++n;
                    int t, b;
                    const bool in = coverColumn(c, x, t, b);
                    TEST_ASSERT_EQUAL(n > 0, in);
                    if (!in) continue;
                    TEST_ASSERT_EQUAL_INT(bottom - top, n);  // one run a column
                    TEST_ASSERT_EQUAL_INT(top, t);
                    TEST_ASSERT_EQUAL_INT(bottom, b);
                }
                TEST_ASSERT_TRUE(coverHolds(c, 3 + r, 3, w - 2 * r, h));
                TEST_ASSERT_TRUE(r == 0 || !coverHolds(c, 3, 3, 1, h));
            }
    // And in a frame, turned or not: each frame row's columns as PageMemory::CoverRows says them are
    // the painter's.
    static PageMemory m;
    for (int r : {0, 1, 2, 5, 8, 10, 17, 31})
        for (int k = 0; k < 3; ++k) {
            const int w = k == 0 ? 2 * r + 1 : k == 1 ? 3 * r + 17 : 4 * r + 9, h = k == 0 ? 2 * r + 3 : k == 1 ? 2 * r + 1 : 3 * r + 5;
            for (int turn : {0, 1, 3}) {
                const int sw = w + 20, sh = h + 20, fw = turn ? sh : sw, fh = turn ? sw : sh;
                std::vector<uint16_t> px((size_t)fw * fh, 0);
                CoverPainter p(px.data(), fw, fh, turn);
                p.colour = 1;
                p.fillRoundRect(7, 5, w, h, r);
                Frame f{px.data(), fw, fh, fw, false, turn};
                m.forget();
                prepareMemory(m, f);
                const Cover c{7, 5, w, h, r, 1};
                TEST_ASSERT_TRUE(setCovers(m, f, &c, 1));
                const PageMemory::CoverRows& cr = m.cover[0];
                for (int y = 0; y < fh; ++y) {
                    int a = -1, b = -1, n = 0;
                    for (int x = 0; x < fw; ++x)
                        if (px[(size_t)y * fw + x]) a = a < 0 ? x : a, b = x + 1, ++n;
                    const bool in = y >= cr.y0 && y < cr.y1;
                    TEST_ASSERT_EQUAL(n > 0, in);
                    TEST_ASSERT_EQUAL_INT(in ? y + 1 : 0, m.coverAt[y] ? y + 1 : 0);
                    if (!in) continue;
                    const int d = std::min(y - cr.y0, cr.y1 - 1 - y), inset = d < cr.n ? cr.inset[d] : 0;
                    TEST_ASSERT_EQUAL_INT(b - a, n);
                    TEST_ASSERT_EQUAL_INT(a, cr.x0 + inset);
                    TEST_ASSERT_EQUAL_INT(b, cr.x1 - inset);
                }
            }
        }
}

// Frame after frame over three pages in turn, GlobeScreen's buttons as covers and painted again
// only where coverToPaint() says, through the canvas's clip: each page holds what a fresh buffer
// drawn the old way would (every pixel rendered, the words over it, every button painted whole) -
// in both views, the Earth under the bar and not, stars, quick and full styles and the texture's
// per-pixel detail, bands of any size in any order, the overlay band by band and whole after
// (renderOverlay's fallback), a button's state changing, the "Home" label across the bar, a page
// drawn over behind the memory's back, the Tab5 turned over (turn 1 to 3, the memory kept), the
// covers gone for a frame and the bar moved for two. Then the same frame again and again over the
// pages: nothing of the buttons painted at all.
static void covers_keep_the_picture() {
    static PageMemory mems[3];
    static OverlayList list;
    static EarthScratch s0, s1;
    static const std::vector<uint8_t> tex = synth_earth::make(1);
    const int fw = H, fh = W;  // pages: portrait, turned
    std::vector<uint16_t> pages[3], ref((size_t)fw * fh);
    for (int p = 0; p < 3; ++p) pages[p].assign((size_t)fw * fh, (uint16_t)(0x3333 * (p + 1))), mems[p].forget();
    uint32_t seed = 12345;
    auto rnd = [&seed](int n) {
        seed = seed * 1664525u + 1013904223u;
        return (int)((seed >> 8) % (uint32_t)n);
    };
    long coverRows = 0, painted = 0;
    int steadyFrames = 0, prevTurn[3] = {}, prevDx[3] = {};
    bool prevUsed[3] = {};
    uint16_t prevKey[3][6] = {};
    constexpr int kFrames = 54, kQuiet = 6;
    for (int fr = 0; fr < kFrames + kQuiet; ++fr) {
        const bool quiet = fr >= kFrames;
        const int p = fr % 3;
        const int turn = fr < 27 || quiet ? 1 : 3;
        const bool chase = !quiet && (fr / 9) % 2 == 1;
        Scene s = sceneOver(50.0f + (quiet ? 0 : fr) * 0.3f, -6.0f + (quiet ? 0 : fr) * 0.8f, 420);
        s.trackCount = 0;
        View v;
        v.mode = chase ? ViewMode::Chase : ViewMode::Satellite;
        // The satellite's view: the disc's foot under the middle buttons (zoom 1) or well above the
        // bar (zoom 3); from outside the Earth fills the bottom of the screen.
        v.zoom = quiet || (!chase && fr % 2) ? 3.0f : 1.0f;
        if (!quiet) v.pitchDeg = (float)(rnd(9) - 4) * (chase ? 3.0f : 1.5f);
        Style st;
        if (!quiet) {
            st.blend = fr % 4 != 2;
            static const int kSteps[] = {0, 2, 3, 4, 0, 4};
            st.shadeStep = kSteps[fr % 6];
            if (fr % 5 >= 3) st.earth = tex.data(), st.earthDetailPx = 1000.0f, st.earthLevelTexels = 1e9f;
        }
        if (fr == 17) {  // drawn over behind the memory's back
            std::fill(pages[p].begin(), pages[p].end(), 0x0F0F);
            mems[p].forget();
        }
        Frame f{pages[p].data(), fw, fh, fw, false, turn};
        f.memory = &mems[p];
        prepareMemory(mems[p], f, &st);
        // The owner's buttons: none for a frame (drawn the old way), the bar moved for two.
        const int dx = fr == 41 || fr == 42 ? 3 : 0;
        const int speed = quiet ? 0 : (fr / 13) % 3;
        const bool useCovers = fr != 40;
        Cover covers[6];
        bool on[6];
        for (int i = 0; i < 6; ++i) {
            const OwnerButton& b = kOwnerButtons[i];
            const int bx = b.x + (i ? dx : 0);
            on[i] = i == 1 ? !chase : i == 2 ? chase : i >= 3 && i - 3 == speed;
            covers[i] = Cover{bx, b.y, b.w, b.h, b.r, (uint16_t)(1 + 2 * i + on[i])};
            int lx, ly, lw, lh;
            labelBox(b, i ? dx : 0, lx, ly, lw, lh);
            TEST_ASSERT_TRUE(coverHolds(covers[i], lx, ly, lw, lh));
        }
        TEST_ASSERT_TRUE(setCovers(mems[p], f, covers, useCovers ? 6 : 0));
        // The frame: bands of 12 to 96 rows in a random order; the overlay drawn into each, or (now
        // and then) whole after them as for a list too short.
        const bool listed = fr % 5 != 1;
        if (listed) TEST_ASSERT_TRUE(buildOverlay(s, v, f, list, nullptr, &st));
        int bands[128], nb = 0;
        for (int y = 0; y < fh;) {
            const int rows = 12 * (1 + rnd(8));
            bands[nb++] = y | (std::min(fh, y + rows) << 16);
            y += rows;
        }
        for (int i = nb - 1; i > 0; --i) std::swap(bands[i], bands[rnd(i + 1)]);
        for (int i = 0; i < nb; ++i) {
            const int y0 = bands[i] & 0xffff, y1 = bands[i] >> 16;
            renderEarth(s, v, f, y0, y1, &st, i & 1 ? &s1 : &s0);
            if (listed) drawOverlay(list, f, y0, y1);
        }
        if (!listed) renderOverlay(s, v, f, nullptr, &st);
        // The owner's words: the "Home" label, across the bar now and then, then the buttons.
        const int hx = 60 + (fr * 157) % 1000, hy = quiet ? 300 : 560 + (fr * 37) % 150, hw = 48, hh = 16;
        CoverPainter pp(pages[p].data(), fw, fh, turn);
        pp.colour = 0xFFE0;
        pp.writeFillRect(hx, hy, hw, hh);
        ownerDrawn(mems[p], f, hx, hy, hw, hh);
        int paintedNow = 0;
        for (int i = 0; i < 6; ++i) {
            const OwnerButton& b = kOwnerButtons[i];
            const int bdx = i ? dx : 0;
            if (!useCovers) {
                ownerDrawn(mems[p], f, b.x + bdx, b.y, b.w, b.h);
                paintButton(pp, b, bdx, on[i]);
                continue;
            }
            int next = 0, x, y, w, h;
            while (coverToPaint(mems[p], f, i, next, x, y, w, h)) {
                pp.clip(x, y, w, h);
                paintButton(pp, b, bdx, on[i]);
                paintedNow += turn ? w : h;
            }
            pp.noClip();
            coverPainted(mems[p], f, i);
            coverRows += b.w;
        }
        painted += paintedNow;
        // With the page's buttons as they were the last time it was drawn, only the columns under the
        // label (its box as drawn() marks it) are painted again: the Earth, the lines and the stars
        // never make the owner paint.
        bool steady = useCovers && prevUsed[p] && prevTurn[p] == turn && prevDx[p] == dx && fr != 17;
        int expected = 0;
        for (int i = 0; i < 6; ++i) {
            const OwnerButton& b = kOwnerButtons[i];
            steady = steady && prevKey[p][i] == covers[i].key;
            const int bx = b.x + (i ? dx : 0);
            if (hy - 2 < b.y + b.h && hy + hh + 2 > b.y)
                expected += std::max(0, std::min(hx + hw + 2, bx + b.w) - std::max(hx - 2, bx));
        }
        if (steady) TEST_ASSERT_EQUAL_INT(expected, paintedNow);
        steadyFrames += steady;
        prevUsed[p] = useCovers, prevTurn[p] = turn, prevDx[p] = dx;
        for (int i = 0; i < 6; ++i) prevKey[p][i] = covers[i].key;
        // The same frame the old way, into a fresh buffer.
        std::fill(ref.begin(), ref.end(), (uint16_t)0xDEAD);
        const Frame fref{ref.data(), fw, fh, fw, false, turn};
        render(s, v, fref, nullptr, &st);
        CoverPainter rp(ref.data(), fw, fh, turn);
        rp.colour = 0xFFE0;
        rp.writeFillRect(hx, hy, hw, hh);
        for (int i = 0; i < 6; ++i) paintButton(rp, kOwnerButtons[i], i ? dx : 0, on[i]);
        size_t diff = 0;
        while (diff < ref.size() && ref[diff] == pages[p][diff]) ++diff;
        if (diff < ref.size()) {
            char msg[160];
            snprintf(msg, sizeof msg, "frame %d (page %d, turn %d, %s): frame pixel (%d, %d) is %04x, not %04x", fr, p,
                     turn, chase ? "chase" : "satellite", (int)(diff % fw), (int)(diff / fw), pages[p][diff], ref[diff]);
            TEST_FAIL_MESSAGE(msg);
        }
        // The same frame again on every page, nothing over the bar: no button painted at all.
        if (fr >= kFrames + 3) TEST_ASSERT_EQUAL_INT(0, paintedNow);
    }
    printf("covers: %ld of %ld button columns painted again over %d frames (%d with the buttons as they were)\n",
           painted, coverRows, kFrames + kQuiet, steadyFrames);
    TEST_ASSERT_TRUE(steadyFrames >= 15);
}

// Not turned (turn 0), a cover's rows are the screen's: the bar's buttons share them, so setCovers()
// refuses them all together. A 960-pixel frame (PageMemory's widest), Back moved into it, Back and
// the last speed button (cut by the frame's edge) as covers and the rest drawn as without (marked,
// painted whole) over the same rows: the same picture, and the same quiet once nothing changes.
static void covers_keep_the_picture_unturned() {
    static PageMemory mems[3];
    const int fw = PageMemory::kMaxWidth, fh = H;
    OwnerButton buttons[6];
    for (int i = 0; i < 6; ++i) buttons[i] = kOwnerButtons[i];
    buttons[0].x = fw - 140;
    const int covered[2] = {0, 5};
    std::vector<uint16_t> pages[3], ref((size_t)fw * fh);
    for (int p = 0; p < 3; ++p) pages[p].assign((size_t)fw * fh, (uint16_t)0x4444), mems[p].forget();
    for (int fr = 0; fr < 9; ++fr) {
        const int p = fr % 3;
        const Scene s = sceneOver(50.0f + fr * 0.5f, -6.0f, 420);
        View v;
        v.mode = fr % 2 ? ViewMode::Chase : ViewMode::Satellite;
        if (fr >= 6) v = View{}, v.zoom = 3.0f;
        Style st;
        Frame f{pages[p].data(), fw, fh, fw, false, 0};
        f.memory = &mems[p];
        prepareMemory(mems[p], f, &st);
        bool on[6];
        Cover covers[6];
        for (int i = 0; i < 6; ++i) {
            const OwnerButton& b = buttons[i];
            on[i] = i == 5 && fr < 4;  // one toggles
            covers[i] = Cover{b.x, b.y, b.w, b.h, b.r, (uint16_t)(1 + 2 * i + on[i])};
        }
        if (fr == 0) TEST_ASSERT_FALSE(setCovers(mems[p], f, covers, 6));
        const Cover two[2] = {covers[covered[0]], covers[covered[1]]};
        TEST_ASSERT_TRUE(setCovers(mems[p], f, two, 2));
        renderEarth(s, v, f, 0, 360, &st);
        renderEarth(s, v, f, 360, fh, &st);
        renderOverlay(s, v, f, nullptr, &st);
        CoverPainter pp(pages[p].data(), fw, fh, 0);
        int paintedNow = 0;
        for (int i = 0; i < 6; ++i) {
            const OwnerButton& b = buttons[i];
            const int k = i == covered[0] ? 0 : i == covered[1] ? 1 : -1;
            if (k < 0) {
                ownerDrawn(mems[p], f, b.x, b.y, b.w, b.h);
                paintButton(pp, b, 0, on[i]);
                continue;
            }
            int next = 0, x, y, w, h;
            while (coverToPaint(mems[p], f, k, next, x, y, w, h)) {
                pp.clip(x, y, w, h);
                paintButton(pp, b, 0, on[i]);
                paintedNow += h;
            }
            pp.noClip();
            coverPainted(mems[p], f, k);
        }
        const Frame fref{ref.data(), fw, fh, fw, false, 0};
        render(s, v, fref, nullptr, &st);
        CoverPainter rp(ref.data(), fw, fh, 0);
        for (int i = 0; i < 6; ++i) paintButton(rp, buttons[i], 0, on[i]);
        TEST_ASSERT_EQUAL_MEMORY(ref.data(), pages[p].data(), ref.size() * 2);
        if (fr >= 7) TEST_ASSERT_EQUAL_INT(0, paintedNow);
    }
}

// --- The Earth texture ----------------------------------------------------------------------------
static const std::vector<uint8_t>& synthEarth() {
    static const std::vector<uint8_t> t = synth_earth::make(1);
    return t;
}

// The textured shading's C gives the P4's bits on this host too: shade_kat.h's spans with
// synth_earth.h's texture at both levels, their colours and TexRay; tools/globe_pie_check (check
// kat) gives the same hash with the P4's C and with its assembly (globe_shade_tex_fpu) under qemu.
static void textured_shading_gives_the_p4s_bits() {
    static shade_kat::Span sp[shade_kat::kSpans];
    shade_kat::spans(sp);
    uint32_t h = 2166136261u;
    for (int level = 0; level < 2; ++level)
        for (const shade_kat::Span& s : sp) {
            kernels::ShadeParams p = s.p;
            TEST_ASSERT_TRUE(kernels::texLevel(synthEarth().data(), level, p.tex));
            shade_kat::texLook(p.tex);
            int16_t r[400], g[400], b[400];
            kernels::TexRay x[400];
            kernels::shadeSpan(p, s.u0, s.du, s.n, r, g, b, x);
            h = shade_kat::hashRays(x, s.n, shade_kat::hash(r, g, b, s.n, h));
        }
    TEST_ASSERT_EQUAL_HEX32(shade_kat::kExpectedTex, h);
}

// The texture's per-pixel detail with no share (m 0) draws the blend's pixels exactly, from the
// columns blockRow4C leaves (rows4Cols) and from a pixel row's own (lerpColumnsC's), in both byte
// orders; with a share it changes them, and only in its own blocks.
static void texture_detail_is_the_blend_plus_the_detail() {
    static EarthScratch::Row top, bot;
    uint32_t seed = 12345;
    auto rnd = [&seed]() { return seed = seed * 1664525u + 1013904223u; };
    for (int i = 0; i < EarthScratch::kCols; ++i) {
        top.r[i] = (int16_t)(rnd() % 1985), top.g[i] = (int16_t)(rnd() % 4033), top.b[i] = (int16_t)(rnd() % 1985);
        bot.r[i] = (int16_t)(rnd() % 1985), bot.g[i] = (int16_t)(rnd() % 4033), bot.b[i] = (int16_t)(rnd() % 1985);
    }
    constexpr int Wd = 160, Hd = 4, bxa = 3, bxb = 37;
    int32_t th4[4][8];
    const uint8_t bay[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 8; ++k) th4[r][k] = (bay[r][k & 3] << 10) + 8;
    kernels::TexParams tp;
    TEST_ASSERT_TRUE(kernels::texLevel(synthEarth().data(), 0, tp));
    static int32_t work[kernels::kWork4];
    for (int swap = 0; swap < 2; ++swap)
        for (int m : {0, 200}) {
            std::vector<uint16_t> blend(Wd * Hd), det(Wd * Hd);
            kernels::blockRow4C(top.r, bot.r, EarthScratch::kCols, bxa, bxb, Wd, Hd, th4, swap != 0, blend.data(), Wd, work);
            det = blend;
            kernels::DetailBlock blk[3];
            const int bx[3] = {bxa, 10, bxb - 1};
            for (int i = 0; i < 3; ++i) {
                kernels::DetailBlock& d = blk[i];
                d.face = tp.level + 2 * (size_t)tp.faceBytes;
                d.px = det.data() + 4 * bx[i];
                d.col = bx[i] - bxa;
                d.m = m;
                d.iu = 300 + 40 * i, d.iuK = 13, d.iuR = 2, d.iuKR = 1;
                d.iv = 500, d.ivK = -3, d.ivR = 11, d.ivKR = 0;
                d.y = 1000 << 10, d.yK = 3 << 10, d.yR = -(5 << 10), d.yKR = 1 << 10;
            }
            kernels::DetailArgs a;
            a.blocks = blk, a.n = 3;
            a.cols = kernels::rows4Cols(work), a.chanStride = 4 * kernels::kWorkCols4, a.rowStride = kernels::kWorkCols4;
            a.rowBytes = tp.rowBytes, a.stride = Wd, a.r0 = 0, a.rows = Hd, a.swap = swap;
            for (int r = 0; r < 4; ++r)
                for (int k = 0; k < 4; ++k) a.th[r][k] = th4[r][k];
            kernels::detailBlocksC(a);
            int changed = 0, outside = 0;
            for (int y = 0; y < Hd; ++y)
                for (int x = 0; x < Wd; ++x) {
                    const bool mine = x / 4 == bx[0] || x / 4 == bx[1] || x / 4 == bx[2];
                    const bool d = det[(size_t)y * Wd + x] != blend[(size_t)y * Wd + x];
                    changed += d;
                    outside += d && !mine;
                }
            TEST_ASSERT_EQUAL_INT(0, outside);
            if (m == 0)
                TEST_ASSERT_EQUAL_INT(0, changed);
            else
                TEST_ASSERT_TRUE(changed > 8);
            // A pixel row at a time from its own columns (the wide frames' way): the same pixels.
            if (m == 0) {
                std::vector<uint16_t> row(Wd * Hd);
                kernels::blockRow4C(top.r, bot.r, EarthScratch::kCols, bxa, bxb, Wd, Hd, th4, swap != 0, row.data(), Wd,
                                    work);
                for (int r = 0; r < Hd; ++r) {
                    int32_t c[3][EarthScratch::kCols];
                    const int fy = 32 + 64 * r;
                    kernels::lerpColumnsC(top.r, bot.r, fy, EarthScratch::kCols, c[0]);
                    kernels::lerpColumnsC(top.g, bot.g, fy, EarthScratch::kCols, c[1]);
                    kernels::lerpColumnsC(top.b, bot.b, fy, EarthScratch::kCols, c[2]);
                    for (int i = 0; i < 3; ++i) blk[i].px = row.data() + 4 * bx[i], blk[i].col = bx[i];
                    a.cols = c[0], a.chanStride = EarthScratch::kCols, a.rowStride = 0, a.r0 = r, a.rows = 1;
                    kernels::detailBlocksC(a);
                }
                TEST_ASSERT_EQUAL_MEMORY(blend.data(), row.data(), blend.size() * 2);
            }
        }
}

// The detail goes only where the texels are smaller than Style::earthDetailPx and only by day: the
// synthetic texture's texels are about 180 pixels wide at the disc's middle in the ISS's view, so
// at 4 pixels only the rim changes; and seen from far out (the Sun over 0N 0E, the eye over 0N
// 90E: day on the left, night on the right) at 1000 pixels the day side does, never the night side.
static void texture_detail_only_where_texels_are_small_and_by_day() {
    Scene s = sceneOver(0, 90, 420);
    s.hasHome = false;
    std::vector<uint16_t> none(W * H), some(W * H);
    Frame fn{none.data(), W, H, W, false}, fs{some.data(), W, H, W, false};
    Style st;
    st.earth = synthEarth().data();
    st.stars = st.graticule = false;
    const Camera c = makeCamera(s, View{}, W, H);
    const float rad = discRadiusPx(c);
    Style a = st, b = st;
    a.earthDetailPx = 0;
    render(s, View{}, fn, nullptr, &a);
    b.earthDetailPx = 4;
    render(s, View{}, fs, nullptr, &b);
    int inner = 0, rim = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const float d = std::hypot(x + 0.5f - c.cx, y + 0.5f - c.cy) / rad;
            const bool diff = none[(size_t)y * W + x] != some[(size_t)y * W + x];
            if (d < 0.7f) inner += diff;
            if (d > 0.9f) rim += diff;
        }
    TEST_ASSERT_EQUAL_INT(0, inner);
    TEST_ASSERT_TRUE(rim > 50);
    s = sceneOver(0, 90, 30000);
    s.hasHome = false;
    const Camera far = makeCamera(s, View{}, W, H);
    const float frad = discRadiusPx(far);
    render(s, View{}, fn, nullptr, &a);
    b.earthDetailPx = 1000;
    render(s, View{}, fs, nullptr, &b);
    int day = 0, night = 0;
    for (int y = H / 2 - (int)frad / 2; y < H / 2 + (int)frad / 2; ++y)
        for (int x = (int)(far.cx - frad); x < (int)(far.cx + frad); ++x) {
            const bool diff = none[(size_t)y * W + x] != some[(size_t)y * W + x];
            if (x < far.cx - frad / 3) day += diff;
            if (x > far.cx + frad / 3) night += diff;
        }
    TEST_ASSERT_TRUE(day > 1000);
    TEST_ASSERT_EQUAL_INT(0, night);
}

// With the texture every pixel is written, in both views and every ray spacing, and two bands
// draw the same frame as one; a file this code doesn't read (another magic, version, texel size,
// a level past its end) draws the flat look exactly.
static void texture_renders_and_falls_back_to_flat() {
    const Scene s = sceneOver(48.0f, 8.0f, 420);
    for (int mode = 0; mode < 2; ++mode) {
        for (int step : {0, 1, 2, 3, 4}) {
            View v;
            v.mode = mode ? ViewMode::Chase : ViewMode::Satellite;
            Style st;
            st.shadeStep = step;
            st.earth = synthEarth().data();
            std::vector<uint16_t> a(W * H, 0xDEAD), b(W * H, 0xDEAD), flat(W * H);
            Frame fa{a.data(), W, H, W, false}, fb{b.data(), W, H, W, false};
            renderEarth(s, v, fa, 0, H, &st);
            static EarthScratch s0, s1;
            renderEarth(s, v, fb, 0, 360, &st, &s0);
            renderEarth(s, v, fb, 360, H, &st, &s1);
            TEST_ASSERT_EQUAL_MEMORY(a.data(), b.data(), a.size() * 2);
            int unwritten = 0;
            for (uint16_t p : a) unwritten += p == 0xDEAD;
            TEST_ASSERT_EQUAL_INT(0, unwritten);
            Style plain = st;
            plain.earth = nullptr;
            Frame ff{flat.data(), W, H, W, false};
            renderEarth(s, v, ff, 0, H, &plain);
            TEST_ASSERT_TRUE(memcmp(a.data(), flat.data(), a.size() * 2) != 0);  // the texture shows
        }
    }
    View v;
    Style plain, bad;
    std::vector<uint16_t> a(W * H), b(W * H);
    Frame fa{a.data(), W, H, W, false}, fb{b.data(), W, H, W, false};
    render(s, v, fa, nullptr, &plain);
    for (int k = 0; k < 5; ++k) {
        std::vector<uint8_t> t = synthEarth();
        if (k == 0) t[0] = 'X';                    // magic
        if (k == 1) t[4] = 2;                      // version
        if (k == 2) t[8] = 3;                      // bytes a texel
        if (k == 3) t[28] = t[29] = 0;             // the total shorter than the levels
        if (k == 4) t[32] = 7;                     // N against the stride
        bad.earth = t.data();
        RenderInfo info;
        render(s, v, fb, &info, &bad);
        TEST_ASSERT_EQUAL_MEMORY(a.data(), b.data(), a.size() * 2);
        TEST_ASSERT_EQUAL_INT(-1, info.earthLevel);
    }
}

// The level: 0 while the rays are less than Style::earthLevelTexels level-0 texels apart at the
// ground nearest the eye, 1 beyond; RenderInfo says which (-1 without a texture). The synthetic
// texture's texels are 330 km, so a tenth of one: the ISS's view 7 km, zoom 3 39 km.
static void texture_level_by_ray_spacing() {
    const Scene s = sceneOver(48.0f, 8.0f, 420);
    std::vector<uint16_t> px(W * H);
    Frame f{px.data(), W, H, W, false};
    Style st;
    st.earth = synthEarth().data();
    st.earthLevelTexels = 0.1f;
    View v;
    RenderInfo info;
    render(s, v, f, &info, &st);
    TEST_ASSERT_EQUAL_INT(0, info.earthLevel);
    v.zoom = 3;
    render(s, v, f, &info, &st);
    TEST_ASSERT_EQUAL_INT(1, info.earthLevel);
    v.mode = ViewMode::Chase;
    v.zoom = 1;
    render(s, v, f, &info, &st);
    TEST_ASSERT_EQUAL_INT(0, info.earthLevel);
    st.earth = nullptr;
    render(s, v, f, &info, &st);
    TEST_ASSERT_EQUAL_INT(-1, info.earthLevel);
}

// The switches do what they say, where they say: the lights only on the night side, the relief
// only on the day side, the coastlines' and graticule's fade by day only. The Sun over 0N 0E, the
// eye far out over 0N 90E: day on the left, night on the right.
static void texture_switches() {
    Scene s = sceneOver(0, 90, 30000);
    s.hasHome = false;
    std::vector<uint16_t> on(W * H), off(W * H);
    Frame fon{on.data(), W, H, W, false}, foff{off.data(), W, H, W, false};
    const Camera c = makeCamera(s, View{}, W, H);
    const int r = (int)discRadiusPx(c);
    // Pixels that differ in the disc's left (day) and right (night) thirds.
    auto differ = [&](int& day, int& night) {
        day = night = 0;
        for (int y = H / 2 - r / 2; y < H / 2 + r / 2; ++y)
            for (int x = W / 2 - r; x < W / 2 + r; ++x) {
                const bool d = on[(size_t)y * W + x] != off[(size_t)y * W + x];
                if (x < W / 2 - r / 3) day += d;
                if (x > W / 2 + r / 3) night += d;
            }
    };
    Style st;
    st.earth = synthEarth().data();
    st.stars = st.graticule = false;
    st.coastDayAlpha = 1;
    int day, night;
    Style a = st, b = st;
    b.earthLights = false;
    render(s, View{}, fon, nullptr, &a);
    render(s, View{}, foff, nullptr, &b);
    differ(day, night);
    TEST_ASSERT_EQUAL_INT(0, day);
    TEST_ASSERT_TRUE(night > 1000);
    b = st, b.earthRelief = false;
    render(s, View{}, foff, nullptr, &b);
    differ(day, night);
    TEST_ASSERT_TRUE(day > 1000);
    TEST_ASSERT_EQUAL_INT(0, night);
    b = st, b.coastDayAlpha = 0.2f;
    render(s, View{}, foff, nullptr, &b);
    differ(day, night);
    TEST_ASSERT_TRUE(day > 100);
    TEST_ASSERT_EQUAL_INT(0, night);
}

// --- Live clouds ---------------------------------------------------------------------------------
static const std::vector<uint8_t>& synthClouds() {
    static const std::vector<uint8_t> c = synth_clouds::make(1);
    return c;
}

// The clouds' C gives the P4's bits on this host too: shade_kat.h's spans with synth_earth.h's
// texture and synth_clouds.h's map, both levels, without and with the shadows; tools/globe_pie_check
// (check kat) gives the same hash with the P4's C and its assembly (globe_shade_texc_fpu, _texs_fpu).
static void clouds_shading_gives_the_p4s_bits() {
    static shade_kat::Span sp[shade_kat::kSpans];
    shade_kat::spans(sp);
    uint32_t h = 2166136261u;
    for (int shadows = 0; shadows < 2; ++shadows)
        for (int level = 0; level < 2; ++level)
            for (const shade_kat::Span& s : sp) {
                kernels::ShadeParams p = s.p;
                TEST_ASSERT_TRUE(kernels::texLevel(synthEarth().data(), level, p.tex));
                shade_kat::texLook(p.tex);
                TEST_ASSERT_TRUE(shade_kat::cloudsLook(p, synthClouds().data(), level, shadows != 0));
                int16_t r[400], g[400], b[400];
                kernels::TexRay x[400];
                kernels::shadeSpan(p, s.u0, s.du, s.n, r, g, b, x);
                h = shade_kat::hashRays(x, s.n, shade_kat::hash(r, g, b, s.n, h));
            }
    TEST_ASSERT_EQUAL_HEX32(shade_kat::kExpectedClouds, h);
}

// The tables: no opacity below kCloudMinV, rising to 0.97 at cloudiness 1 (v 128 on); brightness
// 0.76 up to cloudiness 1, then to 1 at 2.
static void cloud_table_as_documented() {
    const float* t = kernels::cloudTable();
    for (int v = 0; v < kernels::kCloudMinV; ++v) TEST_ASSERT_EQUAL_FLOAT(0.0f, t[2 * v]);
    TEST_ASSERT_TRUE(t[2 * kernels::kCloudMinV] > 0 && t[2 * kernels::kCloudMinV] < 0.005f);
    for (int v = kernels::kCloudMinV + 1; v < 256; ++v) TEST_ASSERT_TRUE(t[2 * v] >= t[2 * v - 2]);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.97f, t[2 * 128]);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.97f, t[2 * 255]);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.76f, t[2 * 100 + 1]);
    TEST_ASSERT_FLOAT_WITHIN(1e-3f, 1.0f, t[2 * 255 + 1]);
}

// The shading's set-up made once for a frame's rows (prepareShade, shadeRow: what renderEarth() does)
// gives every span's bits as shadeSpan() making it all for the span: shade_kat.h's four rows of one
// frame, flat, textured (both levels) and with clouds (with and without their shadows).
static void shade_row_is_shade_span() {
    static shade_kat::Span sp[shade_kat::kSpans];
    shade_kat::spans(sp);
    for (int look = 0; look < 6; ++look) {
        kernels::ShadeParams frame = sp[0].p;
        if (look > 0) {
            TEST_ASSERT_TRUE(kernels::texLevel(synthEarth().data(), look & 1, frame.tex));
            shade_kat::texLook(frame.tex);
            if (look >= 2) TEST_ASSERT_TRUE(shade_kat::cloudsLook(frame, synthClouds().data(), look & 1, look >= 4));
        }
        kernels::ShadePrep prep;
        kernels::prepareShade(frame, prep);
        for (const shade_kat::Span& s : sp) {
            kernels::ShadeParams row = frame;  // the frame's, with this row's own fields
            row.A = s.p.A, row.eA = s.p.eA, row.v2 = s.p.v2;
            int16_t r[400], g[400], b[400], r2[400], g2[400], b2[400];
            kernels::TexRay x[400], x2[400];
            std::memset(x, 0, sizeof x), std::memset(x2, 0, sizeof x2);
            kernels::shadeSpan(row, s.u0, s.du, s.n, r, g, b, x);
            kernels::shadeRow(prep, row, s.u0, s.du, s.n, r2, g2, b2, x2);
            TEST_ASSERT_EQUAL_INT16_ARRAY(r, r2, s.n);
            TEST_ASSERT_EQUAL_INT16_ARRAY(g, g2, s.n);
            TEST_ASSERT_EQUAL_INT16_ARRAY(b, b2, s.n);
            if (look > 0) TEST_ASSERT_EQUAL_MEMORY(x, x2, sizeof(kernels::TexRay) * s.n);
        }
    }
}

// The clouds' light by the Sun's height (kernels::CloudLight, CLOUDS.md 11.7) against the formula it
// stands for, cc = kc cb X + (1 - kc) night: within 0.6 of 255 across the twilight band for every
// brightness, P and N zero where they should be at its ends, and a look made once: the same look
// again leaves the table alone.
static void cloud_light_matches_the_formula() {
    kernels::ShadeParams p;
    p.tw = std::sin(6.0f * kDeg), p.invTw = 0.5f / p.tw;
    const kernels::TexParams& x = p.tex;
    static kernels::CloudLight L;
    kernels::cloudLight(p, L);
    const float full[3] = {31.0f * 64, 63.0f * 64, 31.0f * 64};
    const float day[3] = {x.cloudDay.r, x.cloudDay.g, x.cloudDay.b}, sun[3] = {x.cloudSunset.r, x.cloudSunset.g, x.cloudSunset.b};
    const float night[3] = {x.cloudNight.r, x.cloudNight.g, x.cloudNight.b};
    const double lo = -(x.cloudLift + p.tw), hi = 1.0 / (1.0 / x.cloudDiffuseSd) - x.cloudLift + 0.01;
    double worst = 0;
    for (double sd = lo + 1e-4; sd < hi - 1e-4; sd += 1e-4) {
        const float t = std::fma((float)sd, L.scale, L.off);
        TEST_ASSERT_TRUE(t > 0 && t < kernels::kCloudLightN);
        const float* e = L.e + 8 * (int)t;
        const double tk = std::min(std::max((sd + x.cloudLift) * p.invTw + 0.5, 0.0), 1.0), kc = tk * tk * (3 - 2 * tk);
        const double sdl = std::max(sd + x.cloudLift, 0.0);
        const double D = x.cloudDiffuseMin + (x.cloudDiffuseMax - x.cloudDiffuseMin) * std::min(sdl / x.cloudDiffuseSd, 1.0);
        const double warm = std::max(1.0 - x.cloudSunsetW * sdl, 0.0);
        for (float cb = 0.76f; cb <= 1.0f; cb += 0.06f)
            for (int c = 0; c < 3; ++c) {
                const double X = day[c] * (1.0 + warm * (sun[c] - 1.0));
                const double want = kc * D * cb * X + (1.0 - kc) * night[c];
                const double got = (cb * e[c] + e[4 + c]) / full[c];
                worst = std::max(worst, std::fabs(got - want) * 255.0);
            }
    }
    TEST_ASSERT_TRUE(worst < 0.6);
    // Its ends: at the night's edge little light, by the high Sun's no night left.
    TEST_ASSERT_TRUE(L.e[0] < 0.01f * full[0] && std::fabs(L.e[4] - night[0] * full[0]) < 0.01f * full[0]);
    const float* top = L.e + 8 * (kernels::kCloudLightN - 1);
    TEST_ASSERT_TRUE(top[4] < 1e-3f * full[0] && std::fabs(top[0] - day[0] * x.cloudDiffuseMax * full[0]) < 0.01f * full[0]);
    // Made for a look once: the same look again changes nothing, another look remakes it.
    const float e5 = L.e[8 * 300 + 1];
    L.e[8 * 300 + 1] = -1;
    kernels::cloudLight(p, L);
    TEST_ASSERT_EQUAL_FLOAT(-1.0f, L.e[8 * 300 + 1]);
    p.tex.cloudLift = 0.05f;
    kernels::cloudLight(p, L);
    TEST_ASSERT_TRUE(L.e[8 * 300 + 1] >= 0 && L.e[8 * 300 + 1] != e5);
}

// The texture's night (EARTH_TEXTURE.md 6.3): far darker than the day, the sea a navy below the land,
// and a town's light rolling off: the brightest light on the darkest ground stays within full scale
// on both levels (level 1's gain held so that its capped code 155 can't pass it).
static void textured_night_is_dark_and_its_lights_roll_off() {
    Scene s = sceneOver(0, 90, 30000);  // the Sun over 0N 0E: the day to the left, the night to the right
    s.hasHome = false;
    std::vector<uint16_t> px(W * H);
    Frame f{px.data(), W, H, W, false};
    Style st;
    st.graticule = false, st.stars = false, st.land = false;
    const Camera c = makeCamera(s, View{}, W, H);
    const int r = (int)discRadiusPx(c);
    // Every texel (both levels) the open sea at its shallowest, (30, 104, 150), no lights: its night is
    // a navy (5, 12, 27) with the footprint's lift, where the flat colours' night took it to (19, 37, 59).
    std::vector<uint8_t> sea = synthEarth();
    for (int level = 0; level < 2; ++level) {
        kernels::TexParams tp;
        TEST_ASSERT_TRUE(kernels::texLevel(sea.data(), level, tp));
        uint8_t* face0 = const_cast<uint8_t*>(tp.level);  // in `sea`
        const uint16_t c565 = (30 >> 3) << 11 | (104 >> 2) << 5 | (150 >> 3);
        for (int fc = 0; fc < 6; ++fc)
            for (int t = 0; t < (tp.n + 2) * (tp.n + 2); ++t) {
                uint8_t* q = face0 + (size_t)fc * tp.faceBytes + 4 * t;
                q[0] = c565 & 255, q[1] = c565 >> 8, q[2] = 255, q[3] = 0;
            }
    }
    st.earth = sea.data();
    renderEarth(s, View{}, f, 0, H, &st);  // the Earth alone, no lines over it
    int rs = 0, gs = 0, bs = 0, n = 0;
    for (int y = H / 2 - 60; y < H / 2 + 60; ++y)
        for (int x = W / 2 + r / 3; x < W / 2 + r / 2; ++x, ++n) {
            const uint16_t v = px[y * W + x];
            rs += (v >> 11) & 31, gs += (v >> 5) & 63, bs += v & 31;
        }
    const float R = rs * 255.0f / 31 / n, G = gs * 255.0f / 63 / n, B = bs * 255.0f / 31 / n;
    TEST_ASSERT_TRUE(R < 8 && G < 15 && B > 24 && B < 31 && B > 1.8f * G);
    st.earth = synthEarth().data();
    // The lights at their brightest over the night side - every level-0 texel's code 255, every level
    // 1 texel's 155 (its cap) - roll off: the screen blend's lg stays within 1, so no channel passes the
    // lights' colour at full scale (green: at lg 1, 0.82 of 63 and 0.18 of the night's own, 52.2, the
    // dither's 15/16 of a step on top: 53 at most; an lg of 1.1, level 1's gain before it was held,
    // would give 57).
    for (int level = 0; level < 2; ++level) {
        std::vector<uint8_t> lit = synthEarth();
        kernels::TexParams tp;
        TEST_ASSERT_TRUE(kernels::texLevel(lit.data(), level, tp));
        uint8_t* face0 = const_cast<uint8_t*>(tp.level);  // in `lit`
        for (int fc = 0; fc < 6; ++fc)
            for (int t = 0; t < (tp.n + 2) * (tp.n + 2); ++t) face0[(size_t)fc * tp.faceBytes + 4 * t + 3] = level ? 155 : 255;
        Style lv = st;
        lv.earth = lit.data();
        lv.footprintFill = false;
        lv.earthLevelTexels = level ? 0.0f : 1e9f;
        RenderInfo info;
        render(s, View{}, f, &info, &lv);
        TEST_ASSERT_EQUAL_INT(level, info.earthLevel);
        renderEarth(s, View{}, f, 0, H, &lv);  // the Earth alone, no lines over it
        int greenMax = 0;
        for (int y = H / 2 - 60; y < H / 2 + 60; ++y)
            for (int x = W / 2 + r / 4; x < W / 2 + r / 2; ++x) greenMax = std::max(greenMax, (px[y * W + x] >> 5) & 63);
        TEST_ASSERT_TRUE(greenMax >= 44 && greenMax <= 53);
    }
}

// No clouds is the picture as without them, bit for bit: a clear map (every byte 0), a map whose
// opacity is faded to nothing, and maps this code doesn't take (another magic or version, level 1
// not a quarter of level 0, levels not the texture's N) - and with the flat colours (no texture)
// clouds are never drawn. RenderInfo says whether they were.
static void no_clouds_is_the_picture_without_them() {
    const Scene s = sceneOver(48.0f, 8.0f, 420);
    for (int mode = 0; mode < 2; ++mode) {
        View v;
        v.mode = mode ? ViewMode::Chase : ViewMode::Satellite;
        Style plain;
        plain.earth = synthEarth().data();
        std::vector<uint16_t> a(W * H), b(W * H);
        Frame fa{a.data(), W, H, W, false}, fb{b.data(), W, H, W, false};
        RenderInfo info;
        render(s, v, fa, &info, &plain);
        TEST_ASSERT_FALSE(info.clouds);
        std::vector<uint8_t> clear = synthClouds();
        std::fill(clear.begin() + 64, clear.end(), 0);
        for (int k = 0; k < 7; ++k) {
            std::vector<uint8_t> c = synthClouds();
            Style st = plain;
            st.cloudShadows = (k & 1) != 0;
            if (k <= 1) c = clear;
            if (k == 2) st.cloudOpacity = 0;
            if (k == 3) c[0] = 'X';
            if (k == 4) c[4] = 2;
            if (k == 5) c[16] = 16, c[18] = 18;                   // level 0 16 a face: not 4 times level 1
            if (k == 6) c[28] = 4, c[30] = 6, c[16] = 16, c[18] = 18;  // 16 and 4: not the texture's
            st.clouds = c.data();
            render(s, v, fb, &info, &st);
            TEST_ASSERT_EQUAL_MEMORY(a.data(), b.data(), a.size() * 2);
            TEST_ASSERT_EQUAL(k <= 2, info.clouds);
        }
        Style flat, flatClouds;
        flatClouds.clouds = synthClouds().data();
        render(s, v, fa, nullptr, &flat);
        render(s, v, fb, &info, &flatClouds);
        TEST_ASSERT_EQUAL_MEMORY(a.data(), b.data(), a.size() * 2);
        TEST_ASSERT_FALSE(info.clouds);
    }
}

// What clouds do: an opaque deck hides the ground (by day the disc is the cloud's own near-white,
// the texture's per-pixel detail gone from under it; by night a faint grey, the towns' lights
// dimmed); the synthetic map's patches change both sides; the shadows change only the day side.
// The Sun over 0N 0E, the eye far out over 0N 90E: day on the left, night on the right.
static void clouds_cover_the_ground() {
    Scene s = sceneOver(0, 90, 30000);
    s.hasHome = false;
    const Camera c = makeCamera(s, View{}, W, H);
    const int r = (int)discRadiusPx(c);
    std::vector<uint16_t> a(W * H), b(W * H);
    Frame fa{a.data(), W, H, W, false}, fb{b.data(), W, H, W, false};
    auto differ = [&](int& day, int& night) {
        day = night = 0;
        for (int y = H / 2 - r / 2; y < H / 2 + r / 2; ++y)
            for (int x = W / 2 - r; x < W / 2 + r; ++x) {
                const bool d = a[(size_t)y * W + x] != b[(size_t)y * W + x];
                if (x < W / 2 - r / 3) day += d;
                if (x > W / 2 + r / 3) night += d;
            }
    };
    Style st;
    st.earth = synthEarth().data();
    st.stars = st.graticule = false;
    st.footprintFill = false;
    st.coastAlpha = st.trackPastAlpha = st.trackFutureAlpha = 0;  // the Earth alone
    // The opaque deck: every byte 255.
    std::vector<uint8_t> deck = synthClouds();
    std::fill(deck.begin() + 64, deck.end(), 255);
    Style ds = st;
    ds.clouds = deck.data();
    render(s, View{}, fa, nullptr, &ds);
    int bright = 0, n = 0, dark = 0, m = 0;
    for (int y = H / 2 - r / 4; y < H / 2 + r / 4; ++y)
        for (int x = W / 2 - r + r / 4; x < W / 2 - r / 3; ++x, ++n) {
            const uint16_t p = a[(size_t)y * W + x];
            bright += ((p >> 11) & 31) >= 26 && ((p >> 5) & 63) >= 52 && (p & 31) >= 26;
        }
    for (int y = H / 2 - r / 4; y < H / 2 + r / 4; ++y)
        for (int x = W / 2 + r / 2; x < W / 2 + r - r / 4; ++x, ++m) {
            const uint16_t p = a[(size_t)y * W + x];
            dark += ((p >> 11) & 31) <= 6 && ((p >> 5) & 63) <= 14 && (p & 31) <= 8;
        }
    TEST_ASSERT_TRUE(bright > n * 9 / 10);
    TEST_ASSERT_TRUE(dark > m * 9 / 10);
    // Under the deck the per-pixel detail draws nothing: its share is the cloud's 3% left of the ground.
    Style dd = ds;
    dd.earthDetailPx = 1000;
    render(s, View{}, fb, nullptr, &dd);
    int day, night;
    differ(day, night);
    TEST_ASSERT_EQUAL_INT(0, day + night);
    // The synthetic map: both sides change; the lights less bright under it.
    Style cs = st;
    cs.clouds = synthClouds().data();
    render(s, View{}, fa, nullptr, &st);
    render(s, View{}, fb, nullptr, &cs);
    differ(day, night);
    TEST_ASSERT_TRUE(day > 1000);
    TEST_ASSERT_TRUE(night > 100);
    // The shadows: the day side only.
    Style ss = cs;
    ss.cloudShadows = true;
    render(s, View{}, fa, nullptr, &cs);
    render(s, View{}, fb, nullptr, &ss);
    differ(day, night);
    TEST_ASSERT_TRUE(day > 1000);
    TEST_ASSERT_EQUAL_INT(0, night);
}

// The clouds in bands draw the same frame as whole, every pixel written, in both views and at every
// ray spacing (the far rays' level 1 included: the satellite's view at zoom 1 is on level 0).
static void clouds_render_in_bands() {
    const Scene s = sceneOver(48.0f, 8.0f, 420);
    for (int mode = 0; mode < 2; ++mode)
        for (int step : {0, 2, 4}) {
            View v;
            v.mode = mode ? ViewMode::Chase : ViewMode::Satellite;
            Style st;
            st.shadeStep = step;
            st.earth = synthEarth().data();
            st.clouds = synthClouds().data();
            st.cloudShadows = step == 2;
            std::vector<uint16_t> a(W * H, 0xDEAD), b(W * H, 0xDEAD);
            Frame fa{a.data(), W, H, W, false}, fb{b.data(), W, H, W, false};
            renderEarth(s, v, fa, 0, H, &st);
            static EarthScratch s0, s1;
            renderEarth(s, v, fb, 0, 360, &st, &s0);
            renderEarth(s, v, fb, 360, H, &st, &s1);
            TEST_ASSERT_EQUAL_MEMORY(a.data(), b.data(), a.size() * 2);
            int unwritten = 0;
            for (uint16_t p : a) unwritten += p == 0xDEAD;
            TEST_ASSERT_EQUAL_INT(0, unwritten);
        }
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(subpoint_at_screen_centre);
    RUN_TEST(disc_radius_matches_the_earths_angular_radius);
    RUN_TEST(far_side_is_hidden);
    RUN_TEST(home_seen_from_overhead_not_from_the_far_side);
    RUN_TEST(footprint_radius_is_acos_r_over_r_sat);
    RUN_TEST(east_is_right_and_north_is_up);
    RUN_TEST(yaw_and_pitch_move_the_scene_consistently);
    RUN_TEST(pulling_back_shrinks_the_disc_and_shows_more);
    RUN_TEST(chase_camera_behind_and_above);
    RUN_TEST(scene_from_astro);
    RUN_TEST(sun_over_the_right_place);
    RUN_TEST(land_mask_and_coastlines);
    RUN_TEST(blend565_matches_per_channel_maths);
    RUN_TEST(shading_gives_the_p4s_bits);
    RUN_TEST(line_pixels_cover_their_width);
    RUN_TEST(renders_every_pixel_in_both_modes_and_bands_agree);
    RUN_TEST(day_side_brighter_than_night_side);
    RUN_TEST(turned_frames_hold_the_same_picture);
    RUN_TEST(overlay_drawn_in_bands_is_the_same_picture);
    RUN_TEST(page_memory_keeps_the_picture);
    RUN_TEST(cover_columns_are_m5gfx_round_rects);
    RUN_TEST(covers_keep_the_picture);
    RUN_TEST(covers_keep_the_picture_unturned);
    RUN_TEST(textured_shading_gives_the_p4s_bits);
    RUN_TEST(texture_renders_and_falls_back_to_flat);
    RUN_TEST(texture_level_by_ray_spacing);
    RUN_TEST(texture_switches);
    RUN_TEST(texture_detail_is_the_blend_plus_the_detail);
    RUN_TEST(texture_detail_only_where_texels_are_small_and_by_day);
    RUN_TEST(clouds_shading_gives_the_p4s_bits);
    RUN_TEST(cloud_table_as_documented);
    RUN_TEST(no_clouds_is_the_picture_without_them);
    RUN_TEST(clouds_cover_the_ground);
    RUN_TEST(clouds_render_in_bands);
    RUN_TEST(shade_row_is_shade_span);
    RUN_TEST(cloud_light_matches_the_formula);
    RUN_TEST(textured_night_is_dark_and_its_lights_roll_off);
    return UNITY_END();
}
