// The sky dome's square as SkyDomeScreen draws it, on the host, into a PNG: at 1x, or zoomed in
// and following the satellite (DESIGN.md 7.2, "Zoom"). The sky layer is lib/sky's DomeRenderer
// itself (the kernels' C, bit for bit the device's assembly: tools/sky_pie_check), the view from
// lib/sky's dome_view; the screen's M5GFX overlays are imitated with the same rules (the pass
// track cut into pieces as it zooms, bright where it can be seen and dashed in shadow, its
// appear and vanish rings, the planets, the Moon, constellation names by zoom, the compass
// letters, the zoom's label, the Follow button, the satellite and its name) in Font0's letters.
//
//   g++ -std=gnu++17 -O2 -Ilib/sky/src -Ilib/astro/src -Ilib/sgp4/src -I.pio/libdeps/tab5/M5GFX/src
//       tools/dome_preview.cpp lib/sky/src/*.cpp lib/astro/src/*.cpp lib/sgp4/src/*.cpp -o dome_preview
//   ./dome_preview OMM_CSV NORAD LAT LON UNIX ZOOM OUT.png [--bortle B] [--free]
//
// OMM_CSV: CelesTrak's elements as CSV (FORMAT=csv); the pass of NORAD in progress at UNIX (UTC
// seconds) from (LAT, LON) is worked out as the Tab5 does (findPasses, passTrack every 5 s), and
// the dome drawn at UNIX. ZOOM 1-4; following unless --free (then the zoom's centre is the
// zenith, and the Follow button shows). Font0 is M5GFX's glcdfont.h (after a `pio run -e tab5`).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "astro.h"
#include "dome_view.h"
#include "passes.h"
#include "satellite.h"
#include "sky.h"
#include "sky_kernels.h"

#define PROGMEM
namespace glcd {
#include <lgfx/Fonts/glcdfont.h>
}

namespace {

constexpr int W = 1280, H = 720;
const sky::Dome kDome{380.0f, 392.0f, 296.0f, true};
constexpr int DOME_X = 80, DOME_Y = 92, DOME_W = 600, DOME_H = 600;
constexpr int ZLABEL_X = DOME_X + 8, ZLABEL_Y = DOME_Y + 8, ZLABEL_H = 28;
constexpr int FOLLOW_W = 124, FOLLOW_H = 48, FOLLOW_X = DOME_X + DOME_W - 8 - FOLLOW_W, FOLLOW_Y = DOME_Y + 8;

constexpr uint16_t rgb(int r, int g, int b) { return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)); }
// SkyDomeScreen's and Theme.h's colours.
constexpr uint16_t BG = rgb(0x10, 0x14, 0x18), WHITE = rgb(0xFF, 0xFF, 0xFF), GREY = rgb(0xBB, 0xBB, 0xBB),
                   DIM = rgb(0x88, 0x91, 0x9B), BTN = rgb(0x2C, 0x3E, 0x50), ON = rgb(0x27, 0xAE, 0x60),
                   KNOB = rgb(0x29, 0x80, 0xB9), BORDER = rgb(0x44, 0x44, 0x44), AMBER = rgb(0xF3, 0x9C, 0x12);
constexpr uint16_t LINE_COL = rgb(0x2c, 0x4a, 0x70), LABEL_COL = rgb(0x4a, 0x6a, 0x90), RING_COL = rgb(0x2a, 0x34, 0x44);

uint16_t mix(uint16_t a, uint16_t b, float t) {
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    const int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
    return (uint16_t)(((int)(ar + (br - ar) * t) << 11) | ((int)(ag + (bg - ag) * t) << 5) | (int)(ab + (bb - ab) * t));
}
uint16_t skyColour(float sunEl) {
    const uint16_t night = rgb(6, 10, 24), deep = rgb(14, 28, 60), civil = rgb(44, 72, 120), day = rgb(80, 128, 190);
    if (sunEl <= -18) return night;
    if (sunEl <= -12) return mix(night, deep, (sunEl + 18) / 6);
    if (sunEl <= -6) return mix(deep, civil, (sunEl + 12) / 6);
    if (sunEl <= 0) return mix(civil, day, (sunEl + 6) / 6);
    return day;
}
const char* compass(float az) {
    static const char* const names[] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                        "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
    return names[(int)((az + 11.25f) / 22.5f) % 16];
}

