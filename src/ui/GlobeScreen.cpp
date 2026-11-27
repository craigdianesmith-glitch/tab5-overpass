#include "ui/GlobeScreen.h"

#include <M5Unified.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <memory>

#include "app/AppState.h"
#include "data/Catalogue.h"
#include "globe.h"
#include "globe_kernels.h"
#include "globe_scene.h"
#include "satellite.h"
#include "screen.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

namespace {

constexpr int W = 1280, H = 720;
// The Earth is shaded in bands of rows, alternate bands on each core, so each gets a fair
// share whatever part of the screen the Earth fills (a top/bottom split left core 0 with
// 94 ms and core 1 with 27 in the view from outside). A multiple of 12, as globe.h asks.
constexpr int BAND = 48;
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
uint32_t g_sumOverlayUs = 0, g_sumFlushUs = 0, g_sumSceneUs = 0;

// Two frames of the globe's own, in PSRAM: while one goes to the panel (the PPA, rotated, on
// its own: screen::pushBandStart), both cores draw the next into the other, so the push
// (42 ms for the whole screen) no longer adds to the frame. Words and buttons go on through a
// canvas over each.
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

void worker(void *) {
    for (;;) {
        xSemaphoreTake(g_go, portMAX_DELAY);
        const uint32_t t0 = micros();
        for (int b = 1; b * BAND < g_frame.height; b += 2)
            globe::renderEarth(*g_scene, g_view, g_frame, b * BAND, std::min((b + 1) * BAND, g_frame.height), g_frameStyle,
                               g_scratch0);
        g_workerUs = micros() - t0;
        xSemaphoreGive(g_done);
    }
}

bool setUp() {
    if (!g_scene) g_scene = (globe::Scene *)heap_caps_calloc(1, sizeof(globe::Scene), MALLOC_CAP_SPIRAM);
    if (!g_scratch0) g_scratch0 = (globe::EarthScratch *)heap_caps_malloc(sizeof(globe::EarthScratch), MALLOC_CAP_INTERNAL);
    if (!g_scratch1) g_scratch1 = (globe::EarthScratch *)heap_caps_malloc(sizeof(globe::EarthScratch), MALLOC_CAP_INTERNAL);
    if (!g_go) g_go = xSemaphoreCreateBinary();
    if (!g_done) g_done = xSemaphoreCreateBinary();
    if (!g_worker) xTaskCreatePinnedToCore(worker, "globe", 8192, nullptr, 2, &g_worker, 0);
    for (int i = 0; i < 2; ++i) {
        if (!g_bufs[i]) g_bufs[i] = (uint16_t *)heap_caps_aligned_alloc(64, FRAME_BYTES, MALLOC_CAP_SPIRAM);
        if (g_bufs[i] && !g_canvases[i]) {
            g_canvases[i] = new M5Canvas();
            g_canvases[i]->setColorDepth(16);
            g_canvases[i]->setBuffer(g_bufs[i], W, H, 16);
        }
    }
    g_shown = -1;
    g_pushing = false;
    return g_scene && g_scratch0 && g_scratch1 && g_go && g_done && g_worker && g_bufs[0] && g_bufs[1];
}

bool button(int x, int y, int w, int h, const char *label, bool on) {
    auto &c = *g_c;
    c.fillRoundRect(x, y, w, h, 10, on ? theme::KNOB : theme::BTN);
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString(label, x + w / 2, y + h / 2);
    return true;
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
    c.drawString(text, (int)m.x + 14, (int)m.y);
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
        g_c = g_canvases[cur];
        g_frame = {g_bufs[cur], W, H, W, true};
    }
    auto &c = *g_c;
    g_frameStyle = quick ? &g_dragStyle : &g_style;
    // The lower half on core 0, the upper half here, then the lines and markers.
    xSemaphoreGive(g_go);
    const uint32_t t1 = micros();
    for (int b = 0; b * BAND < g_frame.height; b += 2)
        globe::renderEarth(*g_scene, g_view, g_frame, b * BAND, std::min((b + 1) * BAND, g_frame.height), g_frameStyle,
                           g_scratch1);
    const uint32_t ownUs = micros() - t1;
    xSemaphoreTake(g_done, portMAX_DELAY);
    const uint32_t earthUs = micros() - t1;
    const uint32_t t2 = micros();
    globe::RenderInfo info;
    globe::renderOverlay(*g_scene, g_view, g_frame, &info, g_frameStyle);
    const uint32_t overlayUs = micros() - t2;

