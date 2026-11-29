#include "ui/SkyDomeScreen.h"

#include <M5Unified.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "app/AppState.h"
#include "clock_zone.h"
#include "data/Catalogue.h"
#include "dome_view.h"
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
// outside it are drawn once, and taken away while zoomed in), and all that's pushed.
constexpr int DOME_X = 80, DOME_Y = 92, DOME_W = 600, DOME_H = 600;
// Zoomed in (DESIGN.md 7.2, "Zoom"): the zoom and where it looks at the square's top left; the
// Follow button at its top right while not following.
constexpr int ZLABEL_X = DOME_X + 8, ZLABEL_Y = DOME_Y + 8, ZLABEL_H = 28;
constexpr int FOLLOW_W = 124, FOLLOW_H = 48, FOLLOW_X = DOME_X + DOME_W - 8 - FOLLOW_W, FOLLOW_Y = DOME_Y + 8;
constexpr int PANEL_X = 740, PANEL_W = 520;
constexpr int SCRUB_Y = 470, SCRUB_H = 60, SCRUB_X = PANEL_X + 10, SCRUB_W = PANEL_W - 30;
constexpr int BTN_Y = 560, BTN_H = 64;
constexpr int PLAY_X = PANEL_X, PLAY_W = 150;
constexpr int SPEED_X = PANEL_X + 166, SPEED_W = 108;  // three of them, 1x 10x 60x
constexpr int ROW2_Y = 640;
constexpr int LIVE_X = PANEL_X, LIVE_W = 170;
static_assert((int)(sizeof("Live at 00:00") - 1) * 12 <= LIVE_W - 8, "the greyed Live button's words");
constexpr int DETAILS_X = PANEL_X + 186, DETAILS_W = 314;
constexpr float kSpeeds[3] = {1.0f, 10.0f, 60.0f};
// The panel's words (Font0: 6 px a letter at size 1): what fits between PANEL_X and the screen's
// right edge, checked here for every status line at its longest.
constexpr int panelChars(int size) { return (1280 - PANEL_X) / (6 * size); }
constexpr char kSubShadow[] = "in the Earth's shadow: can't be seen";
constexpr char kSubLit[] = "lit, but in a bright sky or too low";  // was 46 letters: off the screen
static_assert(sizeof kSubShadow - 1 <= panelChars(2) && sizeof kSubLit - 1 <= panelChars(2), "the panel's status line");
static_assert(sizeof("brightness ~-9.9") - 1 <= panelChars(2), "the panel's status line");
static_assert(sizeof("NNW, 90 deg up") - 1 <= panelChars(3) && sizeof("not risen yet") - 1 <= panelChars(3), "the position");
// The clock with seconds and a zone name of up to 7 letters (clock_zone), at size 5 and in the
// vanishing line; that line's countdown and its end.
static_assert(sizeof("00:00:00 ") - 1 + 7 <= panelChars(5), "the clock");
static_assert(sizeof("Vanishes into shadow at 00:00:00 ") - 1 + 7 <= panelChars(2), "the vanishing line");
static_assert(sizeof("Vanishes into shadow in 59 min 59 s") - 1 <= panelChars(2), "the vanishing line");
static_assert(sizeof("Gone: into the Earth's shadow") - 1 <= panelChars(2), "the vanishing line");
// What the dome is drawn into: the canvas, and up to three panel pages (screen.h page mode).
constexpr int kTargets = 4;

constexpr uint16_t LINE_COL = theme::rgb(0x2c, 0x4a, 0x70);
// The constellations' names: a light blue, apart from the stars' grey and the planets' amber, and
// bright enough to read (the user's sight; until 29 Nov a dim 0x4a6a90 at the smallest size).
constexpr uint16_t LABEL_COL = theme::rgb(0x9c, 0xc4, 0xf0);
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
    // The view (DESIGN.md 7.2, "Zoom"; dome_view.h): pinched in, dragged about, following.
    sky::DomeView view;
    uint32_t viewMs = 0;      // when the view last stepped (a glide's clock)
    bool onDome = false;      // the touch began on the dome
    int fingers = 0;          // on the screen in the last loop
    float pinchDist = 0, pinchX = 0, pinchY = 0;
    uint32_t tapMs = 0;       // a single tap on the dome (a double tap's first), when and where
    int tapX = 0, tapY = 0;
    bool compassOut = true;   // the N/E/S/W round the square are drawn (1x)
    int liveSeen = -1;        // the Live button's state (sky::LiveState) when last looked at
    bool devRedraw = false;   // ##Z set the view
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

