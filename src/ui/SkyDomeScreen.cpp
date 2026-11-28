#include "ui/SkyDomeScreen.h"

#include <M5Unified.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "app/AppState.h"
#include "clock_zone.h"
#include "data/Catalogue.h"
#include "overpass_config.h"
#include "passes.h"
#include "screen.h"
#include "sky.h"
#include "sky_kernels.h"
#include "ui/Theme.h"
#include "ui/TimeText.h"
#include "ui/Widgets.h"

namespace {

// The dome on the left (DESIGN.md 7.2), the panel on the right.
const sky::Dome kDome{380.0f, 392.0f, 296.0f, true};
// The square round the disc: all that changes from frame to frame (the N/E/S/W letters
// outside it are drawn once), and all that's pushed.
constexpr int DOME_X = 80, DOME_Y = 92, DOME_W = 600, DOME_H = 600;
constexpr int PANEL_X = 740, PANEL_W = 520;
constexpr int SCRUB_Y = 470, SCRUB_H = 60, SCRUB_X = PANEL_X + 10, SCRUB_W = PANEL_W - 30;
constexpr int BTN_Y = 560, BTN_H = 64;
constexpr int PLAY_X = PANEL_X, PLAY_W = 150;
constexpr int SPEED_X = PANEL_X + 166, SPEED_W = 108;  // three of them, 1x 10x 60x
constexpr int ROW2_Y = 640;
constexpr int LIVE_X = PANEL_X, LIVE_W = 170;
constexpr int DETAILS_X = PANEL_X + 186, DETAILS_W = 314;
constexpr float kSpeeds[3] = {1.0f, 10.0f, 60.0f};
// What the dome is drawn into: the canvas, and up to three panel pages (screen.h page mode).
constexpr int kTargets = 4;

constexpr uint16_t LINE_COL = theme::rgb(0x2c, 0x4a, 0x70);
constexpr uint16_t LABEL_COL = theme::rgb(0x4a, 0x6a, 0x90);
constexpr uint16_t RING_COL = theme::rgb(0x2a, 0x34, 0x44);

struct State {
    uint32_t norad = 0;
    PassRow row{};
    std::vector<astro::PassPoint> track;
    double simJd = 0;
    int speed = 1;          // index into kSpeeds
    bool playing = true;
    uint32_t lastMs = 0;
    uint32_t lastDrawMs = 0;
    double drawnJd = -1;
    double bodiesJd = -1;   // when the planets and Moon were last worked out
    sky::Planet planets[sky::kPlanetCount];
    sky::MoonView moon;
    String threads;         // what it threads: constellations crossed, close approaches
    bool down = false, scrubbing = false, moved = false;
    int startX = 0, startY = 0, lastX = 0, lastY = 0;
    float markerX = -1, markerY = -1;
    // What the panel's parts last showed (redrawn only on a change).
    // Per target: [0] the canvas, [1] to [3] the panel's pages (page mode), each keeping
    // what it last showed, as each page is drawn into every other frame.
    // The four lines at the top (date, clock, position, brightness): their text and colour.
    String lineKey[4][kTargets], vanishKey[kTargets];
    uint16_t lineCol[4][kTargets] = {};
    int knobKey[kTargets] = {-1, -1, -1, -1}, buttonsKey[kTargets] = {-1, -1, -1, -1};
    bool panelStatic[kTargets] = {false, false, false, false};
};

// Where the panel is drawn this frame: the canvas (pushed by flush), or in page mode the hidden
// page itself through the page sprite (no rotating copy), and which of the three targets.
M5Canvas *g_pc = nullptr;
int g_pt = 0;
uint16_t *g_pagesSeen[kTargets - 1] = {};
std::unique_ptr<State> g;

astro::Observer observer() {
    const Location loc = AppState::location();
    return {loc.lat, loc.lon, loc.altM};
}

int zone() {
    const Location loc = AppState::location();
    return timeZoneAt(loc.lat, loc.lon);
}

time_t unixOf(double jd) { return (time_t)llround(astro::unixFromJd(jd)); }

const char *compass(float az) {
    static const char *const names[] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                        "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
    return names[(int)((az + 11.25f) / 22.5f) % 16];
}

uint16_t mix(uint16_t a, uint16_t b, float t) {
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    const int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
    return (uint16_t)(((int)(ar + (br - ar) * t) << 11) | ((int)(ag + (bg - ag) * t) << 5) | (int)(ab + (bb - ab) * t));
}

// The sky's colour for the Sun's elevation: night, astronomical to civil twilight, day.
uint16_t skyColour(float sunEl) {
    const uint16_t night = theme::rgb(6, 10, 24), deep = theme::rgb(14, 28, 60), civil = theme::rgb(44, 72, 120),
                   day = theme::rgb(80, 128, 190);
    if (sunEl <= -18) return night;
    if (sunEl <= -12) return mix(night, deep, (sunEl + 18) / 6);
    if (sunEl <= -6) return mix(deep, civil, (sunEl + 12) / 6);
    if (sunEl <= 0) return mix(civil, day, (sunEl + 6) / 6);
    return day;
}

// The track point index at a moment (track points are every 5 s from rise).
float trackIndexAt(double jd) {
    if (g->track.empty()) return -1;
    return (float)((jd - g->track.front().jd) * 86400.0 / 5.0);
}

// Where the satellite is at jd, interpolated along the cached track.
bool satAt(double jd, float &az, float &el, bool &lit, float &mag) {
    const float f = trackIndexAt(jd);
    const int n = (int)g->track.size();
    if (f < 0 || n < 2 || f > n - 1) return false;
    const int i = std::min((int)f, n - 2);
    const float t = f - i;
    const auto &a = g->track[i], &b = g->track[i + 1];
    float da = b.az - a.az;
    if (da > 180) da -= 360;
    if (da < -180) da += 360;
    az = a.az + da * t;
    if (az < 0) az += 360;
    if (az >= 360) az -= 360;
    el = a.el + (b.el - a.el) * t;
    lit = t < 0.5f ? a.sunlit : b.sunlit;
    mag = t < 0.5f ? a.mag : b.mag;
    return true;
}

bool inVisible(double jd) {
    return g->row.visible && jd >= g->row.visStartJd - 1e-6 && jd <= g->row.visEndJd + 1e-6;
}

// --- Threads the stars (DESIGN.md 7.7) ----------------------------------------------------------
// Along the part that can be seen (or, for a pass that can't, the part above 10 degrees): which
// constellations it crosses, in order (the constellation of the nearest line star, within 10
// degrees), and its closest approaches to the planets, the Moon and the named stars.
String joinNames(const std::vector<int> &cs) {
    String s;
    for (size_t k = 0; k < cs.size(); ++k) {
        if (k) s += (k + 1 == cs.size()) ? " and " : ", ";
        s += sky::constellationName(cs[k]);
    }
    return s;
}

void workOutThreads() {
    const astro::Observer o = observer();
    const int nv = sky::lineVertexCount();
    std::vector<uint8_t> vertexConst(nv, 255);
    for (int c = 0; c < sky::constellationCount(); ++c) {
        int first, count;
        sky::constellationSegments(c, first, count);
        for (int s = first; s < first + count; ++s) {
            int a, b;
            sky::lineSegment(s, a, b);
            if (a >= 0 && a < nv) vertexConst[a] = (uint8_t)c;
            if (b >= 0 && b < nv) vertexConst[b] = (uint8_t)c;
        }
    }
    std::vector<sky::Vec3f> verts(nv);
    for (int v = 0; v < nv; ++v) verts[v] = sky::lineVertexJ2000(v);

    struct Near {
        String name;
        float cosBest = -2;
        double jd = 0;
    };
    std::vector<Near> bodies;
    const double mid = g->row.visible ? 0.5 * (g->row.visStartJd + g->row.visEndJd) : g->row.maxJd;
    sky::Planet pl[sky::kPlanetCount];
    sky::planets(mid, pl);
    std::vector<sky::Vec3f> bodyDir;
    for (auto &p : pl) {
        if (p.mag > 3.0) continue;  // only the ones the eye picks out
        bodies.push_back({p.name});
        bodyDir.push_back(p.dir);
    }
    const int namedLimit = std::min(sky::namedStarCount(), 40);
    for (int k = 0; k < namedLimit; ++k) {
        const int i = sky::namedStarIndex(k);
        bodies.push_back({sky::starName(i)});
        bodyDir.push_back(sky::starDirJ2000(i));
    }
    const sky::MoonView mv = sky::moonView(mid, o);
    const sky::Mat3f mMid = sky::j2000ToHorizon(mid, o);
    // The Moon's horizon direction back to J2000 (the transpose), so all compare in one frame.
    const sky::Vec3f moonJ{mMid.m[0] * mv.enu.x + mMid.m[3] * mv.enu.y + mMid.m[6] * mv.enu.z,
                           mMid.m[1] * mv.enu.x + mMid.m[4] * mv.enu.y + mMid.m[7] * mv.enu.z,
                           mMid.m[2] * mv.enu.x + mMid.m[5] * mv.enu.y + mMid.m[8] * mv.enu.z};
    bodies.push_back({"the Moon"});
    bodyDir.push_back(moonJ);

    std::vector<int> crossed;
    const float cos10 = cosf(10.0f * (float)astro::kDeg);
    for (const auto &p : g->track) {
        const bool use = g->row.visible ? (p.jd >= g->row.visStartJd && p.jd <= g->row.visEndJd) : p.el >= 10;
        if (!use) continue;
        const sky::Mat3f m = sky::j2000ToHorizon(p.jd, o);
        const sky::Vec3f e = sky::fromAltAz(p.el, p.az);
        const sky::Vec3f j{m.m[0] * e.x + m.m[3] * e.y + m.m[6] * e.z, m.m[1] * e.x + m.m[4] * e.y + m.m[7] * e.z,
                           m.m[2] * e.x + m.m[5] * e.y + m.m[8] * e.z};
        float best = -2;
        int bestV = -1;
        for (int v = 0; v < nv; ++v) {
            const float d = sky::dot(j, verts[v]);
            if (d > best) {
                best = d;
                bestV = v;
            }
        }
        if (bestV >= 0 && best > cos10 && vertexConst[bestV] != 255) {
            const int c = vertexConst[bestV];
            if (crossed.empty() || crossed.back() != c) {
                if (std::find(crossed.begin(), crossed.end(), c) == crossed.end()) crossed.push_back(c);
            }
        }
        for (size_t b = 0; b < bodies.size(); ++b) {
            const float d = sky::dot(j, bodyDir[b]);
            if (d > bodies[b].cosBest) {
                bodies[b].cosBest = d;
                bodies[b].jd = p.jd;
            }
        }
    }
    // The two closest approaches within 5 degrees.
    std::vector<size_t> order(bodies.size());
    for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return bodies[a].cosBest > bodies[b].cosBest; });
    String s;
    if (!crossed.empty()) {
        if (crossed.size() > 4) crossed.resize(4);
        s = "Crosses " + joinNames(crossed) + ".";
    }
    const float cos5 = cosf(5.0f * (float)astro::kDeg);
    const int z = zone();
    int said = 0;
    for (size_t k : order) {
        if (said == 2 || bodies[k].cosBest < cos5) break;
        const float deg = acosf(std::min(1.0f, bodies[k].cosBest)) / (float)astro::kDeg;
        char t[120];
        if (deg < 0.5f) snprintf(t, sizeof t, " Passes right by %s at %s.", bodies[k].name.c_str(), timetext::clock(unixOf(bodies[k].jd), z).c_str());
        else snprintf(t, sizeof t, " Passes %.0f deg from %s at %s.", deg, bodies[k].name.c_str(), timetext::clock(unixOf(bodies[k].jd), z).c_str());
        s += t;
        ++said;
    }
    s.trim();
    g->threads = s.length() ? s : String("Nothing bright on its way across.");
}