// --- A canvas clipped to the dome's square, M5GFX's shapes in plain pixels ----------------------
std::vector<uint16_t> g_px(W * H, BG);
void pixel(int x, int y, uint16_t c) {
    if (x >= DOME_X && x < DOME_X + DOME_W && y >= DOME_Y && y < DOME_Y + DOME_H) g_px[y * W + x] = c;
}
void line(int x0, int y0, int x1, int y1, uint16_t c) {
    const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    if (dx > 4000 || -dy > 4000) return;
    int e = dx + dy;
    for (;;) {
        pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * e;
        if (e2 >= dy) e += dy, x0 += sx;
        if (e2 <= dx) e += dx, y0 += sy;
    }
}
void wideLine(float x0, float y0, float x1, float y1, uint16_t c) {  // drawWideLine's 2 px, near enough
    line((int)x0, (int)y0, (int)x1, (int)y1, c);
    line((int)x0 + 1, (int)y0, (int)x1 + 1, (int)y1, c);
    line((int)x0, (int)y0 + 1, (int)x1, (int)y1 + 1, c);
}
void fillCircle(int cx, int cy, int r, uint16_t c) {
    for (int dy = -r; dy <= r; ++dy)
        for (int dx = -r; dx <= r; ++dx)
            if (dx * dx + dy * dy <= r * r + r) pixel(cx + dx, cy + dy, c);
}
void drawCircle(int cx, int cy, int r, uint16_t c) {
    int x = r, y = 0, e = 1 - r;
    while (x >= y) {
        const int p[8][2] = {{x, y}, {y, x}, {-y, x}, {-x, y}, {-x, -y}, {-y, -x}, {y, -x}, {x, -y}};
        for (auto& q : p) pixel(cx + q[0], cy + q[1], c);
        ++y;
        if (e < 0) e += 2 * y + 1;
        else --x, e += 2 * (y - x) + 1;
    }
}
void fillRoundRect(int x, int y, int w, int h, uint16_t c) {
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) pixel(x + i, y + j, c);
}
void text(const char* s, int x, int y, int size, uint16_t c) {  // top left at (x, y), Font0
    for (; *s; ++s, x += 6 * size) {
        const unsigned char* gl = glcd::font + (uint8_t)*s * 5;
        for (int col = 0; col < 5; ++col)
            for (int row = 0; row < 8; ++row)
                if (gl[col] >> row & 1)
                    for (int a = 0; a < size; ++a)
                        for (int b = 0; b < size; ++b) pixel(x + col * size + a, y + row * size + b, c);
    }
}
int textW(const char* s, int size) { return 6 * size * (int)std::strlen(s); }

// --- SkyDomeScreen's labels, placed the same way -------------------------------------------------
struct Label {
    int x, y, w, h;
};
std::vector<Label> g_labels;
void placeLabel(const char* t, int x, int y, uint16_t colour, int size = 2, int gap = 10) {
    const int w = textW(t, size), h = 8 * size;
    const int tries[4][2] = {{x + gap, y - h / 2}, {x - gap - w, y - h / 2}, {x - w / 2, y + gap}, {x - w / 2, y - gap - h}};
    for (auto& tr : tries) {
        const Label r{tr[0], tr[1], w, h};
        if (r.x < DOME_X || r.x + r.w > DOME_X + DOME_W || r.y < DOME_Y || r.y + r.h > DOME_Y + DOME_H) continue;
        bool clash = false;
        for (const auto& l : g_labels)
            if (r.x < l.x + l.w && l.x < r.x + r.w && r.y < l.y + l.h && l.y < r.y + r.h) clash = true;
        if (clash) continue;
        text(t, r.x, r.y, size, colour);
        g_labels.push_back(r);
        return;
    }
}
void keepClear(float x, float y, int r) { g_labels.push_back({(int)x - r, (int)y - r, 2 * r + 1, 2 * r + 1}); }
bool inSquare(float x0, float y0, float x1, float y1) {
    return x1 >= DOME_X && x0 < DOME_X + DOME_W && y1 >= DOME_Y && y0 < DOME_Y + DOME_H;
}

