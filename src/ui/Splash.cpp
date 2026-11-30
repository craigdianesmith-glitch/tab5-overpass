#include "ui/Splash.h"

#include <M5Unified.h>
#include <esp_heap_caps.h>

#include <math.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <new>

#include "app/Alerts.h"
#include "data/EarthData.h"
#include "globe.h"
#include "overpass_config.h"
#include "screen.h"
#include "ui/Theme.h"

namespace {

constexpr int W = 1280, H = 720;

constexpr uint16_t SKY = theme::rgb(0x0E, 0x12, 0x1A);
constexpr uint16_t EARTH = theme::rgb(0x0C, 0x22, 0x3E);
constexpr uint16_t RIM = theme::rgb(0x3A, 0x6E, 0xA8);
constexpr uint16_t HALO = theme::rgb(0x17, 0x2E, 0x4A);
constexpr uint16_t ORBIT = theme::rgb(0x3A, 0x48, 0x5E);
constexpr uint16_t TRAIL = theme::rgb(0x6A, 0x82, 0xA4);
constexpr uint16_t BODY = theme::rgb(0xD8, 0xDE, 0xE6);
constexpr uint16_t BODY_SHADE = theme::rgb(0x9A, 0xA4, 0xB0);
constexpr uint16_t PANEL = theme::rgb(0x2E, 0x5C, 0x96);
constexpr uint16_t PANEL_EDGE = theme::rgb(0x7F, 0xA6, 0xD6);
constexpr uint8_t TITLE_R = 0xE8, TITLE_G = 0xEE, TITLE_B = 0xF5;
constexpr uint8_t SKY_R = 0x0E, SKY_G = 0x12, SKY_B = 0x1A;

// The Earth: a circle far below the screen, so only a shallow arc shows -
// 590 px down at the middle, 685 at the edges.
constexpr int EARTH_CX = W / 2, EARTH_R = 2200, EARTH_CY = 590 + EARTH_R;

// The orbit: a tilted ellipse whose upper part rises off the Earth's limb on
// the left, arches over the sky and sets into it on the right.
// It rises at x 54 and sets at 1238, both on the screen, its top at y 328.
constexpr float ORBIT_CX = 640, ORBIT_CY = 720, ORBIT_A = 600, ORBIT_B = 390;
constexpr float ORBIT_TILT = -0.08f;  // radians: its top a little right of centre

constexpr int TITLE_Y = 170;                   // the title's middle
constexpr int TITLE_BOX_X = 240, TITLE_BOX_W = 800, TITLE_BOX_Y = 120, TITLE_BOX_H = 100;
constexpr int STATUS_X = 140, STATUS_W = 1000, STATUS_Y = 250, STATUS_H = 24;  // the status line's box
constexpr uint32_t TITLE_FADE_MS = 1200;
// The satellite's box, centred on its position: the ISS model (globe::drawModelAt) about 84 px
// across at any heading (until 30 Nov a flat 46 x 16 sprite).
constexpr int SAT_W = 104, SAT_H = 104;
constexpr float SAT_SPAN = 84.0f, SAT_TILT = 50.0f;

// The background as drawn, kept to wipe the satellite and the title back to:
// a second canvas over a PSRAM buffer, the orbit's trail drawn into it too.
uint16_t *g_backBuf = nullptr;
M5Canvas *g_back = nullptr;
bool g_shown = false;  // the splash's last frame is on the screen, for splashStatus()

// With the Earth texture: the Earth drawn by the globe (from outside, low over West Africa in the
// morning, the horizon near the foot of the screen), and each column's top of the Earth and its
// glow found in the picture (g_limb). Without it, the flat circle below.
int16_t *g_limb = nullptr;

float limbY(float x) {
    if (g_limb) {
        const int xi = x < 0 ? 0 : x > W - 1 ? W - 1 : (int)x;
        return g_limb[xi];
    }
    float dx = x - EARTH_CX;
    return EARTH_CY - sqrtf((float)EARTH_R * EARTH_R - dx * dx);
}

void orbitPoint(float t, float &x, float &y) {
    float ex = ORBIT_A * cosf(t), ey = ORBIT_B * sinf(t);
    float c = cosf(ORBIT_TILT), s = sinf(ORBIT_TILT);
    x = ORBIT_CX + ex * c - ey * s;
    y = ORBIT_CY + ex * s + ey * c;
}

bool aboveLimb(float x, float y) { return x >= 0 && x < W && y < limbY(x) - 3; }

// The parameter range of the orbit above the Earth: where the satellite rises
// and where it sets. The upper half of the ellipse is t in (pi, 2 pi).
float g_tRise = (float)M_PI, g_tSet = 2 * (float)M_PI;

void findVisibleArc() {
    constexpr int STEPS = 2000;
    float lo = 0.7f * (float)M_PI, hi = 2.3f * (float)M_PI;
    bool found = false;
    for (int i = 0; i <= STEPS; i++) {
        float t = lo + (hi - lo) * i / STEPS, x, y;
        orbitPoint(t, x, y);
        if (aboveLimb(x, y)) {
            if (!found) {
                g_tRise = t;
                found = true;
            }
            g_tSet = t;
        } else if (found && t > 1.5f * (float)M_PI) {
            break;
        }
    }
}

// A fixed scatter, the same on every boot: a small LCG.
uint32_t g_seed = 0x0B5E55EDu;
uint32_t nextRand() {
    g_seed = g_seed * 1664525u + 1013904223u;
    return g_seed >> 8;
}

// The textured Earth, drawn on a task of its own (the globe's Earth wants a few KB of stack, more
// than setup()'s loop task has to spare), into the background buffer; its scene and working rows
// in the PSRAM. Done: the limb table filled. About 70 ms, once, at boot.
// The task never deletes itself: it gives `done` and suspends, and setup() - on the same core -
// deletes it with that core's scheduler held. A task that deletes itself is freed by whichever
// core's idle task gets to it first, while its own core may still be saving its FPU registers
// lazily into the bottom of its stack: Overhead 1.6.0's "CORRUPT HEAP: Bad head" (overhead
// 5d03c35, 23 Nov 2026). This task is all float.
struct EarthJob {
    globe::Scene *scene;
    globe::EarthScratch *scratch;
    uint16_t *pixels;
    SemaphoreHandle_t done;
};

extern volatile uint32_t g_jobDoneMs;
void earthTask(void *arg) {
    auto *job = (EarthJob *)arg;
    globe::Scene &s = *job->scene;
    // The satellite 420 km over 28 N 5 W, heading a little south of east; the Sun high over the
    // Gulf of Guinea: the Sahara's edge, the Atlantic coast and the Canaries under the horizon.
    const globe::Vec3f up = globe::fromLatLon(28.0f, -5.0f);
    const globe::Vec3f north0{0, 0, 1};
    const globe::Vec3f north = globe::normalize(north0 - up * globe::dot(north0, up));
    const globe::Vec3f east = globe::cross(north, up) * -1.0f;
    const float head = 95.0f * (float)M_PI / 180.0f;
    s.satValid = true;
    s.sat = up * (1.0f + 420.0f / 6371.0f);
    s.satVel = globe::normalize(north * cosf(head) + east * sinf(head));
    s.sun = globe::fromLatLon(-20.0f, 0.0f);
    s.hasHome = false;
    s.trackCount = 0;
    globe::View v;
    v.mode = globe::ViewMode::Chase;
    v.pitchDeg = -20.0f;  // 10 degrees above the satellite: its horizon low and wide
    v.shiftY = 255.0f;    // the horizon at about y 585 in the middle, the old splash's place
    globe::Style st;
    st.earth = earthdata::bytes();
    st.space = 0x0E121A;  // the splash's sky (SKY)
    const globe::Frame f{job->pixels, W, H, W, true};
    globe::renderEarth(s, v, f, 0, H, &st, job->scratch);
    g_jobDoneMs = millis();
    xSemaphoreGive(job->done);
    for (;;) vTaskSuspend(nullptr);  // until setup() deletes it (above)
}

EarthJob g_job{};
TaskHandle_t g_jobTask = nullptr;
uint32_t g_jobStart = 0;
volatile uint32_t g_jobDoneMs = 0;
bool g_jobStarted = false;

// Started early in setup() (splashPrepare), on setup()'s own core at its priority, so the drawing
// shares the core with the rest of the boot; finished (waited for) when the splash starts.
void startTexturedEarth(uint16_t *pixels) {
    if (!earthdata::bytes() || !pixels) return;
    g_jobStart = millis();
    g_job.scene = (globe::Scene *)heap_caps_malloc(sizeof(globe::Scene), MALLOC_CAP_SPIRAM);
    g_job.scratch = (globe::EarthScratch *)heap_caps_malloc(sizeof(globe::EarthScratch), MALLOC_CAP_SPIRAM);
    g_limb = (int16_t *)heap_caps_malloc(W * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    g_job.pixels = pixels;
    g_job.done = xSemaphoreCreateBinary();
    if (g_job.scene && g_job.scratch && g_limb && g_job.done) {
        new (g_job.scene) globe::Scene;
        const BaseType_t core = xTaskGetCoreID(xTaskGetCurrentTaskHandle());
        if (core != tskNO_AFFINITY)
            g_jobStarted = xTaskCreatePinnedToCore(earthTask, "splashEarth", 12288, &g_job, uxTaskPriorityGet(nullptr),
                                                   &g_jobTask, core) == pdPASS;
    }
    if (!g_jobStarted) {
        if (g_job.done) vSemaphoreDelete(g_job.done);
        heap_caps_free(g_job.scene);
        heap_caps_free(g_job.scratch);
        heap_caps_free(g_limb);
        g_job = EarthJob{};
        g_jobTask = nullptr;
        g_limb = nullptr;
    }
}

bool finishTexturedEarth(uint16_t *pixels) {
    if (!g_jobStarted) return false;
    g_jobStarted = false;
    if (xSemaphoreTake(g_job.done, pdMS_TO_TICKS(3000)) != pdTRUE) {
        // Not done in 3 s (never seen): the task may still be drawing into these, so they are
        // left to it rather than freed; the flat Earth instead.
        Serial.println("[splash] the textured Earth took too long; the flat one instead");
        g_limb = nullptr;
        return false;
    }
    // Suspended, on this core, so not running: deleted and freed here, its FPU registers saved
    // first if they are to be, no other task of this core's let in meanwhile.
    vTaskSuspendAll();
    vTaskDelete(g_jobTask);
    xTaskResumeAll();
    g_jobTask = nullptr;
    vSemaphoreDelete(g_job.done);
    heap_caps_free(g_job.scene);
    heap_caps_free(g_job.scratch);
    g_job = EarthJob{};
    // Each column's first pixel that isn't the sky (the column's top pixel, space as the globe
    // rounds it): the glow's top, where the Earth begins.
    for (int x = 0; x < W; ++x) {
        const uint16_t sky = pixels[x];
        int y = 0;
        while (y < H && pixels[(size_t)y * W + x] == sky) ++y;
        g_limb[x] = (int16_t)y;
    }
    Serial.printf("[splash] the Earth from the texture: drawn in %u ms, wanted %u ms after its start; horizon at y "
                  "%d (middle), %d and %d (edges)\n",
                  (unsigned)(g_jobDoneMs - g_jobStart), (unsigned)(millis() - g_jobStart), g_limb[W / 2], g_limb[0],
                  g_limb[W - 1]);
    return true;
}

void drawBackground(M5Canvas &c, bool textured) {
    if (!textured) c.fillScreen(SKY);
    g_seed = 0x0B5E55EDu;
    for (int i = 0; i < 60; i++) {
        int x = nextRand() % W, y = nextRand() % 560;
        uint8_t v = 0x40 + nextRand() % 0x60;
        uint16_t col = theme::rgb(v, v, (uint8_t)std::min(255, v + 0x18));
        if (y > limbY(x) - 8) {
            continue;
        }
        if (nextRand() % 4 == 0) {
            c.fillRect(x, y, 2, 2, col);
        } else {
            c.drawPixel(x, y, col);
        }
    }
    // The atmosphere: a soft halo, then a thin bright rim at the limb (the textured Earth has
    // its own).
    if (!textured) {
        c.fillCircle(EARTH_CX, EARTH_CY, EARTH_R + 10, HALO);
        c.fillCircle(EARTH_CX, EARTH_CY, EARTH_R + 3, RIM);
        c.fillCircle(EARTH_CX, EARTH_CY, EARTH_R, EARTH);
    }
    // The orbit, dim, only where it is above the Earth.
    float px = 0, py = 0;
    bool have = false;
    constexpr int STEPS = 600;
    for (int i = 0; i <= STEPS; i++) {
        float t = g_tRise + (g_tSet - g_tRise) * i / STEPS, x, y;
        orbitPoint(t, x, y);
        if (have) {
            c.drawLine((int)px, (int)py, (int)x, (int)y, ORBIT);
        }
        px = x, py = y, have = true;
    }
}

// Rows of a rect copied from the kept background back into the canvas.
void restore(int x, int y, int w, int h) {
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) {
        return;
    }
    uint16_t *dst = (uint16_t *)screen::canvas().getBuffer();
    for (int r = y; r < y + h; r++) {
        memcpy(dst + (size_t)r * W + x, g_backBuf + (size_t)r * W + x, (size_t)w * 2);
    }
    screen::markDirty(x, y, w, h);
}

// The ISS in 3D: the globe's model, flying along the orbit (heading: radians, 0 to the right,
// pi/2 up the screen), seen from above and a little behind, lit from the upper left.
void drawSatellite(int cx, int cy, float heading) {
    const globe::Frame f{(uint16_t *)screen::canvas().getBuffer(), W, H, W, true};
    globe::drawModelAt(f, globe::kModelIss, (float)cx, (float)cy, SAT_SPAN, heading, SAT_TILT);
    screen::markDirty(cx - SAT_W / 2, cy - SAT_H / 2, SAT_W, SAT_H);
}

// The flat sprite drawn before 30 Nov (kept for a splash with no globe model).
[[maybe_unused]] void drawSatelliteFlat(int cx, int cy) {
    auto &c = screen::canvas();
    // Two panels on struts either side of a small body.
    c.drawFastHLine(cx - 9, cy, 18, BODY_SHADE);
    for (int side = -1; side <= 1; side += 2) {
        int px = side < 0 ? cx - 23 : cx + 9;
        c.fillRect(px, cy - 6, 14, 12, PANEL);
        c.drawRect(px, cy - 6, 14, 12, PANEL_EDGE);
        c.drawFastVLine(px + 7, cy - 6, 12, PANEL_EDGE);
    }
    c.fillRect(cx - 6, cy - 7, 12, 14, BODY_SHADE);
    c.fillRect(cx - 6, cy - 7, 8, 14, BODY);
    screen::markDirty(cx - SAT_W / 2, cy - SAT_H / 2, SAT_W, SAT_H);
}

void drawTitle(float alpha) {
    auto &c = screen::canvas();
    restore(TITLE_BOX_X, TITLE_BOX_Y, TITLE_BOX_W, TITLE_BOX_H);
    auto mix = [&](uint8_t a, uint8_t b) { return (uint8_t)(a + (b - a) * alpha); };
    c.setFont(&fonts::FreeSansBold24pt7b);
    c.setTextSize(2);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::rgb(mix(SKY_R, TITLE_R), mix(SKY_G, TITLE_G), mix(SKY_B, TITLE_B)));
    c.drawString("Overpass", W / 2, TITLE_Y);
}