// --- The dome -------------------------------------------------------------------------------------
struct Label {
    int x, y, w, h;
};

// What the dome is drawn into: the screen's canvas, or in page mode (screen.h: the panel's two
// framebuffer pages, flipped at vsync) a sprite over the hidden page itself, in the panel's own
// layout and byte order, so the dome is never copied or turned on its way to the screen.
M5Canvas *g_dc = nullptr;

// The sprite over a page (screen.h), clipped to the dome.
M5Canvas *pageCanvas(uint16_t *page) {
    M5Canvas *c = screen::pageCanvas(page);
    if (c) c->setClipRect(DOME_X, DOME_Y, DOME_W, DOME_H);
    return c;
}
std::vector<Label> g_labels;

// A label where it doesn't cover another (tried right, then left, then below).
// While a page's old marker box is drawn again from the model (drawDome), the box: what lies
// wholly outside it is skipped rather than drawn through the clip (w 0: nothing skipped).
Label g_cull{0, 0, 0, 0};
bool culled(int x0, int y0, int x1, int y1) {
    return g_cull.w > 0 && (x1 < g_cull.x || x0 >= g_cull.x + g_cull.w || y1 < g_cull.y || y0 >= g_cull.y + g_cull.h);
}

// gap: from the point to the label's near edge (more round a ring).
void placeLabel(const char *text, int x, int y, uint16_t colour, int size = 2, int gap = 10) {
    auto &c = *g_dc;
    c.setTextSize(size);
    const int w = c.textWidth(text), h = 8 * size;
    const int tries[4][2] = {{x + gap, y - h / 2}, {x - gap - w, y - h / 2}, {x - w / 2, y + gap}, {x - w / 2, y - gap - h}};
    for (auto &t : tries) {
        const Label r{t[0], t[1], w, h};
        // Inside the dome's area, never across the edge of the screen or the panel.
        if (r.x < DOME_X || r.x + r.w > DOME_X + DOME_W || r.y < DOME_Y || r.y + r.h > DOME_Y + DOME_H) continue;
        bool clash = false;
        for (const auto &l : g_labels)
            if (r.x < l.x + l.w && l.x < r.x + r.w && r.y < l.y + l.h && l.y < r.y + r.h) clash = true;
        if (clash) continue;
        if (!culled(r.x, r.y, r.x + r.w, r.y + r.h)) {
            c.setTextDatum(TL_DATUM);
            c.setTextColor(colour);
            c.drawString(text, r.x, r.y);
        }
        g_labels.push_back(r);  // placed all the same, so the labels after land where they did
        return;
    }
}