// Between two directions (east, north, up), a fraction t of the way: the chord's point made a
// unit vector again (as good as the great circle over a track's 5 seconds).
sky::Vec3f towards(sky::Vec3f a, sky::Vec3f b, float t) {
    sky::Vec3f r{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    const float l = sqrtf(sky::dot(r, r));
    if (l > 1e-6f) r = {r.x / l, r.y / l, r.z / l};
    return r;
}

// Where the satellite is at jd, interpolated along the cached track: between its 5-second
// points by their directions rather than their azimuths (which swing round near the zenith, a
// curl that the zoomed dome would show).
bool satDirAt(double jd, sky::Vec3f &dir, bool &lit, float &mag) {
    const float f = trackIndexAt(jd);
    const int n = (int)g->track.size();
    if (f < 0 || n < 2 || f > n - 1) return false;
    const int i = std::min((int)f, n - 2);
    const float t = f - i;
    const auto &a = g->track[i], &b = g->track[i + 1];
    dir = towards(sky::fromAltAz(a.el, a.az), sky::fromAltAz(b.el, b.az), t);
    lit = t < 0.5f ? a.sunlit : b.sunlit;
    mag = t < 0.5f ? a.mag : b.mag;
    return true;
}

bool satAt(double jd, float &az, float &el, bool &lit, float &mag) {
    sky::Vec3f d;
    if (!satDirAt(jd, d, lit, mag)) return false;
    sky::altAz(d, el, az);
    if (az < 0) az += 360;
    if (az >= 360) az -= 360;
    return true;
}

// The satellite at jd as the whole-sky dome's unit coordinates (dome_view.h), on the horizon if
// it's just below: where following puts the view's centre.
bool satUnitAt(double jd, float &u, float &v) {
    sky::Vec3f d;
    bool lit;
    float mag;
    if (!satDirAt(jd, d, lit, mag)) return false;
    if (d.z < 0) d = towards(d, {d.x, d.y, 0}, 1);
    sky::dirToUnit(kDome, d, u, v);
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

// What this frame drew over the sky (screen boxes): given back to the sky's renderer as the places
// to put the sky back next time this page is drawn (DomeRenderer::drawOver).
std::vector<sky::DomeRenderer::Rect> g_boxes;
void drew(int x0, int y0, int x1, int y1) {
    x0 = std::max(x0, DOME_X), y0 = std::max(y0, DOME_Y), x1 = std::min(x1, DOME_X + DOME_W), y1 = std::min(y1, DOME_Y + DOME_H);
    if (x1 > x0 && y1 > y0) g_boxes.push_back({x0, y0, x1, y1});
}

// A segment cut to the dome's square, a wide line's half width inside it (Liang-Barsky); false if
// none of it is inside.
bool clipToSquare(float &x0, float &y0, float &x1, float &y1) {
    const float l = DOME_X + 1.5f, t = DOME_Y + 1.5f, r = DOME_X + DOME_W - 1.5f, b = DOME_Y + DOME_H - 1.5f;
    const float dx = x1 - x0, dy = y1 - y0;
    float u0 = 0, u1 = 1;
    const float p[4] = {-dx, dx, -dy, dy}, q[4] = {x0 - l, r - x0, y0 - t, b - y0};
    for (int k = 0; k < 4; ++k) {
        if (p[k] == 0) {
            if (q[k] < 0) return false;
            continue;
        }
        const float u = q[k] / p[k];
        if (p[k] < 0) u0 = std::max(u0, u);
        else u1 = std::min(u1, u);
        if (u0 > u1) return false;
    }
    const float ax = x0 + u0 * dx, ay = y0 + u0 * dy;
    x1 = x0 + u1 * dx, y1 = y0 + u1 * dy;
    x0 = ax, y0 = ay;
    return true;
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
            drew(r.x, r.y, r.x + r.w, r.y + r.h);
        }
        g_labels.push_back(r);  // placed all the same, so the labels after land where they did
        return;
    }
}

// The dome being drawn: kDome, or zoomed in and moved (the model's view: dome_view.h).
sky::Dome g_vd = kDome;
bool zoomedIn() { return g_vd.radius > kDome.radius; }
bool project(sky::Vec3f enu, float &x, float &y) { return sky::domeProject(g_vd, enu, x, y); }
// Whether a box (screen pixels) reaches the dome's square: what doesn't is not drawn.
bool inSquare(float x0, float y0, float x1, float y1) {
    return x1 >= DOME_X && x0 < DOME_X + DOME_W && y1 >= DOME_Y && y0 < DOME_Y + DOME_H;
}

// A disc labels keep off.
void keepClear(float x, float y, int r) { g_labels.push_back({(int)x - r, (int)y - r, 2 * r + 1, 2 * r + 1}); }

// The Moon's disc: 11 px at 1x, a little bigger zoomed in (15 at 4x).
int moonRadius() { return (int)lroundf(11.0f * sqrtf(sqrtf(g_vd.radius / kDome.radius))); }

