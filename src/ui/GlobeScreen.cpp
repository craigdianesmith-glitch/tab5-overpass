#include "ui/GlobeScreen.h"

#include <M5Unified.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <memory>

#include "app/AppState.h"
#include "data/Catalogue.h"
#include "data/CloudData.h"
#include "data/EarthData.h"
#include "globe.h"
#include "globe_kernels.h"
#include "globe_names.h"
#include "globe_scene.h"
#include "satellite.h"
#include "screen.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

namespace {

// Font0's glyphs (M5GFX's copy of Adafruit GFX's glcdfont), for the country names' letters
// (globe::drawNames), as Overhead's radar draws its place names.
namespace glcd {
#include <lgfx/Fonts/glcdfont.h>
}

constexpr int W = 1280, H = 720;
// The Earth is shaded in bands of rows, each core taking the next band not yet taken, so each
// gets a fair share whatever part of the screen the Earth fills (a top/bottom split left core 0
// with 94 ms and core 1 with 27 in the view from outside). A multiple of 12, as globe.h asks.
// Each band's lines, stars and markers are drawn right after its Earth, while the band's 69 KB
// are still in the cache.
constexpr int BAND = 48;
constexpr int MAX_BANDS = (W + BAND - 1) / BAND;  // the tallest frame (a page) 1280 rows
// The bottom bar's buttons: the two views, then the speeds.
constexpr int BAR_Y = 650, BTN_H = 56, BTN_GAP = 12;
constexpr int MODE_X = 24, MODE_W = 300;
constexpr int SPEED_X = MODE_X + 2 * (MODE_W + BTN_GAP) + 24, SPEED_W = 110;
constexpr float kSpeeds[] = {1.0f, 10.0f, 60.0f};
constexpr const char *kSpeedNames[] = {"Live", "10x", "60x"};

std::unique_ptr<astro::Satellite> g_sat;
astro::Observer g_home;
globe::Scene *g_scene = nullptr;  // 12 KB, in PSRAM
globe::View g_view;
globe::Style g_style, g_dragStyle;
int g_speed = 0;
double g_simJd = 0;        // the simulated time shown
uint32_t g_lastTickMs = 0; // when g_simJd was last moved on
uint32_t g_lastDrawMs = 0;
bool g_redraw = true;
// Touch: one finger drags, two pinch; a touch that hardly moved is a tap.
bool g_down = false, g_moved = false;
int g_lastX = 0, g_lastY = 0, g_startX = 0, g_startY = 0;
float g_pinchDist = 0;
// Timing, logged now and then.
uint32_t g_frames = 0, g_sumUs = 0, g_sumEarthUs = 0, g_worstUs = 0;
uint32_t g_sumOverlayUs = 0, g_sumFlushUs = 0, g_sumSceneUs = 0, g_sumListUs = 0, g_sumNamesUs = 0;

// Two frames of the globe's own, in PSRAM: while one goes to the panel (the PPA, rotated, on
// its own: screen::pushBandStart), both cores draw the next into the other, so the push
// (42 ms for the whole screen) no longer adds to the frame. Words and buttons go on through a
// canvas over each. Only when there is no page mode (screen::pagesBegin() failed), and for ##K's
// check of the canvas layout: 3.6 MB of PSRAM, taken when needed and given back after
// (allocFrames, freeFrames), so that the pages, the Earth's copy and the clouds have room.
constexpr size_t FRAME_BYTES = (size_t)W * H * 2;
uint16_t *g_bufs[2] = {nullptr, nullptr};
M5Canvas *g_canvases[2] = {nullptr, nullptr};
int g_shown = -1;     // the buffer on the panel (or going there), -1 for none yet
bool g_pushing = false;
M5Canvas *g_c = nullptr;  // the canvas being drawn into

// Page mode (screen.h), when the panel has its pages: each frame drawn straight into the
// hidden page, the Earth in the panel's own portrait layout (globe::Frame::turn) and the words
// through a sprite over it, then flipped at vsync. No frame of the globe's own and no rotating
// copy to the panel (the PPA's, 42 ms of PSRAM traffic beside the drawing's every frame).
bool g_paged = false;

// Core 0's half of the Earth.
TaskHandle_t g_worker = nullptr;
SemaphoreHandle_t g_go = nullptr, g_done = nullptr;
globe::Frame g_frame;
globe::EarthScratch *g_scratch0 = nullptr, *g_scratch1 = nullptr;
const globe::Style *g_frameStyle = nullptr;
volatile uint32_t g_workerUs = 0;

// The Earth texture (data/EarthData.h) into both styles: the source earthdata::source() says.
void applyEarth() {
    g_style.earth = earthdata::texture();
    g_dragStyle.earth = g_style.earth;
}
int g_level = -1;  // the texture's level in the last frame (-1: the flat colours)
// Where the frames' texture is read from, for the log: by the pointer in use.
const char *earthFrom() {
    if (!g_style.earth) return earthdata::sourceName(earthdata::Source::None);
    return earthdata::sourceName(g_style.earth == earthdata::copy() ? earthdata::Source::Psram : earthdata::Source::Flash);
}

// The live clouds (data/CloudData.h; docs/CLOUDS.md 6 and 8): the map CloudData holds, taken once a
// frame before its bands start (a map swapped in meanwhile comes with the next frame), fainter as it
// ages past 6 hours and none past a day; Settings' switch, and ##L's: on, on with their shadows, off.
enum class Clouds : uint8_t { On, Shadows, Off };
Clouds g_clouds = Clouds::On;
const uint8_t *g_cloudMap = nullptr;  // this frame's, or nullptr
float g_cloudFade = 1;
constexpr long kCloudFadeFrom = 6 * 3600, kCloudOffAfter = 24 * 3600, kCloudShowAge = 3 * 3600;

// The map's age, seconds (0 with the clock not set yet).
long cloudAge(const uint8_t *m) {
    const time_t now = time(nullptr);
    return now > 1700000000 ? (long)(now - (time_t)clouds::mapFrame(m)) : 0;
}

void takeClouds() {
    const uint8_t *m = AppState::cloudsOn() && g_clouds != Clouds::Off ? clouddata::map() : nullptr;
    float fade = 1;
    if (m) {
        const long age = cloudAge(m);
        if (age > kCloudOffAfter) m = nullptr;  // weather that old is wrong more than right
        else if (age > kCloudFadeFrom)
            fade = 1.0f - 0.6f * (float)(age - kCloudFadeFrom) / (float)(kCloudOffAfter - kCloudFadeFrom);
    }
    g_cloudMap = m;
    g_cloudFade = fade;
    for (globe::Style *st : {&g_style, &g_dragStyle}) {
        st->clouds = m;
        st->cloudShadows = g_clouds == Clouds::Shadows;
        st->cloudOpacity = fade;
    }
}

// "Clouds 02:00 UTC, NOAA", or "Clouds 7 h old, NOAA" past 3 hours (amber past 6: fading).
void cloudLabel(const uint8_t *m, char *out, size_t n, bool &amber) {
    const uint16_t src = clouds::mapSource(m);
    const char *from = src == clouds::kNoaa ? "NOAA" : src == clouds::kEumetsat ? "EUMETSAT" : "?";
    const long age = cloudAge(m);
    amber = age > kCloudFadeFrom;
    if (age > kCloudShowAge) {
        snprintf(out, n, "Clouds %ld h old, %s", age / 3600, from);
    } else {
        const time_t t = (time_t)clouds::mapFrame(m);
        struct tm tm;
        gmtime_r(&t, &tm);
        snprintf(out, n, "Clouds %02d:%02d UTC, %s", tm.tm_hour, tm.tm_min, from);
    }
}

// For the log: what the frames draw of the clouds.
const char *cloudsWhat() {
    if (!AppState::cloudsOn()) return "clouds off in Settings";
    if (g_clouds == Clouds::Off) return "clouds off (##L)";
    if (!g_cloudMap) return clouddata::map() ? "no clouds (the map is over a day old)" : "no cloud map yet";
    return g_clouds == Clouds::Shadows ? "clouds and their shadows" : "clouds";
}

// The country names (Settings' switch; lib/globe/src/globe_names.h): the placer's memory of how
// each was drawn, so that they don't flicker as the satellite moves. In PSRAM (22 KB).
globe::NamePlacer *g_names = nullptr;
int g_namesShown = 0;
bool g_bandNames = false;  // this frame's bands draw the names placed (set before g_listReady)

// The overlay as a list (globe::buildOverlay), made by core 1 while core 0 starts on the bands;
// a band drawn before it is ready has its overlay drawn once it is. In PSRAM (140 KB).
globe::OverlayList *g_list = nullptr;
bool g_withList = false;          // this frame's bands draw their overlay
std::atomic<bool> g_listReady{false};
std::atomic<int> g_nextBand{0};   // the next band not yet taken

// What each page holds (globe::PageMemory): its plain space is not written again frame after
// frame. One for each page, forgotten whenever anything else may have drawn into the pages.
constexpr int MAX_PAGES = 3;
globe::PageMemory *g_mems = nullptr;  // [MAX_PAGES], in PSRAM
uint16_t *g_memPage[MAX_PAGES] = {nullptr, nullptr, nullptr};
uint32_t g_pageWritesSeen = 0;

void forgetPages() {
    for (int i = 0; i < MAX_PAGES; ++i) {
        g_memPage[i] = nullptr;
        if (g_mems) g_mems[i].forget();
    }
}

globe::PageMemory *memoryFor(uint16_t *page) {
    if (!g_mems) return nullptr;
    if (screen::pageWrites() != g_pageWritesSeen) {  // a flush or a copy into the pages
        g_pageWritesSeen = screen::pageWrites();
        forgetPages();
    }
    for (int i = 0; i < MAX_PAGES; ++i)
        if (g_memPage[i] == page) return &g_mems[i];
    for (int i = 0; i < MAX_PAGES; ++i)
        if (!g_memPage[i]) {
            g_memPage[i] = page;
            g_mems[i].forget();
            return &g_mems[i];
        }
    forgetPages();  // more pages than memories: start again
    g_memPage[0] = page;
    return &g_mems[0];
}

// A band's overlay, then (g_bandNames) its country names over it.
void bandOverlay(int y0, int y1) {
    globe::drawOverlay(*g_list, g_frame, y0, y1);
    if (g_bandNames) globe::drawNames(*g_names, g_frame, glcd::font, y0, y1);
}

// This core's share of the frame's bands: the Earth, then (g_withList) its overlay and names.
void drawBands(globe::EarthScratch *scratch) {
    int pending[MAX_BANDS];
    int np = 0;
    const int h = g_frame.height;
    for (;;) {
        const int b = g_nextBand.fetch_add(1);
        if (b * BAND >= h) break;
        const int y0 = b * BAND, y1 = std::min(y0 + BAND, h);
        globe::renderEarth(*g_scene, g_view, g_frame, y0, y1, g_frameStyle, scratch);
        if (!g_withList) continue;
        if (!g_listReady.load(std::memory_order_acquire)) {
            if (np < MAX_BANDS) pending[np++] = b;
            continue;
        }
        for (int i = 0; i < np; ++i) bandOverlay(pending[i] * BAND, std::min(pending[i] * BAND + BAND, h));
        np = 0;
        bandOverlay(y0, y1);
    }
    if (!g_withList || !np) return;
    // Waiting for core 1's list: a short spin, then a tick's sleep at a time. A spin alone at this
    // task's priority starves core 0's lower ones, and core 1 may be waiting on one of them (a lock
    // the predictor or the net task holds): on 28 Nov 2026 that deadlocked until the task watchdog
    // restarted the Tab5 (AppState::namesOn() was read between g_go and g_listReady).
    for (const uint32_t t0 = micros(); !g_listReady.load(std::memory_order_acquire);) {
        if (micros() - t0 < 1000) taskYIELD();
        else vTaskDelay(1);
    }
    for (int i = 0; i < np; ++i) bandOverlay(pending[i] * BAND, std::min(pending[i] * BAND + BAND, h));
}

void worker(void *) {
    for (;;) {
        xSemaphoreTake(g_go, portMAX_DELAY);
        const uint32_t t0 = micros();
        drawBands(g_scratch0);
        g_workerUs = micros() - t0;
        xSemaphoreGive(g_done);
    }
}

// Internal RAM if it can be had (the Earth's working rows are read and written all the time),
// else PSRAM.
void *internalOr(size_t bytes) {
    void *p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
}

bool setUp() {
    if (!g_scene) g_scene = (globe::Scene *)heap_caps_calloc(1, sizeof(globe::Scene), MALLOC_CAP_SPIRAM);
    if (!g_scratch0) g_scratch0 = (globe::EarthScratch *)internalOr(sizeof(globe::EarthScratch));
    if (!g_scratch1) g_scratch1 = (globe::EarthScratch *)internalOr(sizeof(globe::EarthScratch));
    if (!g_list) g_list = (globe::OverlayList *)heap_caps_malloc(sizeof(globe::OverlayList), MALLOC_CAP_SPIRAM);
    if (!g_names) {
        g_names = (globe::NamePlacer *)heap_caps_malloc(sizeof(globe::NamePlacer), MALLOC_CAP_SPIRAM);
        if (g_names) new (g_names) globe::NamePlacer();
    }
    if (!g_mems) {
        g_mems = (globe::PageMemory *)heap_caps_malloc(MAX_PAGES * sizeof(globe::PageMemory), MALLOC_CAP_SPIRAM);
        if (g_mems)
            for (int i = 0; i < MAX_PAGES; ++i) new (&g_mems[i]) globe::PageMemory();
    }
    if (!g_go) g_go = xSemaphoreCreateBinary();
    if (!g_done) g_done = xSemaphoreCreateBinary();
    if (!g_worker) xTaskCreatePinnedToCore(worker, "globe", 8192, nullptr, 2, &g_worker, 0);
    g_shown = -1;
    g_pushing = false;
    return g_scene && g_scratch0 && g_scratch1 && g_list && g_names && g_go && g_done && g_worker;
}

// The globe's own two landscape frames (and their canvases), when there is no page mode or for
// ##K; false if the PSRAM hasn't room for both.
bool allocFrames() {
    for (int i = 0; i < 2; ++i) {
        if (!g_bufs[i]) g_bufs[i] = (uint16_t *)heap_caps_aligned_alloc(64, FRAME_BYTES, MALLOC_CAP_SPIRAM);
        if (g_bufs[i] && !g_canvases[i]) {
            g_canvases[i] = new M5Canvas();
            g_canvases[i]->setColorDepth(16);
            g_canvases[i]->setBuffer(g_bufs[i], W, H, 16);
        }
    }
    return g_bufs[0] && g_bufs[1];
}

// Given back (a canvas set on a buffer of ours never frees it: the buffer is freed here).
void freeFrames() {
    if (g_pushing) screen::pushBandWait();
    g_pushing = false;
    g_shown = -1;
    for (int i = 0; i < 2; ++i) {
        delete g_canvases[i];
        g_canvases[i] = nullptr;
        heap_caps_free(g_bufs[i]);
        g_bufs[i] = nullptr;
    }
}

// The page's memory told of screen rect (x, y, w, h) drawn over by the words (and the buttons when
// they aren't the page's covers), a pixel more each way, in the frame's turned layout.
void drawn(int x, int y, int w, int h) {
    if (!g_frame.memory) return;
    x -= 2, y -= 2, w += 4, h += 4;
    int fx = x, fy = y, fw = w, fh = h;
    if (g_frame.turn == 1)  // screen (X, Y) at frame (Y, height - 1 - X)
        fx = y, fy = g_frame.height - x - w, fw = h, fh = w;
    else if (g_frame.turn == 3)  // at frame (width - 1 - Y, X)
        fx = g_frame.width - y - h, fy = x, fw = h, fh = w;
    globe::markDrawn(*g_frame.memory, g_frame, fx, fy, fw, fh);
}

// A line of text at (x, y) with the canvas's datum (TL or ML), its box told to the memory.
void text(const char *str, int x, int y) {
    auto &c = *g_c;
    const int tw = c.textWidth(str), th = c.fontHeight();
    c.drawString(str, x, y);
    const int top = c.getTextDatum() == ML_DATUM ? y - th / 2 - 1 : y;
    drawn(x, top, tw + 1, th + 2);
}

// Back (as ui::drawBackButton() draws it on the screen's canvas, but for the corners) and the bottom
// bar's buttons: the two views, then the speeds. Drawn over every frame; in page mode they are the
// page's covers (globe::setCovers): the frame leaves their pixels alone and they are painted again
// only where the page doesn't hold them already - where the words went over them since, or their
// look changed - through the canvas's clip (M5GFX's fillRoundRect and drawString write exactly
// their unclipped pixels inside a clip and none outside it). Over plain space nothing of them is
// written at all; the picture is the same.
struct Button {
    int x, y, w, h, r;
    const char *label;
    bool on;
};
constexpr int BUTTONS = 6;
Button g_buttons[BUTTONS];
bool g_covered = false;  // this frame's buttons are its page's covers

void layButtons() {
    g_buttons[0] = {ui::BACK_X, ui::BACK_Y, ui::BACK_W, ui::BACK_H, 8, "Back", false};
    g_buttons[1] = {MODE_X, BAR_Y, MODE_W, BTN_H, 10, "From the satellite", g_view.mode == globe::ViewMode::Satellite};
    g_buttons[2] = {MODE_X + MODE_W + BTN_GAP, BAR_Y, MODE_W, BTN_H, 10, "From outside",
                    g_view.mode == globe::ViewMode::Chase};
    for (int i = 0; i < 3; ++i)
        g_buttons[3 + i] = {SPEED_X + i * (SPEED_W + BTN_GAP), BAR_Y, SPEED_W, BTN_H, 10, kSpeedNames[i], g_speed == i};
}

void drawButton(const Button &b) {
    auto &c = *g_c;
    c.fillRoundRect(b.x, b.y, b.w, b.h, b.r, b.on ? theme::KNOB : theme::BTN);
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString(b.label, b.x + b.w / 2, b.y + b.h / 2);
}

// The buttons as the page's covers, before the frame's bands: a button's key is its place in the
// list and its state (its label and colours follow from them). False - drawn as before, marked and
// painted whole - without a page memory, or if a label didn't lie within its button.
bool coverButtons() {
    if (!g_frame.memory) return false;
    auto &c = *g_c;
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    globe::Cover covers[BUTTONS];
    bool fit = true;
    for (int i = 0; i < BUTTONS; ++i) {
        const Button &b = g_buttons[i];
        covers[i] = {b.x, b.y, b.w, b.h, b.r, (uint16_t)(1 + 2 * i + (b.on ? 1 : 0))};
        // drawString's box with MC_DATUM: its width and height, centred as it centres them.
        const int tw = c.textWidth(b.label), th = c.fontHeight();
        fit = fit && globe::coverHolds(covers[i], b.x + b.w / 2 - (tw >> 1), b.y + b.h / 2 - (th >> 1), tw, th);
    }
    return globe::setCovers(*g_frame.memory, g_frame, covers, fit ? BUTTONS : 0) && fit;
}

// After the words: each button whole, or (covers) only the screen columns the page needs again.
void drawButtons() {
    auto &c = *g_c;
    for (int i = 0; i < BUTTONS; ++i) {
        const Button &b = g_buttons[i];
        if (!g_covered) {
            drawn(b.x, b.y, b.w, b.h);
            drawButton(b);
            continue;
        }
        int next = 0, x, y, w, h;
        while (globe::coverToPaint(*g_frame.memory, g_frame, i, next, x, y, w, h)) {
            c.setClipRect(x, y, w, h);
            drawButton(b);
        }
        c.clearClipRect();
        globe::coverPainted(*g_frame.memory, g_frame, i);
    }
}

// A marker's place on the screen (the frame's may be turned).
globe::Marker onScreen(const globe::Marker &m) {
    globe::Marker s = m;
    globe::frameToScreen(g_frame, m.x, m.y, s.x, s.y);
    return s;
}

void label(const globe::Marker &m, const String &text, uint16_t colour) {
    if (!m.visible) return;
    auto &c = *g_c;
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(ML_DATUM);
    c.setTextColor(colour);
    ::text(text.c_str(), (int)m.x + 14, (int)m.y);
}

// The hidden page as a turned frame, and the sprite over it; false outside page mode or for a
// layout the frame can't take.
bool pageFrame(M5Canvas *&canvas) {
    if (!g_paged) return false;
    uint16_t *page = screen::pageBack();
    if (!page) return false;
    uint16_t *base;
    int xs, ys;
    screen::pageLayout(page, base, xs, ys);
    // Screen (x, y) at page + (W-1-x) 720 + y is turn 1; at page + x 720 + (H-1-y), turn 3.
    const int turn = xs == -H && ys == 1 ? 1 : xs == H && ys == -1 ? 3 : 0;
    canvas = turn ? screen::pageCanvas(page) : nullptr;
    if (!canvas) return false;
    g_frame = {page, H, W, H, false, turn};
    g_frame.memory = memoryFor(page);
    return true;
}

void drawFrame(bool quick) {
    if (!g_sat) return;
    const uint32_t t0 = micros();
    globe::buildScene(*g_sat, g_home, g_simJd, *g_scene);
    const int cur = g_shown == 0 ? 1 : 0;  // the buffer not on its way to the panel
    M5Canvas *pc = nullptr;
    const bool paged = pageFrame(pc);
    if (paged) {
        g_c = pc;
    } else {
        if (!g_canvases[cur]) return;  // no page mode and no frames of our own (globeEnter() said)
        g_c = g_canvases[cur];
        g_frame = {g_bufs[cur], W, H, W, true};
    }
    takeClouds();
    auto &c = *g_c;
    g_frameStyle = quick ? &g_dragStyle : &g_style;
    if (g_frame.memory) globe::prepareMemory(*g_frame.memory, g_frame, g_frameStyle);
    globe::prepareEarth(*g_scene, g_view, g_frame, g_frameStyle);  // what both cores' bands share
    layButtons();
    g_covered = coverButtons();
    // Both cores take the bands in turn, Earth and overlay; core 1 makes the overlay's list first
    // (core 0's first bands have theirs drawn once it is there).
    // Settings read before core 0 is let go: nothing between g_go and g_listReady may wait on a lock
    // (see drawBands()).
    const bool namesOn = AppState::namesOn() && g_names;
    g_nextBand.store(0);
    g_listReady.store(false);
    g_withList = true;
    xSemaphoreGive(g_go);
    const uint32_t t1 = micros();
    globe::RenderInfo info;
    const bool listed = globe::buildOverlay(*g_scene, g_view, g_frame, *g_list, &info, g_frameStyle, BAND);
    const uint32_t listUs = micros() - t1;

    // The words and buttons over it: worked out first, for the country names to keep clear of them.
    const globe::Marker home = onScreen(info.home), sub = onScreen(info.subPoint), sat = onScreen(info.satellite);
    const String below = "Below " + String(g_sat->name().c_str());
    const bool subLabel = sub.visible && sub.y < BAR_Y - 20;
    float lat, lon;
    globe::toLatLon(globe::normalize(g_scene->sat), lat, lon);
    const float heightKm = (globe::length(g_scene->sat) - 1.0f) * globe::kEarthRadiusKm;  // the scene is in Earth radii
    char t[96];
    snprintf(t, sizeof t, "%.0f km up, over %.1f %c %.1f %c", heightKm, fabsf(lat), lat >= 0 ? 'N' : 'S', fabsf(lon),
             lon >= 0 ? 'E' : 'W');
    char st[48] = "";
    if (g_speed > 0) {
        const time_t sim = (time_t)llround(astro::unixFromJd(g_simJd));
        struct tm tm;
        gmtime_r(&sim, &tm);
        strftime(st, sizeof st, "simulated %H:%M:%S UTC", &tm);
    }
    // The clouds' frame and source (their attribution), when they are drawn.
    char ct[48] = "";
    bool ctAmber = false;
    if (info.clouds && g_cloudMap) cloudLabel(g_cloudMap, ct, sizeof ct, ctAmber);
    const int ctY = g_speed > 0 ? 98 : 74;

    // The country names (Settings' switch), under the words: placed clear of the buttons, the words
    // and the markers, here on core 1 before the list is released, then drawn into each band after its
    // overlay by whichever core draws it (globe::drawNames, the page's memory told) while the band is
    // in the cache. With no list (a view pulled far back), into the whole frame after its overlay.
    uint32_t namesUs = 0;
    g_namesShown = 0;
    g_bandNames = false;
    if (namesOn) {
        const uint32_t tn = micros();
        globe::NameRect keep[BUTTONS + 8];
        int nk = 0;
        for (int i = 0; i < BUTTONS; ++i) keep[nk++] = {g_buttons[i].x, g_buttons[i].y, g_buttons[i].w, g_buttons[i].h};
        c.setFont(&fonts::Font0);
        c.setTextSize(3);
        keep[nk++] = {20, 16, c.textWidth(g_sat->name().c_str()), c.fontHeight()};
        c.setTextSize(2);
        const int lineH = c.fontHeight();
        keep[nk++] = {20, 50, c.textWidth(t), lineH};
        if (st[0]) keep[nk++] = {20, 74, c.textWidth(st), lineH};
        if (ct[0]) keep[nk++] = {20, ctY, c.textWidth(ct), lineH};
        // The markers with their labels ("Home", "Below ..." 14 px to the right), and the satellite:
        // its model in the view from outside reaches 5.7 of its sizes, 0.025 of its distance, from
        // its middle (globe.cpp's drawSatelliteModel): 0.15 rad of the lens.
        if (home.visible) keep[nk++] = {(int)home.x - 10, (int)home.y - 10, 24 + c.textWidth("Home"), 20};
        if (sub.visible)
            keep[nk++] = {(int)sub.x - 8, (int)sub.y - 8, subLabel ? 22 + c.textWidth(below) : 16, 16};
        if (sat.visible) {
            const int r = g_view.mode == globe::ViewMode::Chase ? (int)ceilf(0.15f * info.focalPx) : 16;
            keep[nk++] = {(int)sat.x - r, (int)sat.y - r, 2 * r, 2 * r};
        }
        globe::placeNames(*g_scene, g_view, W, H, keep, nk, *g_names);
        g_namesShown = g_names->count;
        g_bandNames = listed && g_names->count > 0;
        namesUs = micros() - tn;
    }

    g_listReady.store(true, std::memory_order_release);
    drawBands(g_scratch1);
    const uint32_t ownUs = micros() - t1;
    xSemaphoreTake(g_done, portMAX_DELAY);
    const uint32_t earthUs = micros() - t1;
    const uint32_t t2 = micros();
    // A list too short for the frame (a view pulled far back): its overlay drawn whole after it.
    if (!listed) globe::renderOverlay(*g_scene, g_view, g_frame, &info, g_frameStyle);
    if (!listed && namesOn) globe::drawNames(*g_names, g_frame, glcd::font);
    const uint32_t overlayUs = micros() - t2;
    g_level = info.earthLevel;

    label(home, "Home", theme::WHITE);
    if (subLabel) label(sub, below, theme::AMBER);
    c.setFont(&fonts::Font0);
    c.setTextSize(3);
    c.setTextDatum(TL_DATUM);
    c.setTextColor(theme::WHITE);
    text(g_sat->name().c_str(), 20, 16);
    c.setTextSize(2);
    c.setTextColor(theme::GREY);
    text(t, 20, 50);
    if (st[0]) {
        c.setTextColor(theme::AMBER);
        text(st, 20, 74);
    }
    if (ct[0]) {
        c.setTextColor(ctAmber ? theme::AMBER : theme::GREY);
        text(ct, 20, ctY);
    }
    drawButtons();
    // An alert's banner (screen::setOverlay; src/app/Alerts.cpp), over the frame and told to the
    // page's memory, so the space under it is drawn again once it has gone.
    {
        int ox, oy, ow, oh;
        if (screen::paintOverlay(c, ox, oy, ow, oh)) drawn(ox, oy, ow, oh);
    }
    // The previous frame's push done, this one's started; the next is drawn while it goes.
    const uint32_t t3 = micros();
    if (paged) {
        screen::pageFlip();  // the page's cache written back; shown from the next vsync
    } else {
        if (g_pushing) screen::pushBandWait();
        g_pushing = screen::pushBandStart(g_bufs[cur], 0, 0, W, H);
        g_shown = cur;
    }
    const uint32_t flushUs = micros() - t3;  // the flip's write-back, or the wait for the last push
    g_sumOverlayUs += overlayUs;
    g_sumNamesUs += namesUs;
    g_sumListUs += listUs;
    g_sumFlushUs += flushUs;
    g_sumSceneUs += t1 - t0;

    const uint32_t us = micros() - t0;
    g_frames++;
    g_sumUs += us;
    g_sumEarthUs += earthUs;
    if (us > g_worstUs) g_worstUs = us;
    if (g_frames % 30 == 0) {
        // Earth: both cores' bands, the Earth and its lines, stars and markers in each, and the
        // overlay's list made first on this core (list); lines after: the whole overlay drawn
        // after them, only when the list was too short.
        Serial.printf("[globe] %s%s %s, Earth from %s (level %d), %s: %u frames, average %u us: scene %u, Earth and "
                      "lines %u (list %u; here %u, core 0 %u), lines after %u, words and push %u (waiting for the last "
                      "push %u; country names %u, %d shown); worst %u us\n",
                      paged ? "paged " : "", g_view.mode == globe::ViewMode::Satellite ? "satellite" : "chase",
                      quick ? "quick" : "full", earthFrom(),
                      g_level, cloudsWhat(),
                      (unsigned)g_frames, (unsigned)(g_sumUs / 30), (unsigned)(g_sumSceneUs / 30), (unsigned)(g_sumEarthUs / 30),
                      (unsigned)(g_sumListUs / 30), (unsigned)ownUs, (unsigned)g_workerUs, (unsigned)(g_sumOverlayUs / 30),
                      (unsigned)((g_sumUs - g_sumSceneUs - g_sumEarthUs - g_sumOverlayUs) / 30), (unsigned)(g_sumFlushUs / 30),
                      (unsigned)(g_sumNamesUs / 30), g_namesShown, (unsigned)g_worstUs);
        g_sumUs = g_sumEarthUs = g_worstUs = g_sumOverlayUs = g_sumFlushUs = g_sumSceneUs = g_sumListUs = 0;
        g_sumNamesUs = 0;
    }
    g_lastDrawMs = millis();
}

// A tap on the bottom bar: the view or the speed.
bool tapBar(int x, int y) {
    if (y < BAR_Y || y > BAR_Y + BTN_H) return false;
    if (x >= MODE_X && x < MODE_X + MODE_W) {
        g_view = {};
        g_view.mode = globe::ViewMode::Satellite;
        g_names->forget();
        return true;
    }
    if (x >= MODE_X + MODE_W + BTN_GAP && x < MODE_X + 2 * MODE_W + BTN_GAP) {
        g_view = {};
        g_view.mode = globe::ViewMode::Chase;
        g_names->forget();
        return true;
    }
    for (int i = 0; i < 3; ++i) {
        const int bx = SPEED_X + i * (SPEED_W + BTN_GAP);
        if (x >= bx && x < bx + SPEED_W) {
            g_speed = i;
            if (i == 0) g_simJd = astro::jdFromUnix((double)time(nullptr));  // back to now
            return true;
        }
    }
    return false;
}

}  // namespace