bool project(sky::Vec3f enu, float &x, float &y) { return sky::domeProject(kDome, enu, x, y); }

// A disc labels keep off.
void keepClear(float x, float y, int r) { g_labels.push_back({(int)x - r, (int)y - r, 2 * r + 1, 2 * r + 1}); }

void drawMoon(const sky::MoonView &mv, uint16_t bg) {
    float x, y;
    if (mv.altDeg < 0 || !project(mv.enu, x, y)) return;
    auto &c = *g_dc;
    const int R = 11;
    // The bright limb faces the Sun; the dark part is the disc less a circle moved towards the
    // Sun by twice the radius times the lit fraction (a fair likeness of the phase).
    const float ang = sky::domeAngleTowards(kDome, mv.enu, mv.sunEnu);
    const float off = 2.0f * R * mv.illuminated;
    const float sx = x - cosf(ang) * off, sy = y - sinf(ang) * off;
    const uint16_t lit = theme::rgb(0xee, 0xea, 0xd8), dark = mix(bg, theme::rgb(0x50, 0x50, 0x58), 0.5f);
    if (!culled((int)x - R - 1, (int)y - R - 1, (int)x + R + 1, (int)y + R + 1))
    for (int dy = -R; dy <= R; ++dy)
        for (int dx = -R; dx <= R; ++dx) {
            if (dx * dx + dy * dy > R * R) continue;
            const float px = x + dx, py = y + dy;
            const bool shadow = (px - sx) * (px - sx) + (py - sy) * (py - sy) < (float)(R * R);
            c.drawPixel((int)px, (int)py, shadow ? dark : lit);
        }
    char t[24];
    snprintf(t, sizeof t, "Moon %d%%", (int)lroundf(mv.illuminated * 100));
    placeLabel(t, (int)x + 6, (int)y, theme::GREY);  // keepClear made room round the disc
}

// The sky layer's kernels (lib/sky/sky_kernels: assembly on the P4, bit for bit with their C):
// the square, the disc, its rings, the constellation lines and the stars, straight into the
// hidden page. Made once; its tables in the chip's own RAM.
sky::DomeRenderer *g_renderer = nullptr;
uint16_t *g_backPage = nullptr;  // the page being drawn into this frame (page mode), else null
uint32_t g_prepUs = 0, g_skyUs = 0;  // this frame's renderer prepare() and draw()

// --- What's drawn, and when ---------------------------------------------------------------------
// The sky's model (its turn, colours, star limit, the planets and Moon) changes only now and
// then: when the sky has turned a third of a pixel at the rim, the Sun has changed its colour or
// the bodies were worked out again. Each target (the canvas, or either page) is drawn whole once
// after the model changes; between, only the satellite's marker moves, so a page has just the
// marker it had two frames ago taken out (its square drawn again from the model, sky and static
// overlays clipped to it) and the new one put in: a few thousand pixels instead of 360,000.
struct Model {
    double jd = 0, bodiesJd = -1;
    sky::Mat3f m;
    float sunAlt = 0, limit = 0;
    uint16_t bg = 0, lineCol = 0;
};
Model g_model;
bool g_modelOk = false;
bool g_needFull[kTargets] = {true, true, true, true};
uint32_t g_pageWritesSeen = 0;  // screen::pageWrites() when the pages were last known
Label g_markWas[kTargets] = {};  // the marker's box in each target
std::vector<Label> g_staticLabels;

void newModel(double jd) {
    const astro::Observer o = observer();
    float sunAz;
    sky::altAz(sky::sunHorizon(jd, o), g_model.sunAlt, sunAz);
    g_model.jd = jd;
    g_model.bodiesJd = g->bodiesJd;
    g_model.bg = skyColour(g_model.sunAlt);
    g_model.m = sky::j2000ToHorizon(jd, o);
    const Settings st = AppState::settings();
    g_model.limit = (float)astro::skyLimit(st.bortle, g_model.sunAlt, g->moon.altDeg, g->moon.illuminated);
    g_model.lineCol = mix(g_model.bg, LINE_COL, g_model.sunAlt < -12 ? 1.0f : 0.5f);
    if (g_renderer && g_renderer->ok()) {
        const uint32_t k0 = micros();
        const sky::DomeColours col{theme::BG, g_model.bg, theme::BORDER, mix(g_model.bg, RING_COL, 0.7f), g_model.lineCol};
        g_renderer->prepare(g_model.m, g_model.limit, col);
        g_prepUs = micros() - k0;
    }
    g_modelOk = true;
    for (auto &f : g_needFull) f = true;
}