void drawMoon(const sky::MoonView &mv, uint16_t bg) {
    float x, y;
    if (mv.altDeg < 0 || !project(mv.enu, x, y)) return;
    auto &c = *g_dc;
    const int R = moonRadius();
    if (!inSquare(x - R, y - R, x + R, y + R)) return;
    // The bright limb faces the Sun; the dark part is the disc less a circle moved towards the
    // Sun by twice the radius times the lit fraction (a fair likeness of the phase).
    const float ang = sky::domeAngleTowards(g_vd, mv.enu, mv.sunEnu);
    const float off = 2.0f * R * mv.illuminated;
    const float sx = x - cosf(ang) * off, sy = y - sinf(ang) * off;
    const uint16_t lit = theme::rgb(0xee, 0xea, 0xd8), dark = mix(bg, theme::rgb(0x50, 0x50, 0x58), 0.5f);
    if (!culled((int)x - R - 1, (int)y - R - 1, (int)x + R + 1, (int)y + R + 1)) drew((int)x - R - 1, (int)y - R - 1, (int)x + R + 2, (int)y + R + 2);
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
    sky::DomeView view;  // the view it was drawn with (g_vd is its dome)
};
Model g_model;
bool g_modelOk = false;
bool g_needFull[kTargets] = {true, true, true, true};
uint32_t g_pageWritesSeen = 0;  // screen::pageWrites() when the pages were last known
Label g_markWas[kTargets] = {};  // the marker's box in each target
std::vector<Label> g_staticLabels;
std::vector<sky::DomeRenderer::Rect> g_staticBoxes;  // drawStatic's boxes for the model (drew())
// Each page's memory of the sky drawn into it (in PSRAM), and the boxes drawn over that sky
// (static overlays, marker, zoom label): a frame with a new model is drawn over the page's last
// one - its stars, lines and rings taken out, these boxes put back - not the whole square filled
// again (DomeRenderer::drawOver: 720 KB of PSRAM traffic, 11.5 ms, saved).
sky::DomeRenderer::PageMemory *g_mem[kTargets] = {};
std::vector<sky::DomeRenderer::Rect> g_overBoxes[kTargets];

// sky: the sky worked out again for jd (its turn, the Sun's colour, the star limit); else only
// the view changed (a pinch, a drag, the satellite followed), and the sky is as it was.
void newModel(double jd, bool sky) {
    if (sky || !g_modelOk) {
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
    }
    g_model.view = g->view;
    g_vd = sky::viewDome(kDome, g_model.view);
    if (g_renderer && g_renderer->ok()) {
        const uint32_t k0 = micros();
        sky::DomeColours col{theme::BG, g_model.bg, theme::BORDER, mix(g_model.bg, RING_COL, 0.7f), g_model.lineCol};
        col.fineRings = mix(g_model.bg, RING_COL, 0.4f);
        g_renderer->setView(g_vd, zoomedIn());
        // Zoomed in, fainter stars (dome_view.h: to the catalogue's V 6.0 at the most).
        const float zoom = g_model.view.zoom;
        g_renderer->prepare(g_model.m, g_model.limit + sky::zoomStarBoost(zoom), col, false, sky::zoomStarLook(zoom));
        g_prepUs = micros() - k0;
    }
    g_modelOk = true;
    for (auto &f : g_needFull) f = true;
}

// How far the view has moved from the model's, in screen pixels at its zoom; a change of zoom or
// of following (the Follow button comes or goes) counts as far.
float viewMovedPx(const sky::DomeView &a, const sky::DomeView &b) {
    if (a.zoom != b.zoom || a.follow != b.follow) return 1e9f;
    return hypotf(a.cu - b.cu, a.cv - b.cv) * kDome.radius * a.zoom;
}
constexpr float kViewStepPx = 0.25f;  // a view moved less than this is drawn as it was

// 2: the sky has to be worked out again; 1: only the view moved; 0: as it is.
int modelStale(double jd) {
    if (!g_modelOk || g->bodiesJd != g_model.bodiesJd) return 2;
    // The sky's turn at the rim, at the zoom drawn.
    const float turnPx = (float)(fabs(jd - g_model.jd) * 360.9856) * (g_vd.radius / 90.0f);
    if (turnPx > 0.35f) return 2;
    float sunAlt, sunAz;
    sky::altAz(sky::sunHorizon(jd, observer()), sunAlt, sunAz);
    if (skyColour(sunAlt) != g_model.bg) return 2;
    return viewMovedPx(g->view, g_model.view) >= kViewStepPx ? 1 : 0;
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
    // Through M5GFX into the canvas (no page mode): always whole, the view's dome.
    const int cx = (int)g_vd.cx, cy = (int)g_vd.cy, R = (int)g_vd.radius;
    c.fillRect(DOME_X, DOME_Y, DOME_W, DOME_H, theme::BG);
    c.fillCircle(cx, cy, R, md.bg);
    c.drawCircle(cx, cy, R, theme::BORDER);
    c.drawCircle(cx, cy, R * 2 / 3, mix(md.bg, RING_COL, 0.7f));   // 30 degrees up
    c.drawCircle(cx, cy, R / 3, mix(md.bg, RING_COL, 0.7f));       // 60 degrees up
    if (zoomedIn()) {
        // 15, 45 and 75 degrees up, fainter, and a cross at the zenith (the renderer's fine rings).
        const uint16_t fine = mix(md.bg, RING_COL, 0.4f);
        c.drawCircle(cx, cy, R * 5 / 6, fine);
        c.drawCircle(cx, cy, R / 2, fine);
        c.drawCircle(cx, cy, R / 6, fine);
        c.drawFastHLine(cx - 6, cy, 13, mix(md.bg, RING_COL, 0.7f));
        c.drawFastVLine(cx, cy - 6, 13, mix(md.bg, RING_COL, 0.7f));
    }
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
    // Zoomed in, deeper and their stamps a step on (dome_view.h); at 1x the limit and look as ever.
    const float limit = md.limit + sky::zoomStarBoost(md.view.zoom);
    const sky::StarLook look = sky::zoomStarLook(md.view.zoom);
    const int ns = sky::starsBrighterThan(limit);
    if (ns > 0) {
        static std::vector<sky::Vec3f> sv;
        sv.resize(ns);
        sky::starsToFrame(md.m, ns, sv.data());
        for (int i = 0; i < ns; ++i) {
            float x, y;
            if (!project(sv[i], x, y) || !inSquare(x - 4, y - 4, x + 4, y + 4)) continue;
            const float mag = sky::starMag(i);
            const uint16_t col = sky::starColor565(i);
            const int px = (int)x, py = (int)y;
            if (mag < look.discMag) {
                c.fillCircle(px, py, mag < look.disc4Mag ? 4 : (mag < look.disc3Mag ? 3 : 2), col);
            } else if (mag < limit - look.crossBelowLimit) {
                const uint16_t edge = mix(md.bg, col, 0.5f);
                c.drawPixel(px, py, col);
                c.drawPixel(px - 1, py, edge);
                c.drawPixel(px + 1, py, edge);
                c.drawPixel(px, py - 1, edge);
                c.drawPixel(px, py + 1, edge);
            } else {
                c.drawPixel(px, py, mix(md.bg, col, 0.7f + 0.3f * sky::starLevel(mag, limit)));
            }
        }
    }
}