bool globeEnter(uint32_t norad) {
    g_sat = catalogue::satellite(norad);
    if (!g_sat || !setUp()) return false;
    const Location loc = AppState::location();
    g_home = {loc.lat, loc.lon, loc.altM};
    g_view = {};
    g_speed = 0;
    g_simJd = astro::jdFromUnix((double)time(nullptr));
    g_lastTickMs = millis();
    g_names->forget();
    // The Earth texture: copied into the PSRAM on the first visit (timed: the log says), then read
    // from wherever earthdata::source() says (##X).
    earthdata::makeCopy();
    applyEarth();
    g_dragStyle = g_style;
    g_dragStyle.blend = false;  // flat 4x4 blocks while a finger moves (globe.h)
    g_frames = g_sumUs = g_sumEarthUs = g_worstUs = 0;
    g_sumOverlayUs = g_sumFlushUs = g_sumSceneUs = g_sumListUs = g_sumNamesUs = 0;  // all of them: a part left from the last visit made the first "words and push" wrap round
    g_down = false;
    forgetPages();
    g_paged = screen::pagesBegin();
    g_pageWritesSeen = screen::pageWrites();
    if (!g_paged && !allocFrames()) {  // no pages: frames of our own, or nothing to draw into
        Serial.println("[globe] no page mode and no room for two frames in the PSRAM");
        freeFrames();
        g_sat.reset();
        return false;
    }
    if (g_paged) screen::setLiveRect(0, 0, W, H);  // screenshots from the page shown
    drawFrame(false);
    return true;
}

