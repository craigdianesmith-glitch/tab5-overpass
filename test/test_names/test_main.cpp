// Host unit tests for the globe's country names (lib/globe/src/globe_names.h):
//   ~/.platformio/penv/bin/pio test -e native
// The table (lib/globe/src/countries.inc) parses and every spot is a real latitude and longitude;
// the placer's names don't overlap, stay on the screen, on the near side of the Earth and off the
// reserved rectangles; a small country is named close in and not from far out; the names hold still
// (no flicker, no hopping) as the satellite moves; and the letters drawn into a turned frame are the
// unturned frame's picture turned, inside the names' boxes, told to the page's memory.
#include <unity.h>

#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "globe.h"
#include "globe_names.h"

using namespace globe;

void setUp() {}
void tearDown() {}

static constexpr int W = 1280, H = 720;

// The satellite `altKm` above the point, heading east-north-east; the Sun over 0N 0E.
static Scene& sceneOver(float lat, float lon, float altKm, float sunLon = 0) {
    static Scene s;
    s = Scene();
    s.satValid = true;
    const Vec3f up = fromLatLon(lat, lon);
    s.sat = up * (1.0f + altKm / kEarthRadiusKm);
    s.satVel = normalize(cross(Vec3f{0, 0, 1}, up) + Vec3f{0, 0, 0.6f});
    s.sun = fromLatLon(0, sunLon);
    return s;
}

static View viewOf(ViewMode mode, float zoom = 1) {
    View v;
    v.mode = mode;
    v.zoom = zoom;
    return v;
}

static std::string nameOf(const PlacedName& n) {
    std::string t = n.text;
    for (char& c : t)
        if (c == '\n') c = ' ';
    return t;
}

static bool placedName(const NamePlacer& p, const char* text) {
    for (int i = 0; i < p.count; ++i)
        if (nameOf(p.placed[i]) == text) return true;
    return false;
}

static bool boxesMeet(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh, int pad) {
    return ax - pad < bx + bw && ax + aw + pad > bx && ay - pad < by + bh && ay + ah + pad > by;
}

// A run of frames as the device draws them (each placed with the frame before's memory).
static void settle(const Scene& s, const View& v, NamePlacer& p, const NameRect* keep = nullptr, int nk = 0) {
    for (int k = 0; k < 3; ++k) placeNames(s, v, W, H, keep, nk, p);
}

// --- The table ----------------------------------------------------------------------------------
void table_parses_and_every_spot_is_a_real_place() {
    const int n = placeNameCount();
    TEST_ASSERT_GREATER_THAN(200, n);
    TEST_ASSERT_LESS_OR_EQUAL(NamePlacer::kMaxNames, n);
    float lastLat = -90;
    std::map<std::string, int> seen;
    for (int i = 0; i < n; ++i) {
        const PlaceName& p = placeName(i);
        TEST_ASSERT_TRUE(std::isfinite(p.lat) && std::isfinite(p.lon) && std::isfinite(p.kmPerPx));
        TEST_ASSERT_TRUE(p.lat >= -90 && p.lat <= 90);
        TEST_ASSERT_TRUE(p.lon >= -180 && p.lon <= 180);
        TEST_ASSERT_TRUE(p.lat >= lastLat);  // in order of latitude
        lastLat = p.lat;
        TEST_ASSERT_TRUE(p.kmPerPx > 0 && p.kmPerPx < 1000);
        TEST_ASSERT_EQUAL((int)NameKind::Country, p.kind);  // countries only, as generated
        TEST_ASSERT_NOT_NULL(p.text);
        const size_t len = std::strlen(p.text);
        TEST_ASSERT_TRUE(len > 0 && len < 40);
        TEST_ASSERT_TRUE(p.text[0] != '\n' && p.text[len - 1] != '\n');
        int lines = 1;
        for (const char* c = p.text; *c; ++c) {
            if (*c == '\n') {
                lines++;
                continue;
            }
            TEST_ASSERT_TRUE(*c >= ' ' && *c <= '~');      // Font0's plain letters
            TEST_ASSERT_FALSE(*c >= 'a' && *c <= 'z');      // in capitals, as Overhead writes them
        }
        TEST_ASSERT_LESS_OR_EQUAL(2, lines);
        seen[p.text]++;
    }
    for (const char* name : {"SCOTLAND", "ENGLAND", "IRELAND", "FRANCE", "GERMANY", "EGYPT", "RUSSIA", "BELGIUM"})
        TEST_ASSERT_EQUAL_MESSAGE(1, seen[name], name);
    // The spots are where the countries are: Scotland's north of England's, Egypt's in Egypt.
    for (int i = 0; i < n; ++i) {
        const PlaceName& p = placeName(i);
        if (!std::strcmp(p.text, "EGYPT")) TEST_ASSERT_TRUE(p.lat > 22 && p.lat < 31.5f && p.lon > 25 && p.lon < 35);
        if (!std::strcmp(p.text, "SCOTLAND")) TEST_ASSERT_TRUE(p.lat > 55 && p.lat < 59 && p.lon > -7 && p.lon < -2);
    }
}