sky::Vec3f towards(sky::Vec3f a, sky::Vec3f b, float t) {
    sky::Vec3f r{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    const float l = std::sqrt(sky::dot(r, r));
    return l > 1e-6f ? sky::Vec3f{r.x / l, r.y / l, r.z / l} : r;
}

// --- PNG (RGB, zlib stored blocks), as tools/sky_pie_check ----------------------------------------
uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t c = ~0u;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}
bool writePng(const char* path, int w, int h, const std::vector<uint8_t>& rgbData) {
    std::vector<uint8_t> raw;
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgbData.begin() + (size_t)y * w * 3, rgbData.begin() + (size_t)(y + 1) * w * 3);
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) a = (a + v) % 65521, b = (b + a) % 65521;
    for (size_t i = 0; i < raw.size(); i += 65535) {
        const size_t n = std::min<size_t>(65535, raw.size() - i);
        z.push_back(i + n == raw.size());
        z.push_back(n & 255), z.push_back(n >> 8), z.push_back(~n & 255), z.push_back((~n >> 8) & 255);
        z.insert(z.end(), raw.begin() + i, raw.begin() + i + n);
    }
    const uint32_t ad = (b << 16) | a;
    for (int k = 3; k >= 0; --k) z.push_back((ad >> (8 * k)) & 255);
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    auto chunk = [&](const char* type, const std::vector<uint8_t>& d) {
        const uint8_t len[4] = {(uint8_t)(d.size() >> 24), (uint8_t)(d.size() >> 16), (uint8_t)(d.size() >> 8), (uint8_t)d.size()};
        std::fwrite(len, 1, 4, f);
        std::vector<uint8_t> td(type, type + 4);
        td.insert(td.end(), d.begin(), d.end());
        std::fwrite(td.data(), 1, td.size(), f);
        const uint32_t c = crc32(td.data(), td.size());
        const uint8_t cc[4] = {(uint8_t)(c >> 24), (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};
        std::fwrite(cc, 1, 4, f);
    };
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    std::fwrite(sig, 1, 8, f);
    const std::vector<uint8_t> ih = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                                     (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h, 8, 2, 0, 0, 0};
    chunk("IHDR", ih);
    chunk("IDAT", z);
    chunk("IEND", {});
    return std::fclose(f) == 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 8) {
        std::fprintf(stderr, "usage: %s OMM_CSV NORAD LAT LON UNIX ZOOM OUT.png [--bortle B] [--free]\n", argv[0]);
        return 2;
    }
    const unsigned norad = (unsigned)std::strtoul(argv[2], nullptr, 10);
    const astro::Observer o{std::atof(argv[3]), std::atof(argv[4]), 0};
    const double when = std::atof(argv[5]), jd = astro::jdFromUnix(when);
    const float zoom = (float)std::atof(argv[6]);
    const char* out = argv[7];
    int bortle = 5;
    bool follow = true;
    for (int i = 8; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--bortle") && i + 1 < argc) bortle = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--free")) follow = false;
    }
    // The satellite and its pass, as the Tab5 works them out.
    std::ifstream in(argv[1]);
    std::string row;
    std::getline(in, row);
    std::unique_ptr<astro::Satellite> sat;
    while (std::getline(in, row))
        if (auto s = astro::Satellite::fromCsv(row, nullptr); s && s->norad() == norad) sat = std::move(s);
    if (!sat) {
        std::fprintf(stderr, "no %u in %s\n", norad, argv[1]);
        return 1;
    }
    astro::PassSettings ps;
    ps.stdMag = norad == 25544 ? -1.8 : NAN;
    const auto passes = astro::findPasses(*sat, o, jd - 0.02, jd + 0.01, ps);
    const astro::Pass* pass = nullptr;
    for (const auto& p : passes)
        if (p.aosJd <= jd && jd <= p.losJd) pass = &p;
    if (!pass) {
        std::fprintf(stderr, "no pass of %u in progress then\n", norad);
        return 1;
    }
    const std::vector<astro::PassPoint> track = astro::passTrack(*sat, o, pass->aosJd, pass->losJd, ps);
    auto inVisible = [&](double t) { return pass->visible && t >= pass->visStartJd - 1e-6 && t <= pass->visEndJd + 1e-6; };
    auto satDir = [&](double t, sky::Vec3f& d, bool& lit) {
        const float f = (float)((t - track.front().jd) * 86400.0 / 5.0);
        const int n = (int)track.size();
        if (f < 0 || f > n - 1) return false;
        const int i = std::min((int)f, n - 2);
        const float u = f - i;
        d = towards(sky::fromAltAz(track[i].el, track[i].az), sky::fromAltAz(track[i + 1].el, track[i + 1].az), u);
        lit = u < 0.5f ? track[i].sunlit : track[i + 1].sunlit;
        return true;
    };

    // The view: following, the satellite at the centre (dome_view.h).
    sky::DomeView v;
    v.zoom = zoom;
    v.follow = follow;
    sky::clampView(v);
    sky::Vec3f sd;
    bool slit = false;
    if (follow && satDir(jd, sd, slit)) {
        float su, sw;
        sky::dirToUnit(kDome, sd.z < 0 ? towards(sd, {sd.x, sd.y, 0}, 1) : sd, su, sw);
        sky::followStep(v, kDome, su, sw, 0);
    }
    const sky::Dome vd = sky::viewDome(kDome, v);
    const bool zoomed = vd.radius > kDome.radius;
    auto project = [&](sky::Vec3f e, float& x, float& y) { return sky::domeProject(vd, e, x, y); };

    // The sky layer: DomeRenderer, as SkyDomeScreen's newModel() sets it up.
    float sunAlt, sunAz;
    sky::altAz(sky::sunHorizon(jd, o), sunAlt, sunAz);
    const sky::MoonView moon = sky::moonView(jd, o);
    sky::Planet planets[sky::kPlanetCount];
    sky::planets(jd, planets);
    const uint16_t bg = skyColour(sunAlt);
    const sky::Mat3f m = sky::j2000ToHorizon(jd, o);
    const float limit = (float)astro::skyLimit(bortle, sunAlt, moon.altDeg, moon.illuminated);
    sky::DomeColours col{BG, bg, BORDER, mix(bg, RING_COL, 0.7f), mix(bg, LINE_COL, sunAlt < -12 ? 1.0f : 0.5f)};
    col.fineRings = mix(bg, RING_COL, 0.4f);
    sky::DomeRenderer r(kDome, DOME_X, DOME_Y, DOME_W, DOME_H, false);
    r.setView(vd, zoomed);
    r.prepare(m, limit + sky::zoomStarBoost(v.zoom), col, false, sky::zoomStarLook(v.zoom));
    sky::kernels::Target t;
    t.base = g_px.data(), t.xStride = 1, t.yStride = W, t.x0 = 0, t.y0 = 0, t.x1 = W, t.y1 = H;
    r.draw(t);

    // The static overlays, drawStatic()'s way.
    if (zoomed) {
        char zt[40];
        float bx, by, alt, az;
        sky::unitToScreen(kDome, sky::DomeView(), v.cu, v.cv, bx, by);
        sky::altAz(sky::domeUnproject(kDome, bx, by), alt, az);
        if (az < 0) az += 360;
        if (alt > 85) std::snprintf(zt, sizeof zt, "%.1fx  overhead", v.zoom);
        else std::snprintf(zt, sizeof zt, "%.1fx  %s, %d deg up", v.zoom, compass(az), (int)std::lround(std::max(0.0f, alt)));
        const Label zb{ZLABEL_X, ZLABEL_Y, 12 * (int)std::strlen(zt) + 16, ZLABEL_H};
        g_labels.push_back(zb);
        if (!v.follow) g_labels.push_back({FOLLOW_X, FOLLOW_Y, FOLLOW_W, FOLLOW_H});
        static const char* const letters[4] = {"N", "E", "S", "W"};
        for (int k = 0; k < 4; ++k) {
            float x, y;
            project(sky::fromAltAz(0, 90.0f * k), x, y);
            const int lx = (int)std::lround(x + (x - vd.cx) / vd.radius * 18), ly = (int)std::lround(y + (y - vd.cy) / vd.radius * 18);
            const Label lr{lx - 10, ly - 12, 20, 24};
            if (lr.x < DOME_X || lr.x + lr.w > DOME_X + DOME_W || lr.y < DOME_Y || lr.y + lr.h > DOME_Y + DOME_H) continue;
            text(letters[k], lx - 9, ly - 12, 3, GREY);
            g_labels.push_back(lr);
        }
        // (the zoom's label and Follow are drawn last, over everything, as drawOverlays does)
    }
    const int n = (int)track.size();
    const int cuts = zoomed ? std::max(1, std::min(4, (int)std::ceil(v.zoom))) : 1;
    sky::Vec3f ld;
    float lx = 0, ly = 0;
    bool lok = false;
    for (int i = 0; i < n; ++i) {
        const auto& p = track[i];
        const sky::Vec3f d = sky::fromAltAz(std::max(p.el, 0.0f), p.az);
        float x, y;
        const bool ok = p.el > -0.5f && project(d, x, y);
        if (ok && lok) {
            const auto& a = track[i - 1];
            const int style = inVisible(a.jd) && inVisible(p.jd) ? 2 : (a.sunlit ? 1 : 0);
            float px = lx, py = ly;
            for (int j = 1; j <= cuts; ++j) {
                float qx = x, qy = y;
                if (j < cuts) project(towards(ld, d, (float)j / cuts), qx, qy);
                const bool gap = style == 0 && (i * cuts + j - 1) % 2 != 0;
                if (!gap && inSquare(std::min(px, qx) - 3, std::min(py, qy) - 3, std::max(px, qx) + 3, std::max(py, qy) + 3)) {
                    if (style == 2) wideLine(px, py, qx, qy, WHITE);
                    else line((int)px, (int)py, (int)qx, (int)qy, style == 1 ? GREY : DIM);
                }
                px = qx, py = qy;
            }
        }
        lx = x, ly = y, ld = d, lok = ok;
    }
    auto ringAt = [&](double tt, uint16_t c, const char* word) {
        sky::Vec3f d;
        bool lit;
        float x, y;
        if (!satDir(tt, d, lit)) return;
        if (d.z < 0) d = towards(d, {d.x, d.y, 0}, 1);
        project(d, x, y);
        drawCircle((int)x, (int)y, 7, c);
        drawCircle((int)x, (int)y, 8, c);
        placeLabel(word, (int)x, (int)y, c, 2, 13);
    };
    const bool outOfShadow = pass->shadowOutJd > 0 && std::fabs(pass->visStartJd - pass->shadowOutJd) * 86400.0 < 2.0;
    if (pass->visible) ringAt(pass->visStartJd, ON, outOfShadow ? "out of the shadow" : "appears");
    if (pass->visibleEnds == astro::Pass::End::Shadow) ringAt(pass->visEndJd, AMBER, "vanishes");
    const int moonR = (int)std::lround(11.0f * std::sqrt(std::sqrt(vd.radius / kDome.radius)));
    for (const auto& p : planets) {
        float x, y;
        if (project(m.apply(p.dir), x, y)) keepClear(x, y, 7);
    }
    float mx, my;
    const bool moonUp = moon.altDeg >= 0 && project(moon.enu, mx, my);
    if (moonUp) keepClear(mx, my, moonR + 2);
    for (const auto& p : planets) {
        float x, y;
        if (!project(m.apply(p.dir), x, y)) continue;
        const int pr = std::max(2, std::min(6, (int)std::lround(4.0f - (float)p.mag * 0.7f)));
        fillCircle((int)x, (int)y, pr, rgb((p.rgb >> 16) & 255, (p.rgb >> 8) & 255, p.rgb & 255));
        char lt[24];
        std::snprintf(lt, sizeof lt, "%s %.1f", p.name, p.mag);
        placeLabel(lt, (int)x + 2, (int)y, AMBER);
    }
    if (moonUp) {
        const float ang = sky::domeAngleTowards(vd, moon.enu, moon.sunEnu), off = 2.0f * moonR * moon.illuminated;
        const float sx = mx - std::cos(ang) * off, sy = my - std::sin(ang) * off;
        for (int dy = -moonR; dy <= moonR; ++dy)
            for (int dx = -moonR; dx <= moonR; ++dx) {
                if (dx * dx + dy * dy > moonR * moonR) continue;
                const float px = mx + dx, py = my + dy;
                const bool shadow = (px - sx) * (px - sx) + (py - sy) * (py - sy) < (float)(moonR * moonR);
                pixel((int)px, (int)py, shadow ? mix(bg, rgb(0x50, 0x50, 0x58), 0.5f) : rgb(0xee, 0xea, 0xd8));
            }
        char lt[24];
        std::snprintf(lt, sizeof lt, "Moon %d%%", (int)std::lround(moon.illuminated * 100));
        placeLabel(lt, (int)mx + 6, (int)my, GREY);
    }
    const int ranks = !zoomed || v.zoom < 2.0f ? 1 : (v.zoom < 3.0f ? 2 : 3);
    for (int k = 0; k < sky::constellationCount(); ++k) {
        if (sky::constellationRank(k) > ranks) continue;
        float x, y;
        if (!project(m.apply(sky::constellationLabelJ2000(k)), x, y)) continue;
        placeLabel(sky::constellationName(k), (int)x - 10, (int)y, mix(bg, LABEL_COL, 0.9f), 1);
    }
    // The satellite and its name (drawMarker), then the overlays (drawOverlays).
    if (satDir(jd, sd, slit) && sd.z >= 0) {
        float x, y;
        project(sd, x, y);
        if (inSquare(x - 11, y - 11, x + 11, y + 11)) {
            if (slit) {
                fillCircle((int)x, (int)y, 8, inVisible(jd) ? WHITE : GREY);
                drawCircle((int)x, (int)y, 11, KNOB);
            } else {
                drawCircle((int)x, (int)y, 8, DIM);
            }
            placeLabel(sat->name().c_str(), (int)x + 6, (int)y, WHITE);
        }
    }
    if (zoomed) {
        char zt[40];
        float bx, by, alt, az;
        sky::unitToScreen(kDome, sky::DomeView(), v.cu, v.cv, bx, by);
        sky::altAz(sky::domeUnproject(kDome, bx, by), alt, az);
        if (az < 0) az += 360;
        if (alt > 85) std::snprintf(zt, sizeof zt, "%.1fx  overhead", v.zoom);
        else std::snprintf(zt, sizeof zt, "%.1fx  %s, %d deg up", v.zoom, compass(az), (int)std::lround(std::max(0.0f, alt)));
        fillRoundRect(ZLABEL_X, ZLABEL_Y, 12 * (int)std::strlen(zt) + 16, ZLABEL_H, BG);
        const char* sp = std::strchr(zt, ' ');
        std::string first(zt, sp ? sp - zt : std::strlen(zt));
        text(first.c_str(), ZLABEL_X + 8, ZLABEL_Y + 6, 2, WHITE);
        if (sp) text(sp, ZLABEL_X + 8 + textW(first.c_str(), 2), ZLABEL_Y + 6, 2, DIM);
        if (!v.follow) {
            fillRoundRect(FOLLOW_X, FOLLOW_Y, FOLLOW_W, FOLLOW_H, BTN);
            text("Follow", FOLLOW_X + FOLLOW_W / 2 - textW("Follow", 2) / 2, FOLLOW_Y + FOLLOW_H / 2 - 8, 2, WHITE);
        }
    } else {
        // 1x: the N/E/S/W outside the square (drawn on the canvas once).
        g_labels.clear();
        auto outside = [&](const char* l, int cx, int cy) {
            for (int dy = -12; dy < 12; ++dy)
                for (int dx = -10; dx < 10; ++dx) g_px[(cy + dy) * W + cx + dx] = BG;
            const unsigned char* gl = glcd::font + (uint8_t)*l * 5;
            for (int c = 0; c < 5; ++c)
                for (int rr = 0; rr < 8; ++rr)
                    if (gl[c] >> rr & 1)
                        for (int a = 0; a < 3; ++a)
                            for (int b = 0; b < 3; ++b) g_px[(cy - 12 + rr * 3 + b) * W + cx - 9 + c * 3 + a] = GREY;
        };
        outside("N", 380, 392 - 296 - 16), outside("S", 380, 392 + 296 + 16), outside("E", 380 - 296 - 18, 392),
            outside("W", 380 + 296 + 18, 392);
    }
    // The square and the letters round it, as RGB.
    const int ox = DOME_X - 40, oy = DOME_Y - 40, ow = DOME_W + 80, oh = DOME_H + 40 + 28;
    std::vector<uint8_t> rgbOut((size_t)ow * oh * 3);
    for (int y = 0; y < oh; ++y)
        for (int x = 0; x < ow; ++x) {
            const uint16_t c = g_px[(oy + y) * W + ox + x];
            uint8_t* p = &rgbOut[((size_t)y * ow + x) * 3];
            p[0] = (uint8_t)(((c >> 11) & 31) * 255 / 31), p[1] = (uint8_t)(((c >> 5) & 63) * 255 / 63), p[2] = (uint8_t)((c & 31) * 255 / 31);
        }
    if (!writePng(out, ow, oh, rgbOut)) {
        std::fprintf(stderr, "can't write %s\n", out);
        return 1;
    }
    std::printf("%s: %.1fx%s, sun %.1f deg, limit %.2f + %.2f, %d stars up, %d line pieces; %s at the centre (u %.3f, v %.3f)\n",
                out, v.zoom, v.follow ? " following" : "", sunAlt, limit, sky::zoomStarBoost(v.zoom), r.starsShown(),
                r.segmentsShown(), sat->name().c_str(), v.cu, v.cv);
    return 0;
}