GlobeAction globeLoop() {
    const uint32_t now = millis();
    // Time: live follows the clock; 10x and 60x run from where they are.
    const double dtDays = (now - g_lastTickMs) / 86400000.0;
    g_lastTickMs = now;
    if (g_speed == 0) g_simJd = astro::jdFromUnix((double)time(nullptr));
    else g_simJd += dtDays * kSpeeds[g_speed];

    const int n = M5.Touch.getCount();
    bool quick = false;
    if (n >= 2) {
        // Pinch: the change in the fingers' distance zooms.
        const auto a = M5.Touch.getDetail(0), b = M5.Touch.getDetail(1);
        const float d = sqrtf((float)(a.x - b.x) * (a.x - b.x) + (float)(a.y - b.y) * (a.y - b.y));
        if (g_pinchDist > 0 && d > 0) {
            globe::zoomByPinch(g_view, d / g_pinchDist);
            g_redraw = true;
            quick = true;
        }
        g_pinchDist = d;
        g_down = true;
        g_moved = true;
    } else if (n == 1) {
        g_pinchDist = 0;
        const auto t = M5.Touch.getDetail(0);
        if (!g_down) {
            g_down = true;
            g_moved = false;
            g_startX = g_lastX = t.x;
            g_startY = g_lastY = t.y;
        } else if (t.x != g_lastX || t.y != g_lastY) {
            if (abs(t.x - g_startX) > 12 || abs(t.y - g_startY) > 12) g_moved = true;
            if (g_moved) {
                globe::panByDrag(g_view, globe::makeCamera(*g_scene, g_view, W, H), (float)(t.x - g_lastX), (float)(t.y - g_lastY));
                g_redraw = true;
                quick = true;
            }
            g_lastX = t.x;
            g_lastY = t.y;
        }
    } else if (g_down) {
        // Lifted: a tap if it hardly moved; either way, full quality again.
        g_down = false;
        g_pinchDist = 0;
        if (!g_moved) {
            if (ui::hitBack(g_lastX, g_lastY)) return GlobeAction::BACK;
            tapBar(g_lastX, g_lastY);
        }
        g_redraw = true;
    }

    // Live: once a second; sped up: as fast as it draws.
    // Also at once when something else wrote into the pages (the Tab5 turned over: the canvas
    // was flushed into every page, the one shown too).
    if (g_redraw || g_speed > 0 || now - g_lastDrawMs >= 1000 || screen::pageWrites() != g_pageWritesSeen) {
        g_redraw = false;
        drawFrame(quick);
    }
    return GlobeAction::NONE;
}