// --- Placement ----------------------------------------------------------------------------------
struct Case {
    const char* what;
    float lat, lon, altKm;
    ViewMode mode;
    float zoom;
};
static const Case kCases[] = {
    {"over Glasgow", 55.86f, -4.25f, 420, ViewMode::Satellite, 1},
    {"over Europe", 50.0f, 10.0f, 420, ViewMode::Satellite, 1},
    {"over Cairo", 30.04f, 31.24f, 420, ViewMode::Satellite, 1},
    {"from outside over France", 45.5f, 2.0f, 420, ViewMode::Chase, 1},
    {"zoom 4", 35.0f, 15.0f, 420, ViewMode::Satellite, 4},
    {"zoom 12", 20.0f, 30.0f, 420, ViewMode::Satellite, 12},
    {"high, over Africa", 5.0f, 20.0f, 20000, ViewMode::Satellite, 1},
};

void names_do_not_overlap_and_stay_on_the_screen() {
    static NamePlacer p;
    int total = 0;
    for (const Case& k : kCases) {
        p.forget();
        const Scene& s = sceneOver(k.lat, k.lon, k.altKm);
        settle(s, viewOf(k.mode, k.zoom), p);
        total += p.count;
        for (int i = 0; i < p.count; ++i) {
            const PlacedName& a = p.placed[i];
            TEST_ASSERT_TRUE_MESSAGE(a.x >= 0 && a.y >= 0 && a.x + a.w <= W && a.y + a.h <= H, k.what);
            TEST_ASSERT_TRUE(a.size >= 2 && a.size <= 3);
            for (int j = 0; j < i; ++j) {
                const PlacedName& b = p.placed[j];
                TEST_ASSERT_FALSE_MESSAGE(boxesMeet(a.x, a.y, a.w, a.h, b.x, b.y, b.w, b.h, 8), k.what);
            }
        }
    }
    TEST_ASSERT_GREATER_THAN(10, total);
}

void far_side_and_limb_names_are_left_off() {
    static NamePlacer p;
    for (const Case& k : kCases) {
        p.forget();
        const Scene& s = sceneOver(k.lat, k.lon, k.altKm);
        const View v = viewOf(k.mode, k.zoom);
        settle(s, v, p);
        const Camera cam = makeCamera(s, v, W, H);
        for (int i = 0; i < p.count; ++i) {
            const PlaceName& pn = placeName(p.placed[i].index);
            const Vec3f d = fromLatLon(pn.lat, pn.lon);
            TEST_ASSERT_TRUE_MESSAGE(facesEye(cam, d), k.what);
            const Vec3f toEye = cam.eye - d;
            TEST_ASSERT_TRUE_MESSAGE(dot(d, toEye) / length(toEye) > 0.2f, k.what);  // not crushed at the limb
            // Every corner of the name on the Earth.
            const PlacedName& a = p.placed[i];
            for (int c = 0; c < 4; ++c) {
                Vec3f g;
                TEST_ASSERT_TRUE_MESSAGE(screenToGlobe(cam, (c & 1) ? a.x + a.w : a.x, (c & 2) ? a.y + a.h : a.y, g), k.what);
            }
        }
    }
    // Over the Pacific: none of Europe's or Africa's.
    p.forget();
    settle(sceneOver(0, -170, 420), viewOf(ViewMode::Satellite), p);
    for (const char* name : {"FRANCE", "GERMANY", "EGYPT", "SCOTLAND", "LIBYA"}) TEST_ASSERT_FALSE(placedName(p, name));
    p.forget();
    settle(sceneOver(0, -170, 420), viewOf(ViewMode::Satellite, 12), p);
    for (const char* name : {"FRANCE", "GERMANY", "EGYPT", "SCOTLAND", "LIBYA"}) TEST_ASSERT_FALSE(placedName(p, name));
}