    // The words and buttons over it.
    const globe::Marker home = onScreen(info.home), sub = onScreen(info.subPoint);
    label(home, "Home", theme::WHITE);
    if (sub.y < BAR_Y - 20) label(sub, "Below " + String(g_sat->name().c_str()), theme::AMBER);
    c.setFont(&fonts::Font0);
    c.setTextSize(3);
    c.setTextDatum(TL_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString(g_sat->name().c_str(), 20, 16);
    float lat, lon;
    globe::toLatLon(globe::normalize(g_scene->sat), lat, lon);
    const float heightKm = (globe::length(g_scene->sat) - 1.0f) * globe::kEarthRadiusKm;  // the scene is in Earth radii
    char t[96];
    snprintf(t, sizeof t, "%.0f km up, over %.1f %c %.1f %c", heightKm, fabsf(lat), lat >= 0 ? 'N' : 'S', fabsf(lon),
             lon >= 0 ? 'E' : 'W');
    c.setTextSize(2);
    c.setTextColor(theme::GREY);
    c.drawString(t, 20, 50);
    if (g_speed > 0) {
        const time_t sim = (time_t)llround(astro::unixFromJd(g_simJd));
        struct tm tm;
        gmtime_r(&sim, &tm);
        char st[48];
        strftime(st, sizeof st, "simulated %H:%M:%S UTC", &tm);
        c.setTextColor(theme::AMBER);
        c.drawString(st, 20, 74);
    }
    // Back, as ui::drawBackButton() draws it on the screen's canvas.
    c.fillRoundRect(ui::BACK_X, ui::BACK_Y, ui::BACK_W, ui::BACK_H, 8, theme::BTN);
    c.setTextSize(2);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString("Back", ui::BACK_X + ui::BACK_W / 2, ui::BACK_Y + ui::BACK_H / 2);
    button(MODE_X, BAR_Y, MODE_W, BTN_H, "From the satellite", g_view.mode == globe::ViewMode::Satellite);
    button(MODE_X + MODE_W + BTN_GAP, BAR_Y, MODE_W, BTN_H, "From outside", g_view.mode == globe::ViewMode::Chase);
    for (int i = 0; i < 3; ++i)
        button(SPEED_X + i * (SPEED_W + BTN_GAP), BAR_Y, SPEED_W, BTN_H, kSpeedNames[i], g_speed == i);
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
    g_sumFlushUs += flushUs;
    g_sumSceneUs += t1 - t0;

    const uint32_t us = micros() - t0;
    g_frames++;
    g_sumUs += us;
    g_sumEarthUs += earthUs;
    if (us > g_worstUs) g_worstUs = us;
    if (g_frames % 30 == 0) {
        Serial.printf("[globe] %s%s %s: %u frames, average %u us: scene %u, Earth %u (here %u, core 0 %u), lines %u, "
                      "words and push %u (waiting for the last push %u); worst %u us\n",
                      paged ? "paged " : "", g_view.mode == globe::ViewMode::Satellite ? "satellite" : "chase",
                      quick ? "quick" : "full",
                      (unsigned)g_frames, (unsigned)(g_sumUs / 30), (unsigned)(g_sumSceneUs / 30), (unsigned)(g_sumEarthUs / 30),
                      (unsigned)ownUs, (unsigned)g_workerUs, (unsigned)(g_sumOverlayUs / 30),
                      (unsigned)((g_sumUs - g_sumSceneUs - g_sumEarthUs - g_sumOverlayUs) / 30), (unsigned)(g_sumFlushUs / 30),
                      (unsigned)g_worstUs);
        g_sumUs = g_sumEarthUs = g_worstUs = g_sumOverlayUs = g_sumFlushUs = g_sumSceneUs = 0;
    }
    g_lastDrawMs = millis();
}

// A tap on the bottom bar: the view or the speed.
bool tapBar(int x, int y) {
    if (y < BAR_Y || y > BAR_Y + BTN_H) return false;
    if (x >= MODE_X && x < MODE_X + MODE_W) {
        g_view = {};
        g_view.mode = globe::ViewMode::Satellite;
        return true;
    }
    if (x >= MODE_X + MODE_W + BTN_GAP && x < MODE_X + 2 * MODE_W + BTN_GAP) {
        g_view = {};
        g_view.mode = globe::ViewMode::Chase;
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
    g_dragStyle = g_style;
    g_dragStyle.blend = false;  // flat 4x4 blocks while a finger moves (globe.h)
    g_frames = g_sumUs = g_sumEarthUs = g_worstUs = 0;
    g_down = false;
    g_paged = screen::pagesBegin();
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
    if (g_redraw || g_speed > 0 || now - g_lastDrawMs >= 1000) {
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
    g_sat.reset();
    // The other screens draw the whole canvas again (screen::clear) as they open.
}

void globePieCheck() {
    if (!g_sat || !g_bufs[0] || !g_bufs[1]) return;
    if (g_pushing) {
        screen::pushBandWait();
        g_pushing = false;
    }
    globe::buildScene(*g_sat, g_home, g_simJd, *g_scene);
    uint32_t us[2];
    for (int k = 0; k < 2; ++k) {
        globe::kernels::usePie = k == 0;
        g_frame = {g_bufs[k], W, H, W, true};
        g_frameStyle = &g_style;
        const uint32_t t0 = micros();
        xSemaphoreGive(g_go);
        for (int b = 0; b * BAND < H; b += 2)
            globe::renderEarth(*g_scene, g_view, g_frame, b * BAND, (b + 1) * BAND, g_frameStyle, g_scratch1);
        xSemaphoreTake(g_done, portMAX_DELAY);
        us[k] = micros() - t0;
    }
    globe::kernels::usePie = true;
    uint32_t differ = 0;
    for (size_t i = 0; i < (size_t)W * H; ++i) differ += g_bufs[0][i] != g_bufs[1][i];
    Serial.printf("[globe] PIE check (%s): %u of %u pixels differ; Earth %u us with PIE, %u us in C\n",
                  g_view.mode == globe::ViewMode::Satellite ? "satellite" : "chase", (unsigned)differ, (unsigned)(W * H),
                  (unsigned)us[0], (unsigned)us[1]);
    g_shown = -1;
    g_redraw = true;
}

void globeCopyToCanvas() {
    if (g_paged) return;  // the screenshot is read from the page shown (setLiveRect)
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