void drawStatusLine(const String &text, float alpha) {
    auto &c = screen::canvas();
    restore(STATUS_X, STATUS_Y, STATUS_W, STATUS_H);
    auto mix = [&](uint8_t a, uint8_t b) { return (uint8_t)(a + (b - a) * alpha); };
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(TC_DATUM);
    c.setTextColor(theme::rgb(mix(SKY_R, 0x88), mix(SKY_G, 0x91), mix(SKY_B, 0x9B)));
    c.drawString(text, W / 2, STATUS_Y + 4);
}

float ease(float u) { return 0.5f - 0.5f * cosf((float)M_PI * u); }

}  // namespace

void splashPrepare() {
    if (!g_backBuf) g_backBuf = (uint16_t *)heap_caps_aligned_alloc(64, (size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    startTexturedEarth(g_backBuf);
}

void splashPlay(bool (*stopEarly)(), uint32_t maxMs) {
    if (!g_backBuf) g_backBuf = (uint16_t *)heap_caps_aligned_alloc(64, (size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (g_backBuf == nullptr) {
        return;  // no splash rather than no boot
    }
    g_back = new M5Canvas();
    g_back->setColorDepth(16);
    g_back->setBuffer(g_backBuf, W, H, 16);

    const bool textured = finishTexturedEarth(g_backBuf);
    findVisibleArc();
    drawBackground(*g_back, textured);
    memcpy(screen::canvas().getBuffer(), g_backBuf, (size_t)W * H * 2);
    screen::markAllDirty();
    screen::flush();
    g_shown = true;
    passalerts::playStartup();  // Sputnik's beeps, at every boot unless the alerts are muted

    // The satellite rises just clear of the limb and sets just short of it.
    float t0 = g_tRise + 0.02f, t1 = g_tSet - 0.02f;
    float lastX = 0, lastY = 0;
    int satX = -1000, satY = -1000;
    float lastAlpha = -1;
    uint32_t start = millis(), frames = 0, workUs = 0;
    String version = "v" FIRMWARE_VERSION;
    while (true) {
        uint32_t now = millis() - start;
        float u = std::min(1.0f, now / (float)maxMs);
        float t = t0 + (t1 - t0) * ease(u), x, y;
        orbitPoint(t, x, y);
        uint32_t frameStart = micros();

        // The orbit behind the satellite brightened, into the kept background
        // so the wipe below keeps it.
        if (frames > 0) {
            g_back->drawLine((int)lastX, (int)lastY, (int)x, (int)y, TRAIL);
            int bx = (int)std::min(lastX, x) - 1, by = (int)std::min(lastY, y) - 1;
            restore(bx, by, (int)fabsf(x - lastX) + 3, (int)fabsf(y - lastY) + 3);
        }
        lastX = x, lastY = y;

        restore(satX - SAT_W / 2, satY - SAT_H / 2, SAT_W, SAT_H);
        satX = (int)lroundf(x), satY = (int)lroundf(y);

        float alpha = std::min(1.0f, now / (float)TITLE_FADE_MS);
        alpha = ease(alpha);
        if (alpha != lastAlpha) {
            drawTitle(alpha);
            drawStatusLine(version, alpha);
            lastAlpha = alpha;
        }
        // The satellite last: the title's box is wiped to the background. Its heading along the
        // orbit, a little further on.
        float ax, ay;
        orbitPoint(t + 0.01f, ax, ay);
        drawSatellite(satX, satY, atan2f(-(ay - y), ax - x));
        screen::flush();
        workUs += micros() - frameStart;
        frames++;

        if (u >= 1.0f || (stopEarly != nullptr && stopEarly())) {
            break;
        }
        // About 60 frames a second.
        uint32_t spent = millis() - start - now;
        if (spent < 16) {
            delay(16 - spent);
        }
    }
    if (lastAlpha < 1.0f) {
        drawTitle(1.0f);
        drawStatusLine(version, 1.0f);
        screen::flush();
    }
    Serial.printf("[splash] %u frames in %u ms, %u us a frame drawing and pushing\n", (unsigned)frames,
                  (unsigned)(millis() - start), (unsigned)(frames ? workUs / frames : 0));
}

void splashStatus(const String &text) {
    if (!g_shown || g_backBuf == nullptr) {
        return;
    }
    drawStatusLine(text, 1.0f);
    screen::flush();
}

void splashDone() {
    g_shown = false;
    heap_caps_free(g_limb);
    g_limb = nullptr;
    delete g_back;
    g_back = nullptr;
    heap_caps_free(g_backBuf);
    g_backBuf = nullptr;
}