void reserved_rectangles_are_kept_clear() {
    static NamePlacer p;
    const Scene& s = sceneOver(50.0f, 10.0f, 420);
    const View v = viewOf(ViewMode::Satellite);
    p.forget();
    settle(s, v, p);
    TEST_ASSERT_TRUE(placedName(p, "GERMANY"));
    // A rectangle over Germany's name: it goes (or moves), and nothing is under the rectangle.
    NameRect keep[2];
    for (int i = 0; i < p.count; ++i)
        if (nameOf(p.placed[i]) == "GERMANY") keep[0] = {p.placed[i].x + 10, p.placed[i].y + 2, 40, 10};
    keep[1] = {0, 650, W, 70};  // a bar along the bottom
    p.forget();
    settle(s, v, p, keep, 2);
    for (int i = 0; i < p.count; ++i) {
        const PlacedName& a = p.placed[i];
        for (const NameRect& r : keep) TEST_ASSERT_FALSE(boxesMeet(a.x, a.y, a.w, a.h, r.x, r.y, r.w, r.h, 0));
    }
}

void a_small_country_is_named_close_in_not_far_out() {
    static NamePlacer p;
    // Belgium from 200 km straight over it: named.
    p.forget();
    settle(sceneOver(50.6f, 4.5f, 200), viewOf(ViewMode::Satellite), p);
    TEST_ASSERT_TRUE(placedName(p, "BELGIUM"));
    // From the ISS over Glasgow: Scotland, England and Ireland, but not Belgium or Luxembourg.
    p.forget();
    settle(sceneOver(55.86f, -4.25f, 420), viewOf(ViewMode::Satellite), p);
    for (const char* name : {"SCOTLAND", "ENGLAND", "IRELAND"}) TEST_ASSERT_TRUE_MESSAGE(placedName(p, name), name);
    for (const char* name : {"BELGIUM", "LUXEMBOURG", "N. IRELAND"}) TEST_ASSERT_FALSE_MESSAGE(placedName(p, name), name);
    // Pulled back to zoom 4 over Belgium: not Belgium; Libya (big) still.
    p.forget();
    settle(sceneOver(50.6f, 4.5f, 200), viewOf(ViewMode::Satellite, 4), p);
    TEST_ASSERT_FALSE(placedName(p, "BELGIUM"));
    p.forget();
    settle(sceneOver(35.0f, 15.0f, 420), viewOf(ViewMode::Satellite, 4), p);
    TEST_ASSERT_TRUE(placedName(p, "LIBYA"));
    TEST_ASSERT_FALSE(placedName(p, "BELGIUM"));
    // Sizes grow with the room: Germany from 200 km is at least as big as from 420.
    int near = 0, far = 0;
    p.forget();
    settle(sceneOver(51.0f, 10.0f, 200), viewOf(ViewMode::Satellite), p);
    for (int i = 0; i < p.count; ++i)
        if (nameOf(p.placed[i]) == "GERMANY") near = p.placed[i].size * 100 + p.placed[i].spacing;
    p.forget();
    settle(sceneOver(51.0f, 10.0f, 420), viewOf(ViewMode::Satellite, 2), p);
    for (int i = 0; i < p.count; ++i)
        if (nameOf(p.placed[i]) == "GERMANY") far = p.placed[i].size * 100 + p.placed[i].spacing;
    TEST_ASSERT_GREATER_THAN(0, near);
    TEST_ASSERT_TRUE(near >= far);
}