bool modelStale(double jd) {
    if (!g_modelOk || g->bodiesJd != g_model.bodiesJd) return true;
    const float turnPx = (float)(fabs(jd - g_model.jd) * 360.9856) * (kDome.radius / 90.0f);
    if (turnPx > 0.35f) return true;
    float sunAlt, sunAz;
    sky::altAz(sky::sunHorizon(jd, observer()), sunAlt, sunAz);
    return skyColour(sunAlt) != g_model.bg;
}

// The sky layer (square, disc, rings, lines, stars) inside a clip, from the model.
void drawSky(int x0, int y0, int x1, int y1) {
    auto &c = *g_dc;
    const Model &md = g_model;
    if (g_backPage && g_renderer && g_renderer->ok()) {
        const uint32_t k0 = micros();
        uint16_t *base;
        int xs, ys;
        screen::pageLayout(g_backPage, base, xs, ys);
        g_renderer->draw({base, xs, ys, x0, y0, x1, y1});
        g_skyUs += micros() - k0;
        return;
    }
    // Through M5GFX into the canvas (no page mode): always whole.
    const int cx = (int)kDome.cx, cy = (int)kDome.cy, R = (int)kDome.radius;
    c.fillRect(DOME_X, DOME_Y, DOME_W, DOME_H, theme::BG);
    c.fillCircle(cx, cy, R, md.bg);
    c.drawCircle(cx, cy, R, theme::BORDER);
    c.drawCircle(cx, cy, R * 2 / 3, mix(md.bg, RING_COL, 0.7f));   // 30 degrees up
    c.drawCircle(cx, cy, R / 3, mix(md.bg, RING_COL, 0.7f));       // 60 degrees up
    const int nv = sky::lineVertexCount();
    static std::vector<sky::Vec3f> v;
    v.resize(nv);
    sky::lineVerticesToFrame(md.m, v.data());
    for (int s = 0; s < sky::lineSegmentCount(); ++s) {
        int a, b;
        sky::lineSegment(s, a, b);
        const sky::Vec3f p = v[a], q = v[b];
        if (p.z < 0 && q.z < 0) continue;
        const float ang = acosf(std::max(-1.0f, std::min(1.0f, sky::dot(p, q))));
        const int k = 1 + (int)(ang / (4.0f * (float)astro::kDeg));
        float px = 0, py = 0;
        bool prevOk = false;
        for (int i = 0; i <= k; ++i) {
            const float t = (float)i / k;
            sky::Vec3f r{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, p.z + (q.z - p.z) * t};
            const float n = 1.0f / sqrtf(sky::dot(r, r));
            r = {r.x * n, r.y * n, r.z * n};
            float x, y;
            const bool ok = project(r, x, y);
            if (ok && prevOk) c.drawLine((int)px, (int)py, (int)x, (int)y, md.lineCol);
            px = x;
            py = y;
            prevOk = ok;
        }
    }
    const int ns = sky::starsBrighterThan(md.limit);
    if (ns > 0) {
        static std::vector<sky::Vec3f> sv;
        sv.resize(ns);
        sky::starsToFrame(md.m, ns, sv.data());
        for (int i = 0; i < ns; ++i) {
            float x, y;
            if (!project(sv[i], x, y)) continue;
            const float mag = sky::starMag(i);
            const uint16_t col = sky::starColor565(i);
            const int px = (int)x, py = (int)y;
            if (mag < 2.5f) {
                c.fillCircle(px, py, mag < 0.5f ? 4 : (mag < 1.5f ? 3 : 2), col);
            } else if (mag < md.limit - 1.2f) {
                const uint16_t edge = mix(md.bg, col, 0.5f);
                c.drawPixel(px, py, col);
                c.drawPixel(px - 1, py, edge);
                c.drawPixel(px + 1, py, edge);
                c.drawPixel(px, py - 1, edge);
                c.drawPixel(px, py + 1, edge);
            } else {
                c.drawPixel(px, py, mix(md.bg, col, 0.7f + 0.3f * sky::starLevel(mag, md.limit)));
            }
        }
    }
}