void globeLeave() {
    if (g_pushing) screen::pushBandWait();
    g_pushing = false;
    if (g_paged) {
        screen::setLiveRect(0, 0, 0, 0);
        screen::pagesEnd();
        g_paged = false;
    }
    freeFrames();
    g_sat.reset();
    // The other screens draw the whole canvas again (screen::clear) as they open.
}

void globePieCheck() {
    if (!g_sat) return;
    if (g_pushing) {
        screen::pushBandWait();
        g_pushing = false;
    }
    // Two landscape frames for the two drawings: ours if we have them, else taken for the check.
    const bool borrowed = !g_bufs[0];
    if (!allocFrames()) {
        Serial.println("[globe] PIE check: no room for two frames in the PSRAM");
        if (borrowed) freeFrames();
        return;
    }
    takeClouds();  // the clouds as the frames draw them (##L, Settings)
    g_bandNames = false;  // the kernels compared, without the country names
    globe::buildScene(*g_sat, g_home, g_simJd, *g_scene);
    // Both layouts the screen draws: the canvas's (landscape, M5Canvas's byte order) and a
    // page's (portrait, turned, native: the block rows' kernel). The whole frame, Earth and
    // overlay, as drawFrame() draws it, without a page memory.
    struct Layout {
        const char *name;
        int w, h, turn;
        bool swap;
    };
    const Layout layouts[2] = {{"canvas", W, H, 0, true}, {"page", H, W, 1, false}};
    for (const Layout &L : layouts) {
        uint32_t us[2];
        for (int k = 0; k < 2; ++k) {
            globe::kernels::usePie = k == 0;
            g_frame = {g_bufs[k], L.w, L.h, L.w, L.swap, L.turn};
            g_frameStyle = &g_style;
            globe::prepareEarth(*g_scene, g_view, g_frame, g_frameStyle);
            const uint32_t t0 = micros();
            g_nextBand.store(0);
            g_listReady.store(false);
            g_withList = true;
            xSemaphoreGive(g_go);
            globe::RenderInfo info;
            const bool listed = globe::buildOverlay(*g_scene, g_view, g_frame, *g_list, &info, g_frameStyle, BAND);
            g_listReady.store(true, std::memory_order_release);
            drawBands(g_scratch1);
            xSemaphoreTake(g_done, portMAX_DELAY);
            if (!listed) globe::renderOverlay(*g_scene, g_view, g_frame, &info, g_frameStyle);
            us[k] = micros() - t0;
        }
        globe::kernels::usePie = true;
        uint32_t differ = 0;
        for (size_t i = 0; i < (size_t)W * H; ++i) differ += g_bufs[0][i] != g_bufs[1][i];
        Serial.printf("[globe] PIE check (%s, %s, Earth from %s, level %d, %s): %u of %u pixels differ; Earth and "
                      "lines %u us with PIE, %u us in C\n",
                      g_view.mode == globe::ViewMode::Satellite ? "satellite" : "chase", L.name,
                      earthFrom(), g_level, cloudsWhat(), (unsigned)differ,
                      (unsigned)(W * H), (unsigned)us[0], (unsigned)us[1]);
    }
    if (borrowed) freeFrames();  // back to the PSRAM: page mode needs none
    g_shown = -1;
    g_redraw = true;
}

