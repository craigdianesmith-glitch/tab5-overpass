#include "ui/Splash.h"

#include <M5Unified.h>
#include <esp_heap_caps.h>

#include <math.h>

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
constexpr int SAT_W = 46, SAT_H = 16;         // the satellite's box, centred on its position

// The background as drawn, kept to wipe the satellite and the title back to:
// a second canvas over a PSRAM buffer, the orbit's trail drawn into it too.
uint16_t *g_backBuf = nullptr;
M5Canvas *g_back = nullptr;
bool g_shown = false;  // the splash's last frame is on the screen, for splashStatus()

float limbY(float x) {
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

void drawBackground(M5Canvas &c) {
    c.fillScreen(SKY);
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
    // The atmosphere: a soft halo, then a thin bright rim at the limb.
    c.fillCircle(EARTH_CX, EARTH_CY, EARTH_R + 10, HALO);
    c.fillCircle(EARTH_CX, EARTH_CY, EARTH_R + 3, RIM);
    c.fillCircle(EARTH_CX, EARTH_CY, EARTH_R, EARTH);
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

void drawSatellite(int cx, int cy) {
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

void splashPlay(bool (*stopEarly)(), uint32_t maxMs) {
    g_backBuf = (uint16_t *)heap_caps_aligned_alloc(64, (size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (g_backBuf == nullptr) {
        return;  // no splash rather than no boot
    }
    g_back = new M5Canvas();
    g_back->setColorDepth(16);
    g_back->setBuffer(g_backBuf, W, H, 16);

    findVisibleArc();
    drawBackground(*g_back);
    memcpy(screen::canvas().getBuffer(), g_backBuf, (size_t)W * H * 2);
    screen::markAllDirty();
    screen::flush();
    g_shown = true;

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
        // The satellite last: the title's box is wiped to the background.
        drawSatellite(satX, satY);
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
    delete g_back;
    g_back = nullptr;
    heap_caps_free(g_backBuf);
    g_backBuf = nullptr;
}