// What stays put while the model does: the pass's track and its appear/vanish rings, the
// planets, the Moon, the constellation names, and their labels (placed the same way every time,
// so drawing them again clipped gives the same pixels).
void drawStatic() {
    auto &c = *g_dc;
    const Model &md = g_model;
    g_labels.clear();
    const int n = (int)g->track.size();
    float lx = 0, ly = 0;
    bool lok = false;
    for (int i = 0; i < n; ++i) {
        const auto &p = g->track[i];
        float x, y;
        const bool ok = p.el > -0.5f && project(sky::fromAltAz(std::max(p.el, 0.0f), p.az), x, y);
        if (ok && lok && !culled((int)std::min(lx, x) - 3, (int)std::min(ly, y) - 3, (int)std::max(lx, x) + 3, (int)std::max(ly, y) + 3)) {
            const auto &a = g->track[i - 1];
            if (inVisible(a.jd) && inVisible(p.jd)) c.drawWideLine(lx, ly, x, y, 2.0f, theme::WHITE);
            else if (a.sunlit) c.drawLine((int)lx, (int)ly, (int)x, (int)y, theme::GREY);
            else if (i % 2 == 0) c.drawLine((int)lx, (int)ly, (int)x, (int)y, theme::DIM);
        }
        lx = x;
        ly = y;
        lok = ok;
    }
    auto ringAt = [&](double when, uint16_t col, const char *word) {
        float az, el, mag;
        bool lit;
        float x, y;
        if (!satAt(when, az, el, lit, mag) || !project(sky::fromAltAz(std::max(el, 0.0f), az), x, y)) return;
        if (!culled((int)x - 9, (int)y - 9, (int)x + 9, (int)y + 9)) {
            c.drawCircle((int)x, (int)y, 7, col);
            c.drawCircle((int)x, (int)y, 8, col);
        }
        placeLabel(word, (int)x, (int)y, col, 2, 13);  // clear of the ring (radius 8)
    };
    // Its visible part starts as it comes out of the Earth's shadow (a pass before dawn), or
    // as it rises high enough, or as the sky darkens enough.
    const bool outOfShadow = g->row.shadowOutJd > 0 && fabs(g->row.visStartJd - g->row.shadowOutJd) * 86400.0 < 2.0;
    if (g->row.visible) ringAt(g->row.visStartJd, theme::ON, outOfShadow ? "out of the shadow" : "appears");
    if (g->row.visibleEnds == (uint8_t)astro::Pass::End::Shadow) ringAt(g->row.visEndJd, theme::AMBER, "vanishes");
    for (const auto &p : g->planets) {
        float x, y;
        if (project(md.m.apply(p.dir), x, y)) keepClear(x, y, 7);
    }
    {
        float x, y;
        if (g->moon.altDeg >= 0 && project(g->moon.enu, x, y)) keepClear(x, y, 13);
    }
    for (const auto &p : g->planets) {
        float x, y;
        if (!project(md.m.apply(p.dir), x, y)) continue;
        const int r = std::max(2, std::min(6, (int)lroundf(4.0f - (float)p.mag * 0.7f)));
        const uint16_t col = theme::rgb((p.rgb >> 16) & 255, (p.rgb >> 8) & 255, p.rgb & 255);
        if (!culled((int)x - r - 1, (int)y - r - 1, (int)x + r + 1, (int)y + r + 1)) c.fillCircle((int)x, (int)y, r, col);
        char t[24];
        snprintf(t, sizeof t, "%s %.1f", p.name, p.mag);
        placeLabel(t, (int)x + 2, (int)y, theme::AMBER);
    }
    drawMoon(g->moon, md.bg);
    c.setTextSize(1);
    for (int k = 0; k < sky::constellationCount(); ++k) {
        if (sky::constellationRank(k) != 1) continue;
        float x, y;
        if (!project(md.m.apply(sky::constellationLabelJ2000(k)), x, y)) continue;
        placeLabel(sky::constellationName(k), (int)x - 10, (int)y, mix(md.bg, LABEL_COL, 0.9f), 1);
    }
    g_staticLabels = g_labels;
}

// The satellite where it is at jd, and its name beside it (kept off the static labels): the box
// it covers, to take it out again.
Label drawMarker(double jd) {
    auto &c = *g_dc;
    Label box{0, 0, 0, 0};
    float az, el, mag;
    bool lit;
    g->markerX = g->markerY = -1;
    if (!satAt(jd, az, el, lit, mag) || el < 0) return box;
    float x, y;
    if (!project(sky::fromAltAz(el, az), x, y)) return box;
    if (lit) {
        c.fillCircle((int)x, (int)y, 8, inVisible(jd) ? theme::WHITE : theme::GREY);
        c.drawCircle((int)x, (int)y, 11, theme::KNOB);
    } else {
        c.drawCircle((int)x, (int)y, 8, theme::DIM);
    }
    g->markerX = x;
    g->markerY = y;
    int x0 = (int)x - 13, y0 = (int)y - 13, x1 = (int)x + 14, y1 = (int)y + 14;
    g_labels = g_staticLabels;
    const size_t before = g_labels.size();
    placeLabel(g->row.name, (int)x + 6, (int)y, theme::WHITE);
    if (g_labels.size() > before) {
        const Label &l = g_labels.back();
        x0 = std::min(x0, l.x - 1), y0 = std::min(y0, l.y - 1);
        x1 = std::max(x1, l.x + l.w + 1), y1 = std::max(y1, l.y + l.h + 1);
    }
    box = {x0, y0, x1 - x0, y1 - y0};
    return box;
}

void drawDome() {
    auto &c = *g_dc;
    const double jd = g->simJd;
    c.setFont(&fonts::Font0);
    g_prepUs = g_skyUs = 0;
    if (g_backPage && !g_renderer) {
        g_renderer = new sky::DomeRenderer(
            kDome, DOME_X, DOME_Y, DOME_W, DOME_H, true,
            [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }, heap_caps_free);
    }
    const bool pages = g_backPage && g_renderer && g_renderer->ok();
    if (!pages || modelStale(jd)) newModel(jd);
    const int t = g_pt;
    if (!pages || g_needFull[t]) {
        drawSky(DOME_X, DOME_Y, DOME_X + DOME_W, DOME_Y + DOME_H);
        drawStatic();
        g_needFull[t] = false;
    } else if (g_markWas[t].w > 0) {
        // The marker this page had: its box drawn again from the model.
        const Label &w = g_markWas[t];
        const int x0 = std::max(DOME_X, w.x), y0 = std::max(DOME_Y, w.y);
        const int x1 = std::min(DOME_X + DOME_W, w.x + w.w), y1 = std::min(DOME_Y + DOME_H, w.y + w.h);
        if (x1 > x0 && y1 > y0) {
            drawSky(x0, y0, x1, y1);
            c.setClipRect(x0, y0, x1 - x0, y1 - y0);
            g_cull = {x0, y0, x1 - x0, y1 - y0};
            drawStatic();
            g_cull = {0, 0, 0, 0};
            c.setClipRect(DOME_X, DOME_Y, DOME_W, DOME_H);
        }
    }
    g_markWas[t] = drawMarker(jd);
    if (!screen::pagesActive()) {
        screen::markDirty(DOME_X, DOME_Y, DOME_W, DOME_H);
        screen::keepApart();  // the dome and the panel's parts pushed separately, not as one box
    }
    g->drawnJd = jd;
}

// --- The panel ------------------------------------------------------------------------------------
// Words wrapped into lines of `chars` at most.
int drawWrapped(const String &text, int x, int y, int chars, int lineH, int maxLines) {
    auto &c = *g_pc;
    int line = 0, start = 0;
    const int len = text.length();
    while (start < len && line < maxLines) {
        int end = std::min(len, start + chars);
        if (end < len) {
            int sp = text.lastIndexOf(' ', end);
            if (sp > start) end = sp;
        }
        c.drawString(text.substring(start, end), x, y + line * lineH);
        start = end;
        while (start < len && text[start] == ' ') ++start;
        ++line;
    }
    return line;
}