void globeCopyToCanvas() {
    if (g_paged) return;  // the screenshot is read from the page shown (setLiveRect)
    if (!g_bufs[0]) return;
    if (g_shown < 0 || !g_bufs[g_shown]) return;
    if (g_pushing) {
        screen::pushBandWait();
        g_pushing = false;
    }
    memcpy(screen::canvas().getBuffer(), g_bufs[g_shown], FRAME_BYTES);
}

void globeSet(int mode, int speed) {
    g_view = {};
    g_view.mode = mode == 1 ? globe::ViewMode::Chase : globe::ViewMode::Satellite;
    g_speed = speed;
    g_redraw = true;
}

void globeEarthSource() {
    using earthdata::Source;
    if (!earthdata::bytes()) {
        Serial.printf("[earth] no texture to choose a source for: %s\n", earthdata::problem());
        return;
    }
    // The PSRAM copy, the flash in place, none (the flat colours), round again.
    const Source next = earthdata::source() == Source::Psram ? Source::Flash
                        : earthdata::source() == Source::Flash ? Source::None
                                                                : Source::Psram;
    if (next == Source::Psram) earthdata::makeCopy();
    earthdata::setSource(next);
    applyEarth();
    g_frames = g_sumUs = g_sumEarthUs = g_worstUs = 0;
    g_sumOverlayUs = g_sumFlushUs = g_sumSceneUs = g_sumListUs = g_sumNamesUs = 0;
    g_redraw = true;
    Serial.printf("[earth] the globe reads the Earth texture from %s%s\n", earthFrom(),
                  next == Source::Psram && !earthdata::copy() ? " (no PSRAM copy could be made)" : "");
}