// The satellite along its track a second at a time (7.7 km), a frame each, for ten minutes over
// Europe and North Africa, both views: no name goes and comes back within 20 frames, none changes
// its size or spacing back within 20 frames, and none jumps between frames.
void names_hold_still_as_the_satellite_moves() {
    static NamePlacer p;
    for (int mode = 0; mode < 2; ++mode) {
        p.forget();
        const View v = viewOf(mode ? ViewMode::Chase : ViewMode::Satellite);
        struct Seen {
            int lastShown = -1000, lastHidden = -1000;
            bool shown = false;
            int x = 0, y = 0, look = 0, lookChanged = -1000, lastLook = -1;
        };
        std::map<int, Seen> seen;
        int flickers = 0, lookFlips = 0, jumps = 0, shownFrames = 0;
        const Vec3f start = fromLatLon(62.0f, -12.0f);
        const Vec3f axis = normalize(cross(start, fromLatLon(20.0f, 35.0f)));
        const float step = 7.66f / kEarthRadiusKm;  // a second of the ISS's ground track, in radians
        for (int f = 0; f < 600; ++f) {
            const float a = step * f;
            // Rodrigues: start turned by a about the axis (perpendicular to it).
            const Vec3f d = start * std::cos(a) + cross(axis, start) * std::sin(a);
            Scene& s = sceneOver(0, 0, 420);
            s.sat = d * (1.0f + 420.0f / kEarthRadiusKm);
            s.satVel = cross(axis, d);
            placeNames(s, v, W, H, nullptr, 0, p);
            std::map<int, bool> now;
            for (int i = 0; i < p.count; ++i) {
                const PlacedName& n = p.placed[i];
                now[n.index] = true;
                Seen& e = seen[n.index];
                const int look = n.size * 100 + n.spacing;
                if (!e.shown) {
                    if (f - e.lastHidden < 20 && e.lastHidden >= 0) flickers++;
                    e.shown = true;
                } else {
                    // Its middle moves with the ground: a few pixels a frame at most.
                    const int dx = (n.x + n.w / 2) - e.x, dy = (n.y + n.h / 2) - e.y;
                    if (std::abs(dx) > 12 || std::abs(dy) > 12) jumps++;
                    if (look != e.look) {
                        if (e.lastLook == look && f - e.lookChanged < 20) lookFlips++;
                        e.lastLook = e.look;
                        e.lookChanged = f;
                    }
                }
                e.x = n.x + n.w / 2, e.y = n.y + n.h / 2, e.look = look, e.lastShown = f;
                shownFrames++;
            }
            for (auto& kv : seen)
                if (kv.second.shown && !now.count(kv.first)) kv.second.shown = false, kv.second.lastHidden = f;
        }
        char msg[128];
        snprintf(msg, sizeof msg, "%s: %d flickers, %d size flips, %d jumps, %d name-frames", mode ? "chase" : "satellite",
                 flickers, lookFlips, jumps, shownFrames);
        TEST_ASSERT_GREATER_THAN_MESSAGE(600, shownFrames, msg);  // names were shown along the way
        TEST_ASSERT_EQUAL_MESSAGE(0, flickers, msg);
        TEST_ASSERT_EQUAL_MESSAGE(0, lookFlips, msg);
        TEST_ASSERT_EQUAL_MESSAGE(0, jumps, msg);
    }
}

// --- Drawing ------------------------------------------------------------------------------------
// A made-up 5 x 8 font: every character a different pattern.
static uint8_t g_font[256 * 5];
static void makeFont() {
    for (int c = 0; c < 256; ++c)
        for (int k = 0; k < 5; ++k) g_font[c * 5 + k] = (uint8_t)((c * 37 + k * 11 + 5) & 0x7f);
    for (int k = 0; k < 5; ++k) g_font[' ' * 5 + k] = 0;
}

static void fillPattern(std::vector<uint16_t>& px, int w, int h, bool turned, int turn) {
    // The same screen pattern in every layout: screen pixel (x, y) holds x * 7 + y * 13.
    const int sw = turned ? h : w;
    for (int fy = 0; fy < h; ++fy)
        for (int fx = 0; fx < w; ++fx) {
            int x = fx, y = fy;
            if (turn == 1) x = sw - 1 - fy, y = fx;  // frame (y, Ws - 1 - x)
            else if (turn == 3) x = fy, y = (turned ? w : h) - 1 - fx;
            px[(size_t)fy * w + fx] = (uint16_t)(x * 7 + y * 13);
        }
}