void button(int x, int y, int w, int h, const char *text, bool on) {
    auto &c = *g_pc;
    c.fillRoundRect(x, y, w, h, 8, on ? theme::KNOB : theme::BTN);
    c.setTextSize(2);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString(text, x + w / 2, y + h / 2);
}

bool live() {
    const double now = astro::jdFromUnix((double)time(nullptr));
    return now >= g->row.aosJd && now <= g->row.losJd;
}

// The panel in parts, each redrawn only when what it shows changes (the threads text and the
// scrub bar's fixed marks once; the clock and position as the time moves).
void panelPart(int y, int h, int x = PANEL_X) {
    const int w = PANEL_X + PANEL_W + 20 - x;
    g_pc->fillRect(x, y, w, h, theme::BG);
    if (g_pt == 0) screen::markDirty(x, y, w, h);
}

void drawPanel() {
    auto &c = *g_pc;
    c.setFont(&fonts::Font0);
    c.setTextDatum(TL_DATUM);
    const int z = zone();
    const double jd = g->simJd;
    const time_t t = unixOf(jd);

    // The time, and where it is then.
    float az, el, mag;
    bool lit;
    char pos[80] = "", sub[80] = "";
    uint16_t posCol = theme::DIM;
    if (satAt(jd, az, el, lit, mag) && el >= 0) {
        snprintf(pos, sizeof pos, "%s, %.0f deg up", compass(az), el);
        posCol = inVisible(jd) ? theme::ON : theme::WHITE;
        if (!lit) snprintf(sub, sizeof sub, "in the Earth's shadow: can't be seen");
        else if (inVisible(jd) && !std::isnan(mag)) snprintf(sub, sizeof sub, "brightness %s%.1f", g->row.magApprox ? "~" : "", mag);
        else snprintf(sub, sizeof sub, "lit, but the sky is too bright or it's too low");
    } else {
        snprintf(pos, sizeof pos, "%s", jd < g->row.aosJd ? "not risen yet" : "has set");
    }
    // Each line redrawn only from its first changed character (Font0 is 6 pixels a character
    // at size 1): at 10x the clock's seconds change every few frames, the rest seldom.
    auto line = [&](int k, const String &text, int y, int size, uint16_t col) {
        String &was = g->lineKey[k][g_pt];
        if (text == was && col == g->lineCol[k][g_pt] && g->panelStatic[g_pt]) return;
        int from = 0;
        if (col == g->lineCol[k][g_pt] && g->panelStatic[g_pt])
            while (from < (int)text.length() && from < (int)was.length() && text[from] == was[from]) ++from;
        const int x0 = PANEL_X + from * 6 * size;
        panelPart(y - 2, 8 * size + 4, x0);
        c.setTextSize(size);
        c.setTextColor(col);
        c.drawString(text.substring(from), x0, y);
        was = text;
        g->lineCol[k][g_pt] = col;
    };
    line(0, timetext::date(t, z), 74, 2, theme::DIM);
    line(1, timetext::clock(t, z), 96, 5, theme::WHITE);
    line(2, String(pos), 150, 3, posCol);
    line(3, String(sub), 184, 2, theme::GREY);
    // Threads the stars (fixed for the pass).
    if (!g->panelStatic[g_pt]) {
        panelPart(224, 150);
        c.setTextSize(2);
        c.setTextColor(theme::DIM);
        c.drawString("ITS WAY ACROSS THE SKY", PANEL_X, 228);
        c.setTextColor(theme::WHITE);
        drawWrapped(g->threads, PANEL_X, 252, 42, 24, 5);
    }
    // Watch it vanish.
    if (g->row.visibleEnds == (uint8_t)astro::Pass::End::Shadow && g->row.shadowInJd > 0) {
        const time_t gone = unixOf(g->row.shadowInJd);
        String v = "Vanishes into shadow at " + timetext::clock(gone, z);
        if (t >= unixOf(g->row.visStartJd) && t < gone) {
            const long left = (long)(gone - t);
            v = "Vanishes into shadow in " + (left >= 60 ? String(left / 60) + " min " : String("")) + String(left % 60) + " s";
        } else if (t >= gone && t < gone + 20) {
            v = "Gone: into the Earth's shadow";
        }
        if (v != g->vanishKey[g_pt]) {
            g->vanishKey[g_pt] = v;
            panelPart(380, 30);
            c.setTextColor(theme::AMBER);
            c.setTextSize(2);
            c.drawString(v, PANEL_X, 386);
        }
    }
    // The scrub bar, rise to set, with where it appears and vanishes: redrawn as the knob moves.
    const double span = g->row.losJd - g->row.aosJd;
    auto xAt = [&](double when) { return SCRUB_X + (int)((when - g->row.aosJd) / span * SCRUB_W); };
    const double clamped = std::max(g->row.aosJd, std::min(g->row.losJd, jd));
    const int knob = xAt(clamped);
    if (knob != g->knobKey[g_pt] || !g->panelStatic[g_pt]) {
        const int was = g->knobKey[g_pt];
        g->knobKey[g_pt] = knob;
        const int ty = SCRUB_Y + SCRUB_H / 2;
        // A knob that moved: only round where it was and where it is (its radius 16, and the
        // shadow mark's 28-pixel bar), the rest of the bar as it was.
        const bool part = g->panelStatic[g_pt] && was >= 0;
        int32_t cx0 = 0, cy0 = 0, cw = 0, ch = 0;
        if (part) {
            c.getClipRect(&cx0, &cy0, &cw, &ch);
            const int32_t x0 = std::min(was, knob) - 18, x1 = std::max(was, knob) + 18;
            c.setClipRect(std::max(x0, cx0), SCRUB_Y - 6, std::min(x1, cx0 + cw) - std::max(x0, cx0), 2 * 18 + 20);
            c.fillRect(x0, ty - 18, x1 - x0, 36, theme::BG);
            if (g_pt == 0) screen::markDirty(x0, ty - 18, x1 - x0, 36);
        } else {
            panelPart(SCRUB_Y - 6, SCRUB_H + 18);
        }
        c.fillRoundRect(SCRUB_X, ty - 5, SCRUB_W, 10, 5, theme::TRACK);
        if (g->row.visible) c.fillRect(xAt(g->row.visStartJd), ty - 5, std::max(2, xAt(g->row.visEndJd) - xAt(g->row.visStartJd)), 10, theme::ON);
        if (g->row.shadowInJd > 0) c.fillRect(xAt(g->row.shadowInJd) - 1, ty - 14, 3, 28, theme::AMBER);
        c.fillCircle(knob, ty, 16, theme::KNOB);
        if (part) {
            c.setClipRect(cx0, cy0, cw, ch);
        } else {
        c.setTextSize(1);
        c.setTextColor(theme::DIM);
        c.setTextDatum(TL_DATUM);
        c.drawString(timetext::clock(unixOf(g->row.aosJd), z, false), SCRUB_X, ty + 20);
        c.setTextDatum(TR_DATUM);
        c.drawString(timetext::clock(unixOf(g->row.losJd), z, false), SCRUB_X + SCRUB_W, ty + 20);
        c.setTextDatum(TL_DATUM);
        }
    }
    // Controls: redrawn when their state changes.
    const bool liveOn = live() && g->playing && g->speed == 0 && fabs(g->simJd - astro::jdFromUnix((double)time(nullptr))) < 3.0 / 86400;
    const int buttons = (g->playing ? 1 : 0) | (g->speed << 1) | (liveOn ? 8 : 0);
    if (buttons != g->buttonsKey[g_pt] || !g->panelStatic[g_pt]) {
        g->buttonsKey[g_pt] = buttons;
        panelPart(BTN_Y - 4, 720 - BTN_Y + 4);
        button(PLAY_X, BTN_Y, PLAY_W, BTN_H, g->playing ? "Pause" : "Play", g->playing);
        static const char *const names[3] = {"1x", "10x", "60x"};
        for (int k = 0; k < 3; ++k) button(SPEED_X + k * (SPEED_W + 8), BTN_Y, SPEED_W, BTN_H, names[k], g->speed == k);
        button(LIVE_X, ROW2_Y, LIVE_W, BTN_H, "Live", liveOn);
        button(DETAILS_X, ROW2_Y, DETAILS_W, BTN_H, "Satellite details", false);
    }
    g->panelStatic[g_pt] = true;
}