void globeEarthSwitches() {
    // Everything; no glint; no glint or lights; the colour alone; round again.
    static int step = 0;
    step = (step + 1) % 4;
    g_style.earthGlint = step == 0;
    g_style.earthLights = step <= 1;
    g_style.earthRelief = step <= 2;
    g_dragStyle.earthGlint = g_style.earthGlint;
    g_dragStyle.earthLights = g_style.earthLights;
    g_dragStyle.earthRelief = g_style.earthRelief;
    g_frames = g_sumUs = g_sumEarthUs = g_worstUs = 0;
    g_sumOverlayUs = g_sumFlushUs = g_sumSceneUs = g_sumListUs = g_sumNamesUs = 0;
    g_redraw = true;
    Serial.printf("[earth] the texture's switches: relief %s, lights %s, glint %s\n", g_style.earthRelief ? "on" : "off",
                  g_style.earthLights ? "on" : "off", g_style.earthGlint ? "on" : "off");
}

void globeClouds() {
    // On, on with their shadows, off, round again.
    g_clouds = g_clouds == Clouds::On ? Clouds::Shadows : g_clouds == Clouds::Shadows ? Clouds::Off : Clouds::On;
    takeClouds();
    g_frames = g_sumUs = g_sumEarthUs = g_worstUs = 0;
    g_sumOverlayUs = g_sumFlushUs = g_sumSceneUs = g_sumListUs = g_sumNamesUs = 0;
    g_redraw = true;
    char ct[48] = "";
    bool amber = false;
    if (g_cloudMap) cloudLabel(g_cloudMap, ct, sizeof ct, amber);
    Serial.printf("[clouds] the globe draws %s%s%s (opacity x%.2f)\n", cloudsWhat(), g_cloudMap ? ": " : "", ct,
                  (double)g_cloudFade);
}