// Zoomed in (DESIGN.md 7.2, "Zoom"): "2.5x  SSE, 40 deg up" - how far in, and where the view's
// centre looks - at the square's top left; and while not following, the Follow button at its top
// right. Over the sky, each frame after the marker.
String zoomText() {
    const sky::DomeView &v = g_model.view;
    float x, y;
    sky::unitToScreen(kDome, sky::DomeView(), v.cu, v.cv, x, y);
    float alt, az;
    sky::altAz(sky::domeUnproject(kDome, x, y), alt, az);
    if (az < 0) az += 360;
    char t[40];
    if (alt > 85) snprintf(t, sizeof t, "%.1fx  overhead", v.zoom);
    else snprintf(t, sizeof t, "%.1fx  %s, %d deg up", v.zoom, compass(az), (int)lroundf(std::max(0.0f, alt)));
    return String(t);
}
Label zoomLabelBox() { return {ZLABEL_X, ZLABEL_Y, 12 * (int)zoomText().length() + 16, ZLABEL_H}; }
bool followShown() { return zoomedIn() && !g_model.view.follow; }

// What stays put while the model does: the pass's track and its appear/vanish rings, the
// planets, the Moon, the constellation names, and their labels (placed the same way every time,
// so drawing them again clipped gives the same pixels).
void drawStatic() {
    auto &c = *g_dc;
    const Model &md = g_model;
    g_labels.clear();
    g_boxes.clear();
    if (zoomedIn()) {
        // The zoom's label and the Follow button (drawOverlays) kept clear of the labels.
        g_labels.push_back(zoomLabelBox());
        if (!md.view.follow) g_labels.push_back({FOLLOW_X, FOLLOW_Y, FOLLOW_W, FOLLOW_H});
        // The compass letters at the horizon, where it is in the square: each 18 px outside it.
        static const char *const letters[4] = {"N", "E", "S", "W"};
        c.setTextSize(3);
        c.setTextDatum(MC_DATUM);
        c.setTextColor(theme::GREY);
        for (int k = 0; k < 4; ++k) {
            float x, y;
            project(sky::fromAltAz(0, 90.0f * k), x, y);
            const int lx = (int)lroundf(x + (x - g_vd.cx) / g_vd.radius * 18), ly = (int)lroundf(y + (y - g_vd.cy) / g_vd.radius * 18);
            const Label r{lx - 10, ly - 12, 20, 24};
            if (r.x < DOME_X || r.x + r.w > DOME_X + DOME_W || r.y < DOME_Y || r.y + r.h > DOME_Y + DOME_H) continue;
            if (!culled(r.x, r.y, r.x + r.w, r.y + r.h)) {
                c.drawString(letters[k], lx, ly);
                drew(r.x, r.y, r.x + r.w, r.y + r.h);
            }
            g_labels.push_back(r);
        }
        c.setTextDatum(TL_DATUM);
    }
    // The track: every 5 s piece, and zoomed in each cut in up to 4 between its ends' directions
    // (a pass's curve, and its shadow's dashes about as long as at 1x).
    const int n = (int)g->track.size();
    const int cuts = zoomedIn() ? std::max(1, std::min(4, (int)ceilf(md.view.zoom))) : 1;
    sky::Vec3f ld;
    float lx = 0, ly = 0;
    bool lok = false;
    for (int i = 0; i < n; ++i) {
        const auto &p = g->track[i];
        const sky::Vec3f d = sky::fromAltAz(std::max(p.el, 0.0f), p.az);
        float x, y;
        const bool ok = p.el > -0.5f && project(d, x, y);
        if (ok && lok) {
            const auto &a = g->track[i - 1];
            const int style = inVisible(a.jd) && inVisible(p.jd) ? 2 : (a.sunlit ? 1 : 0);
            float px = lx, py = ly;
            for (int j = 1; j <= cuts; ++j) {
                float qx = x, qy = y;
                if (j < cuts) project(towards(ld, d, (float)j / cuts), qx, qy);
                const bool gap = style == 0 && (i * cuts + j - 1) % 2 != 0;  // in shadow: dashed
                const int bx0 = (int)std::min(px, qx) - 3, by0 = (int)std::min(py, qy) - 3, bx1 = (int)std::max(px, qx) + 3,
                          by1 = (int)std::max(py, qy) + 3;
                if (!gap && inSquare(bx0, by0, bx1, by1) && !culled(bx0, by0, bx1, by1)) {
                    drew(bx0, by0, bx1 + 1, by1 + 1);
                    // Cut to the square first: zoomed, an end can lie far outside it, and M5GFX's
                    // wide line on a turned page sprite drew past the clip (the Tab5, 28 Nov 2026).
                    float sx0 = px, sy0 = py, sx1 = qx, sy1 = qy;
                    if (clipToSquare(sx0, sy0, sx1, sy1)) {
                        if (style == 2) c.drawWideLine(sx0, sy0, sx1, sy1, 2.0f, theme::WHITE);
                        else c.drawLine((int)sx0, (int)sy0, (int)sx1, (int)sy1, style == 1 ? theme::GREY : theme::DIM);
                    }
                }
                px = qx;
                py = qy;
            }
        }
        lx = x;
        ly = y;
        ld = d;
        lok = ok;
    }
    auto ringAt = [&](double when, uint16_t col, const char *word) {
        float az, el, mag;
        bool lit;
        float x, y;
        if (!satAt(when, az, el, lit, mag) || !project(sky::fromAltAz(std::max(el, 0.0f), az), x, y)) return;
        if (inSquare(x - 9, y - 9, x + 9, y + 9) && !culled((int)x - 9, (int)y - 9, (int)x + 9, (int)y + 9)) {
            drew((int)x - 9, (int)y - 9, (int)x + 10, (int)y + 10);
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
        if (g->moon.altDeg >= 0 && project(g->moon.enu, x, y)) keepClear(x, y, moonRadius() + 2);
    }
    for (const auto &p : g->planets) {
        float x, y;
        if (!project(md.m.apply(p.dir), x, y)) continue;
        const int r = std::max(2, std::min(6, (int)lroundf(4.0f - (float)p.mag * 0.7f)));
        const uint16_t col = theme::rgb((p.rgb >> 16) & 255, (p.rgb >> 8) & 255, p.rgb & 255);
        if (inSquare(x - r - 1, y - r - 1, x + r + 1, y + r + 1) && !culled((int)x - r - 1, (int)y - r - 1, (int)x + r + 1, (int)y + r + 1)) {
            drew((int)x - r - 1, (int)y - r - 1, (int)x + r + 2, (int)y + r + 2);
            c.fillCircle((int)x, (int)y, r, col);
        }
        char t[24];
        snprintf(t, sizeof t, "%s %.1f", p.name, p.mag);
        placeLabel(t, (int)x + 2, (int)y, theme::AMBER);
    }
    drawMoon(g->moon, md.bg);
    c.setTextSize(1);
    // The best-known constellations' names; zoomed in, with room for them, the rest too (rank 2
    // from 2x, 3 from 3x).
    const int ranks = !zoomedIn() || md.view.zoom < 2.0f ? 1 : (md.view.zoom < 3.0f ? 2 : 3);
    for (int k = 0; k < sky::constellationCount(); ++k) {
        if (sky::constellationRank(k) > ranks) continue;
        float x, y;
        if (!project(md.m.apply(sky::constellationLabelJ2000(k)), x, y)) continue;
        placeLabel(sky::constellationName(k), (int)x - 10, (int)y, LABEL_COL, 2);  // the stars' size
    }
    g_staticLabels = g_labels;
    if (g_cull.w == 0) g_staticBoxes = g_boxes;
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
    if (!project(sky::fromAltAz(el, az), x, y) || !inSquare(x - 11, y - 11, x + 11, y + 11)) return box;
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

// Zoomed in: the label and the Follow button (zoomText and the rest, above), over the sky.
void drawOverlays() {
    if (!zoomedIn()) return;
    auto &c = *g_dc;
    const String t = zoomText();
    const Label b = zoomLabelBox();
    drew(b.x, b.y, b.x + b.w, b.y + b.h);
    c.fillRoundRect(b.x, b.y, b.w, b.h, 6, theme::BG);
    c.setTextSize(2);
    c.setTextDatum(ML_DATUM);
    const int sp = t.indexOf(' ');
    c.setTextColor(theme::WHITE);
    c.drawString(t.substring(0, sp), b.x + 8, b.y + b.h / 2);
    c.setTextColor(theme::DIM);
    c.drawString(t.substring(sp), b.x + 8 + 12 * sp, b.y + b.h / 2);
    if (followShown()) {
        drew(FOLLOW_X, FOLLOW_Y, FOLLOW_X + FOLLOW_W, FOLLOW_Y + FOLLOW_H);
        c.fillRoundRect(FOLLOW_X, FOLLOW_Y, FOLLOW_W, FOLLOW_H, 8, theme::BTN);
        c.drawRoundRect(FOLLOW_X, FOLLOW_Y, FOLLOW_W, FOLLOW_H, 8, theme::KNOB);
        c.setTextDatum(MC_DATUM);
        c.setTextColor(theme::WHITE);
        c.drawString("Follow", FOLLOW_X + FOLLOW_W / 2, FOLLOW_Y + FOLLOW_H / 2);
    }
    c.setTextDatum(TL_DATUM);
}

uint32_t g_wholeFrames = 0, g_overFrames = 0;  // sky drawn whole, or over the page's last, for the log

void drawDome() {
    auto &c = *g_dc;
    const double jd = g->simJd;
    c.setFont(&fonts::Font0);
    g_prepUs = g_skyUs = 0;
    if (g_backPage && !g_renderer) {
        g_renderer = new sky::DomeRenderer(
            kDome, DOME_X, DOME_Y, DOME_W, DOME_H, true,
            [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }, heap_caps_free);
        for (auto &m : g_mem)
            m = new sky::DomeRenderer::PageMemory([](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); },
                                                  heap_caps_free);
    }
    const bool pages = g_backPage && g_renderer && g_renderer->ok();
    // The sky worked out again (2), or only the view moved (1): either way drawn whole.
    const int stale = pages ? modelStale(jd) : 2;
    if (stale) newModel(jd, stale == 2);
    const int t = g_pt;
    if (pages && g_needFull[t]) {
        // A new model: the sky over what this page last showed (whole if it can't be).
        const uint32_t k0 = micros();
        uint16_t *base;
        int xs, ys;
        screen::pageLayout(g_backPage, base, xs, ys);
        const bool whole = g_renderer->drawOver({base, xs, ys, DOME_X, DOME_Y, DOME_X + DOME_W, DOME_Y + DOME_H}, *g_mem[t],
                                                g_overBoxes[t].data(), (int)g_overBoxes[t].size());
        g_skyUs += micros() - k0;
        ++(whole ? g_wholeFrames : g_overFrames);
        drawStatic();
        g_needFull[t] = false;
    } else if (!pages) {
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
    // What lies over this page's sky now, for its next new model: the static overlays (as drawn
    // whole for this model), the marker and the zoom's label and button.
    g_boxes = g_staticBoxes;
    if (g_markWas[t].w > 0) drew(g_markWas[t].x, g_markWas[t].y, g_markWas[t].x + g_markWas[t].w, g_markWas[t].y + g_markWas[t].h);
    drawOverlays();
    if (pages) g_overBoxes[t] = g_boxes;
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

// A button with nothing behind it for now (overhead's GREYED look): outlined, its label grey.
void greyButton(int x, int y, int w, int h, const String &text) {
    auto &c = *g_pc;
    c.drawRoundRect(x, y, w, h, 8, theme::GREYED);
    c.setTextSize(2);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::GREYED);
    c.drawString(text, x + w / 2, y + h / 2);
}

// The pass against the clock: not risen yet, up now (Live can join it), or set (dome_view.h).
sky::LiveState liveState() {
    return sky::liveState(astro::jdFromUnix((double)time(nullptr)), g->row.aosJd, g->row.losJd);
}
bool live() { return liveState() == sky::LiveState::During; }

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
        if (!lit) snprintf(sub, sizeof sub, "%s", kSubShadow);
        else if (inVisible(jd) && !std::isnan(mag)) snprintf(sub, sizeof sub, "brightness %s%.1f", g->row.magApprox ? "~" : "", mag);
        else snprintf(sub, sizeof sub, "%s", kSubLit);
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
    // Live: an ordinary button while the pass is up; before it, greyed with when it can be
    // joined ("Live at 18:27", its rise); after it, greyed "Pass over". The pass's state is in the
    // key, so the button changes by itself at the rise and the set (skyDomeLoop redraws then).
    const sky::LiveState ls = liveState();
    const bool liveOn = ls == sky::LiveState::During && g->playing && g->speed == 0 &&
                        fabs(g->simJd - astro::jdFromUnix((double)time(nullptr))) < 3.0 / 86400;
    const int buttons = (g->playing ? 1 : 0) | (g->speed << 1) | (liveOn ? 8 : 0) | ((int)ls << 4);
    if (buttons != g->buttonsKey[g_pt] || !g->panelStatic[g_pt]) {
        g->buttonsKey[g_pt] = buttons;
        panelPart(BTN_Y - 4, 720 - BTN_Y + 4);
        button(PLAY_X, BTN_Y, PLAY_W, BTN_H, g->playing ? "Pause" : "Play", g->playing);
        static const char *const names[3] = {"1x", "10x", "60x"};
        for (int k = 0; k < 3; ++k) button(SPEED_X + k * (SPEED_W + 8), BTN_Y, SPEED_W, BTN_H, names[k], g->speed == k);
        if (ls == sky::LiveState::During) button(LIVE_X, ROW2_Y, LIVE_W, BTN_H, "Live", liveOn);
        else if (ls == sky::LiveState::Before)
            greyButton(LIVE_X, ROW2_Y, LIVE_W, BTN_H, "Live at " + timetext::clock(unixOf(g->row.aosJd), z, false).substring(0, 5));
        else greyButton(LIVE_X, ROW2_Y, LIVE_W, BTN_H, "Pass over");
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

// The N/E/S/W round the square, drawn once on the canvas (and so into every page): at 1x; zoomed
// in they would say the horizon is just off the square's edge, so they go (the ones at the
// horizon, inside the square, take over while it is in view). A flush into the pages, so every
// page is then drawn whole (pageWrites).
void outerCompass(bool show) {
    auto &c = screen::canvas();
    const int cx = (int)kDome.cx, cy = (int)kDome.cy, R = (int)kDome.radius;
    const int at[4][2] = {{cx, cy - R - 16}, {cx, cy + R + 16}, {cx - R - 18, cy}, {cx + R + 18, cy}};
    static const char *const letters[4] = {"N", "S", "E", "W"};
    c.setFont(&fonts::Font0);
    c.setTextSize(3);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::GREY);
    for (int k = 0; k < 4; ++k) {
        c.fillRect(at[k][0] - 10, at[k][1] - 12, 20, 24, theme::BG);
        const char *l = letters[k];
        if (!kDome.eastLeft && k >= 2) l = letters[5 - k];
        if (show) c.drawString(l, at[k][0], at[k][1]);
        screen::markDirty(at[k][0] - 10, at[k][1] - 12, 20, 24);
    }
    c.setTextDatum(TL_DATUM);
    screen::keepApart();
    screen::flush();
}

void redraw() {
    const uint32_t t0 = micros();
    const bool out = g->view.zoom <= 1.0f;
    if (out != g->compassOut) {
        g->compassOut = out;
        outerCompass(out);
    }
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
            if (g_mem[k]) g_mem[k]->forget();
            g->panelStatic[k] = false;
            g->vanishKey[k] = "";
        }
    }
    // Into the canvas (no pages yet, or none to be had): clipped to the dome's square as the page's
    // sprite is, or a zoomed track runs over the title - and stays there, as the canvas is copied
    // into the pages (seen on the Tab5, 28 Nov 2026).
    if (!page) g_dc->setClipRect(DOME_X, DOME_Y, DOME_W, DOME_H);
    drawDome();
    if (!page) g_dc->clearClipRect();
    // Zoomed, the margin round the square is plain background (the outer N/E/S/W go): painted so
    // again, as M5GFX's circles, words and wide lines on the turned page sprite can land a few
    // pixels past its clip, and nothing else repaints there - panning left rings, dots and bits of
    // labels round the square (the Tab5, 28 Nov 2026).
    if (g->view.zoom > 1.0f) {
        auto &d = *g_dc;
        d.clearClipRect();
        constexpr int TOP = 60, RIGHT = PANEL_X - 10, BOTTOM = 720;
        d.fillRect(0, TOP, DOME_X, BOTTOM - TOP, theme::BG);                                 // left
        d.fillRect(DOME_X, TOP, RIGHT - DOME_X, DOME_Y - TOP, theme::BG);                    // above
        d.fillRect(DOME_X + DOME_W, DOME_Y, RIGHT - DOME_X - DOME_W, BOTTOM - DOME_Y, theme::BG);  // right
        d.fillRect(DOME_X, DOME_Y + DOME_H, DOME_W, BOTTOM - DOME_Y - DOME_H, theme::BG);    // below
        if (page) d.setClipRect(DOME_X, DOME_Y, DOME_W, DOME_H);
    }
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
        Serial.printf("[dome] of the dome: sky kernels prepare %u us + draw %u us, the rest (labels, track, Moon) %u us; "
                      "of the 50, a new sky %u times drawn over the page's last and %u whole; at %.1fx%s\n",
                      (unsigned)(prep / n), (unsigned)(sky / n), (unsigned)((sum[1] - prep - sky) / n), (unsigned)g_overFrames,
                      (unsigned)g_wholeFrames, g->view.zoom, g->view.zoom > 1 ? (g->view.follow ? " following" : " looking about") : "");
        prep = sky = 0;
        g_wholeFrames = g_overFrames = 0;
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
    g_vd = kDome;       // the whole sky (State's view)
    for (auto &w : g_markWas) w = {0, 0, 0, 0};
    for (auto *m : g_mem)
        if (m) m->forget();
    g->norad = norad;
    g->row = *row;
    for (const auto &t : table->tracks)
        if (t.norad == norad && fabs(t.aosJd - row->aosJd) < 2.0 / 86400) g->track.assign(t.points.begin(), t.points.end());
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
    g->lastMs = g->viewMs = millis();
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

    // Touch: a finger on the scrub bar moves the time; on the dome two fingers pinch (zoom) and,
    // zoomed in, one looks around (as the globe: GlobeScreen); a lift that hardly moved is a tap.
    bool changed = false;
    const int fingers = M5.Touch.getCount();
    if (fingers > 0) {
        const auto t = M5.Touch.getDetail(0);
        if (!g->down) {
            g->down = true;
            g->moved = false;
            g->startX = g->lastX = t.x;
            g->startY = g->lastY = t.y;
            g->scrubbing = ui::inside(t.x, t.y, SCRUB_X - 20, SCRUB_Y, SCRUB_W + 40, SCRUB_H);
            g->onDome = ui::inside(t.x, t.y, DOME_X, DOME_Y, DOME_W, DOME_H);
            g->pinchDist = 0;
            g->fingers = fingers;
        }
        if (g->scrubbing) {
            if (abs(t.x - g->startX) > 12 || abs(t.y - g->startY) > 12) g->moved = true;
            g->lastX = t.x;
            g->lastY = t.y;
            setTimeFromScrub(t.x);
            g->playing = false;
            changed = true;
        } else if (fingers >= 2) {
            // A pinch: the change in the fingers' spacing zooms, about their midpoint (or, following,
            // the satellite at the centre). Never a tap.
            g->moved = true;
            if (g->onDome) {
                const auto u = M5.Touch.getDetail(1);
                const float d = hypotf((float)(t.x - u.x), (float)(t.y - u.y));
                const float mx = 0.5f * (t.x + u.x), my = 0.5f * (t.y + u.y);
                if (g->pinchDist > 0 && d > 0) {
                    const sky::DomeView was = g->view;
                    sky::pinchView(g->view, kDome, d / g->pinchDist, g->pinchX, g->pinchY, mx, my);
                    changed |= g->view.zoom != was.zoom || g->view.cu != was.cu || g->view.cv != was.cv;
                }
                g->pinchDist = d;
                g->pinchX = mx;
                g->pinchY = my;
            }
        } else if (g->fingers != fingers) {
            // Down to one finger from a pinch: it carries on from where it is.
            g->pinchDist = 0;
            g->lastX = t.x;
            g->lastY = t.y;
        } else if (t.x != g->lastX || t.y != g->lastY) {
            if (abs(t.x - g->startX) > 12 || abs(t.y - g->startY) > 12) g->moved = true;
            // One finger on the dome, zoomed in: the sky moves with it, and following stops.
            if (g->moved && g->onDome && g->view.zoom > 1.0f) {
                sky::dragView(g->view, kDome, (float)(t.x - g->lastX), (float)(t.y - g->lastY));
                changed = true;
            }
            g->lastX = t.x;
            g->lastY = t.y;
        }
        g->fingers = fingers;
    } else if (g->down) {
        g->down = false;
        g->fingers = 0;
        g->pinchDist = 0;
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
            if (ui::inside(x, y, LIVE_X, ROW2_Y, LIVE_W, BTN_H) && live()) {  // greyed: nothing
                g->simJd = astro::jdFromUnix((double)time(nullptr));
                g->speed = 0;
                g->playing = true;
                changed = true;
            }
            // On the dome (the satellite itself opened its details, above): the Follow button,
            // or a second tap soon after the first - the whole sky again.
            if (ui::inside(x, y, DOME_X, DOME_Y, DOME_W, DOME_H)) {
                if (followShown() && ui::inside(x, y, FOLLOW_X - 8, FOLLOW_Y - 8, FOLLOW_W + 16, FOLLOW_H + 16)) {
                    float su, sv;
                    if (satUnitAt(g->simJd, su, sv)) sky::startFollow(g->view, su, sv);
                    else g->view.follow = true;
                    g->tapMs = 0;
                    changed = true;
                } else if (sky::isDoubleTap(g->tapMs, g->tapX, g->tapY, now, x, y)) {
                    sky::resetView(g->view);
                    g->tapMs = 0;
                    changed = true;
                } else {
                    g->tapMs = now;
                    g->tapX = x;
                    g->tapY = y;
                }
            }
        }
    }
    // The view: following, the satellite at its centre (or on its way there after Follow).
    {
        const float dt = (float)(now - g->viewMs) / 1000.0f;
        g->viewMs = now;
        float su, sv;
        if (g->view.follow && satUnitAt(g->simJd, su, sv)) sky::followStep(g->view, kDome, su, sv, dt);
    }
    // Redrawn as the time moves: about ten times a second while playing (the panel's clock
    // shows seconds).
    const bool due = g->playing && now - g->lastDrawMs >= 100 && fabs(g->simJd - g->drawnJd) * 86400 >= 0.5;
    // Zoomed in, the view moving (following as it plays, a glide): up to 30 times a second, once
    // it has moved half a pixel - smooth at 60x, a few frames a second at 1x.
    const bool viewDue = g_modelOk && viewMovedPx(g->view, g_model.view) >= 0.5f && now - g->lastDrawMs >= 33;
    // The pass rising or setting in real time: the Live button changes.
    const int ls = (int)liveState();
    const bool liveDue = ls != g->liveSeen;
    g->liveSeen = ls;
    const bool dev = g->devRedraw;
    g->devRedraw = false;
    // A flush into the pages (the Tab5 turned over) wiped the dome from the page shown: at once.
    if (changed || due || viewDue || liveDue || dev || screen::pageWrites() != g_pageWritesSeen) redraw();
    return SkyDomeAction::NONE;
}

uint32_t skyDomeNorad() { return g ? g->norad : 0; }

void skyDomeDevZoom() {
    if (!g) return;
    const float z = g->view.zoom < 1.5f ? 2.0f : (g->view.zoom < 3.0f ? 4.0f : 1.0f);
    sky::resetView(g->view);
    g->view.zoom = z;
    float su, sv;
    if (satUnitAt(g->simJd, su, sv)) sky::followStep(g->view, kDome, su, sv, 0);
    g->devRedraw = true;
    Serial.printf("[dome] %.0fx (##Z), following\n", z);
}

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
    // Zoomed in and looking elsewhere: following again, gliding to the satellite (the Follow
    // button's way), so "go Live at rise" finds it at the centre whatever the zoom.
    if (!g->view.follow) {
        float su, sv;
        if (satUnitAt(g->simJd, su, sv)) sky::startFollow(g->view, su, sv);
        else g->view.follow = true;
    }
    redraw();
    return true;
}