void bodiesFor(double jd) {
    if (g->bodiesJd >= 0 && fabs(jd - g->bodiesJd) < 60.0 / 86400) return;
    sky::planets(jd, g->planets);
    g->moon = sky::moonView(jd, observer());
    g->bodiesJd = jd;
}

void redraw() {
    const uint32_t t0 = micros();
    bodiesFor(g->simJd);
    const uint32_t t1 = micros();
    // Page mode: the dome straight into the hidden page; otherwise into the canvas.
    M5Canvas *page = nullptr;
    g_backPage = nullptr;
    if (screen::pagesActive()) {
        uint16_t *back = screen::pageBack();
        if (back) page = pageCanvas(back);
        if (page) g_backPage = back;
    }
    g_dc = page ? page : &screen::canvas();
    g_pc = &screen::canvas();
    g_pt = 0;
    if (page) {
        uint16_t *back = g_backPage;
        int i = 0;
        while (i < kTargets - 1 && g_pagesSeen[i] && g_pagesSeen[i] != back) ++i;
        if (i < kTargets - 1 && !g_pagesSeen[i]) g_pagesSeen[i] = back;
        g_pt = i + 1;
    }
    // Something else wrote into the pages (a flush of the canvas: the Tab5 turned over and
    // the screen flipped): what each page was known to hold is gone, so each is drawn whole.
    if (screen::pageWrites() != g_pageWritesSeen) {
        g_pageWritesSeen = screen::pageWrites();
        for (int k = 0; k < kTargets; ++k) {
            g_needFull[k] = true;
            g->panelStatic[k] = false;
            g->vanishKey[k] = "";
        }
    }
    drawDome();
    const uint32_t t2 = micros();
    if (page) {
        // The panel into the same page: the sprite's clip opened from the dome's square to it.
        page->setClipRect(PANEL_X, 66, PANEL_W + 20, 720 - 66);
        g_pc = page;
    }
    drawPanel();
    const uint32_t t3 = micros();
    screen::flush();  // the panel's parts (into both pages in page mode)
    if (page) screen::pageFlip();
    const uint32_t t4 = micros();
    g->lastDrawMs = millis();
    // Means over 50 frames: the bodies, the dome, the panel, the push, the whole frame.
    static uint32_t n = 0, sum[5] = {0}, prep = 0, sky = 0;
    const uint32_t d[5] = {t1 - t0, t2 - t1, t3 - t2, t4 - t3, t4 - t0};
    for (int k = 0; k < 5; ++k) sum[k] += d[k];
    prep += g_prepUs;
    sky += g_skyUs;
    if (++n == 50) {
        Serial.printf("[dome] 50-frame means: bodies %u us, dome %u us, panel %u us, push %u us, frame %u us\n",
                      (unsigned)(sum[0] / n), (unsigned)(sum[1] / n), (unsigned)(sum[2] / n), (unsigned)(sum[3] / n),
                      (unsigned)(sum[4] / n));
        Serial.printf("[dome] of the dome: sky kernels prepare %u us + draw %u us, the rest (labels, track, Moon) %u us\n",
                      (unsigned)(prep / n), (unsigned)(sky / n), (unsigned)((sum[1] - prep - sky) / n));
        prep = sky = 0;
        n = 0;
        for (auto &v : sum) v = 0;
    }
}

void setTimeFromScrub(int x) {
    const float f = std::max(0.0f, std::min(1.0f, (float)(x - SCRUB_X) / SCRUB_W));
    g->simJd = g->row.aosJd + f * (g->row.losJd - g->row.aosJd);
}

}  // namespace