void letters_land_the_same_in_turned_frames_and_inside_their_boxes() {
    makeFont();
    static NamePlacer p;
    p.forget();
    settle(sceneOver(50.0f, 10.0f, 420, 10), viewOf(ViewMode::Satellite), p);
    TEST_ASSERT_GREATER_THAN(2, p.count);
    std::vector<uint16_t> flat((size_t)W * H);
    fillPattern(flat, W, H, false, 0);
    const std::vector<uint16_t> before = flat;
    Frame f0{flat.data(), W, H, W, false, 0};
    const uint32_t written = drawNames(p, f0, g_font);
    TEST_ASSERT_GREATER_THAN(1000, written);
    // Only inside the names' boxes and their outline's pixel.
    int changed = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            if (flat[(size_t)y * W + x] == before[(size_t)y * W + x]) continue;
            changed++;
            bool inBox = false;
            for (int i = 0; i < p.count && !inBox; ++i) {
                const PlacedName& n = p.placed[i];
                inBox = x >= n.x - 1 && x <= n.x + n.w && y >= n.y - 1 && y <= n.y + n.h;
            }
            TEST_ASSERT_TRUE(inBox);
        }
    TEST_ASSERT_GREATER_THAN(500, changed);
    // Turned a quarter either way (and with the bytes swapped): the same picture, turned.
    for (int turn : {1, 3}) {
        std::vector<uint16_t> t((size_t)W * H);
        fillPattern(t, H, W, true, turn);
        for (uint16_t& v : t) v = (uint16_t)((v >> 8) | (v << 8));
        Frame ft{t.data(), H, W, H, true, turn};
        TEST_ASSERT_EQUAL_UINT32(written, drawNames(p, ft, g_font));
        int differ = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const int fx = turn == 1 ? y : H - 1 - y, fy = turn == 1 ? W - 1 - x : x;
                const uint16_t v = t[(size_t)fy * H + fx];
                differ += (uint16_t)((v >> 8) | (v << 8)) != flat[(size_t)y * W + x];
            }
        TEST_ASSERT_EQUAL_INT(0, differ);
    }
    // In bands of 48 frame rows, last first (as the Tab5's two cores take them, any order): the
    // picture drawn whole, in both layouts.
    for (int turn : {0, 1}) {
        const int fw = turn ? H : W, fh = turn ? W : H;
        std::vector<uint16_t> whole((size_t)W * H), banded((size_t)W * H);
        fillPattern(whole, fw, fh, turn != 0, turn);
        banded = whole;
        Frame a{whole.data(), fw, fh, fw, false, turn}, b{banded.data(), fw, fh, fw, false, turn};
        const uint32_t n = drawNames(p, a, g_font);
        uint32_t m = 0;
        for (int y = (fh - 1) / 48 * 48; y >= 0; y -= 48) m += drawNames(p, b, g_font, y, y + 48);
        TEST_ASSERT_EQUAL_UINT32(n, m);
        TEST_ASSERT_TRUE(whole == banded);
    }
}

void letters_are_told_to_the_page_memory() {
    makeFont();
    static NamePlacer p;
    p.forget();
    settle(sceneOver(50.0f, 10.0f, 420, 10), viewOf(ViewMode::Satellite), p);
    TEST_ASSERT_GREATER_THAN(0, p.count);
    // A page (turn 1, as the Tab5's) whose memory says every piece holds plain space.
    std::vector<uint16_t> page((size_t)W * H, 0);
    static PageMemory mem;
    Frame f{page.data(), H, W, H, false, 1};
    f.memory = &mem;
    mem.forget();
    prepareMemory(mem, f);
    for (int r = 0; r < W; ++r) mem.clean[r] = ~0u;
    drawNames(p, f, g_font);
    // Every frame pixel written lies in a piece no longer clean; pieces far from the names stay clean.
    int written = 0;
    for (int fy = 0; fy < W; ++fy)
        for (int fx = 0; fx < H; ++fx) {
            if (!page[(size_t)fy * H + fx]) continue;
            written++;
            const int ph = (int)(((uintptr_t)&page[(size_t)fy * H] >> 1) & 31);
            const int piece = (fx + ph) >> 5;
            TEST_ASSERT_FALSE(mem.clean[fy] >> piece & 1);
        }
    TEST_ASSERT_GREATER_THAN(500, written);
    int cleanRows = 0;
    for (int r = 0; r < W; ++r) cleanRows += mem.clean[r] == ~0u;
    TEST_ASSERT_GREATER_THAN(W / 2, cleanRows);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(table_parses_and_every_spot_is_a_real_place);
    RUN_TEST(names_do_not_overlap_and_stay_on_the_screen);
    RUN_TEST(far_side_and_limb_names_are_left_off);
    RUN_TEST(reserved_rectangles_are_kept_clear);
    RUN_TEST(a_small_country_is_named_close_in_not_far_out);
    RUN_TEST(names_hold_still_as_the_satellite_moves);
    RUN_TEST(letters_land_the_same_in_turned_frames_and_inside_their_boxes);
    RUN_TEST(letters_are_told_to_the_page_memory);
    return UNITY_END();
}