bool skyDomeEnter(uint32_t norad, double aosJd) {
    const auto table = AppState::passes();
    if (!table) return false;
    const PassRow *row = nullptr;
    for (const auto &r : table->rows)
        if (r.norad == norad && fabs(r.aosJd - aosJd) < 2.0 / 86400) row = &r;
    if (!row) return false;
    g.reset(new State);
    g_modelOk = false;  // a new pass: every target drawn whole first
    for (auto &w : g_markWas) w = {0, 0, 0, 0};
    g->norad = norad;
    g->row = *row;
    for (const auto &t : table->tracks)
        if (t.norad == norad && fabs(t.aosJd - row->aosJd) < 2.0 / 86400) g->track = t.points;
    if (g->track.empty()) {
        // Not among the cached ones: worked out now (a few milliseconds).
        auto sat = catalogue::satellite(norad);
        if (!sat) return false;
        astro::PassSettings ps;
        ps.stdMag = norad == 25544 ? -1.8 : TYPICAL_STD_MAG;
        g->track = astro::passTrack(*sat, observer(), row->aosJd, row->losJd, ps);
    }
    if (g->track.size() < 2) return false;
    workOutThreads();
    // In progress: live. Otherwise from a little before it can be seen, at 10x.
    if (live()) {
        g->simJd = astro::jdFromUnix((double)time(nullptr));
        g->speed = 0;
    } else {
        g->simJd = std::max(g->row.aosJd, (g->row.visible ? g->row.visStartJd : g->row.maxJd - 60.0 / 86400) - 30.0 / 86400);
        g->speed = 1;
    }
    g->playing = true;
    g->lastMs = millis();
    screen::clear(theme::BG);
    char sub[64];
    snprintf(sub, sizeof sub, "the sky at its pass");
    ui::drawTitle(g->row.name, sub);
    ui::drawBackButton();
    {
        // The compass letters, outside the part redrawn each frame.
        auto &c = screen::canvas();
        const int cx = (int)kDome.cx, cy = (int)kDome.cy, R = (int)kDome.radius;
        c.setFont(&fonts::Font0);
        c.setTextSize(3);
        c.setTextDatum(MC_DATUM);
        c.setTextColor(theme::GREY);
        c.drawString("N", cx, cy - R - 16);
        c.drawString("S", cx, cy + R + 16);
        c.drawString(kDome.eastLeft ? "E" : "W", cx - R - 18, cy);
        c.drawString(kDome.eastLeft ? "W" : "E", cx + R + 18, cy);
    }
    screen::markAllDirty();
    screen::flush();
    // Page mode when the panel has its pages: the dome drawn into a hidden one and flipped.
    if (screen::pagesBegin()) screen::setLiveRect(0, 0, 1280, 720);  // screenshots from the page shown
    g_pageWritesSeen = screen::pageWrites();
    redraw();
    return true;
}

SkyDomeAction skyDomeLoop() {
    if (!g) return SkyDomeAction::BACK;
    const uint32_t now = millis();
    const uint32_t dt = now - g->lastMs;
    g->lastMs = now;
    if (g->playing) {
        if (g->speed == 0 && live()) g->simJd = astro::jdFromUnix((double)time(nullptr));
        else g->simJd += dt / 86400000.0 * kSpeeds[g->speed];
        if (g->simJd >= g->row.losJd) {
            g->simJd = g->row.losJd;
            g->playing = false;
            redraw();
        }
    }

    // Touch: a finger on the scrub bar moves the time; a lift that hardly moved is a tap.
    bool changed = false;
    if (M5.Touch.getCount() > 0) {
        const auto t = M5.Touch.getDetail(0);
        if (!g->down) {
            g->down = true;
            g->moved = false;
            g->startX = g->lastX = t.x;
            g->startY = g->lastY = t.y;
            g->scrubbing = ui::inside(t.x, t.y, SCRUB_X - 20, SCRUB_Y, SCRUB_W + 40, SCRUB_H);
        } else {
            if (abs(t.x - g->startX) > 12 || abs(t.y - g->startY) > 12) g->moved = true;
            g->lastX = t.x;
            g->lastY = t.y;
        }
        if (g->scrubbing) {
            setTimeFromScrub(t.x);
            g->playing = false;
            changed = true;
        }
    } else if (g->down) {
        g->down = false;
        const int x = g->lastX, y = g->lastY;
        if (g->scrubbing) {
            g->scrubbing = false;
            changed = true;
        } else if (!g->moved) {
            if (ui::hitBack(x, y)) return SkyDomeAction::BACK;
            if (ui::inside(x, y, DETAILS_X, ROW2_Y, DETAILS_W, BTN_H)) return SkyDomeAction::OPEN_DETAILS;
            if (g->markerX >= 0 && (x - g->markerX) * (x - g->markerX) + (y - g->markerY) * (y - g->markerY) < 40 * 40)
                return SkyDomeAction::OPEN_DETAILS;
            if (ui::inside(x, y, PLAY_X, BTN_Y, PLAY_W, BTN_H)) {
                if (!g->playing && g->simJd >= g->row.losJd) g->simJd = g->row.aosJd;  // again
                g->playing = !g->playing;
                changed = true;
            }
            for (int k = 0; k < 3; ++k)
                if (ui::inside(x, y, SPEED_X + k * (SPEED_W + 8), BTN_Y, SPEED_W, BTN_H)) {
                    g->speed = k;
                    g->playing = true;
                    changed = true;
                }
            if (ui::inside(x, y, LIVE_X, ROW2_Y, LIVE_W, BTN_H) && live()) {
                g->simJd = astro::jdFromUnix((double)time(nullptr));
                g->speed = 0;
                g->playing = true;
                changed = true;
            }
        }
    }
    // Redrawn as the time moves: about ten times a second while playing (the panel's clock
    // shows seconds).
    const bool due = g->playing && now - g->lastDrawMs >= 100 && fabs(g->simJd - g->drawnJd) * 86400 >= 0.5;
    // A flush into the pages (the Tab5 turned over) wiped the dome from the page shown: at once.
    if (changed || due || screen::pageWrites() != g_pageWritesSeen) redraw();
    return SkyDomeAction::NONE;
}

uint32_t skyDomeNorad() { return g ? g->norad : 0; }

void skyDomeLeave() {
    screen::setLiveRect(0, 0, 0, 0);
    screen::pagesEnd();
}

// --- Pass alerts (M5, src/app/Alerts.cpp) ------------------------------------------------------
// Kept to itself at the end, for the merge with the dome's own work.
bool skyDomeGoLive() {
    if (!g || !live()) return false;
    g->simJd = astro::jdFromUnix((double)time(nullptr));
    g->speed = 0;
    g->playing = true;
    redraw();
    return true;
}
