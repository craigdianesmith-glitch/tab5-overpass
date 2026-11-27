#include "ui/Widgets.h"

#include <M5Unified.h>

#include "screen.h"
#include "ui/Theme.h"

namespace ui {

void drawTitle(const char *title, const char *subtitle) {
    auto &canvas = screen::canvas();
    canvas.setFont(&fonts::Font0);
    canvas.setTextColor(theme::WHITE);
    canvas.setTextSize(3);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(title, 16, 12);
    if (subtitle != nullptr) {
        // Beside the title, set lower to share its baseline.
        int x = 16 + canvas.textWidth(title) + 16;
        canvas.setTextSize(2);
        canvas.setTextColor(theme::DIM);
        canvas.drawString(subtitle, x, 20);
    }
    screen::markDirty(0, 0, BACK_X, 60);
}

void drawBackButton() {
    auto &canvas = screen::canvas();
    canvas.fillRoundRect(BACK_X, BACK_Y, BACK_W, BACK_H, 6, theme::BTN);
    canvas.setFont(&fonts::Font0);
    canvas.setTextColor(theme::WHITE);
    canvas.setTextSize(2);
    canvas.setTextDatum(MC_DATUM);
    canvas.drawString("Back", BACK_X + BACK_W / 2, BACK_Y + BACK_H / 2);
    screen::markDirty(BACK_X, BACK_Y, BACK_W, BACK_H);
}

void sectionLabel(const char *text, int x, int y) {
    auto &canvas = screen::canvas();
    canvas.setFont(&fonts::Font0);
    canvas.setTextColor(theme::GREY);
    canvas.setTextSize(2);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(text, x, y);
    screen::markDirty(x, y, canvas.textWidth(text), 16);
}

void drawToggle(int x, int y, int w, int h, const char *title, const char *detail, bool on) {
    auto &canvas = screen::canvas();
    canvas.fillRoundRect(x, y, w, h, 8, theme::BTN);
    canvas.drawRoundRect(x, y, w, h, 8, theme::BORDER);

    canvas.setFont(&fonts::Font0);
    canvas.setTextDatum(ML_DATUM);
    canvas.setTextSize(3);
    canvas.setTextColor(theme::WHITE);
    canvas.drawString(title, x + 24, y + h / 2 - 10);
    canvas.setTextSize(2);
    canvas.setTextColor(theme::DIM);
    canvas.drawString(detail, x + 24, y + h / 2 + 15);

    int sw = 108, sh = 40;
    int sx = x + w - sw - 20, sy = y + (h - sh) / 2;
    canvas.fillRoundRect(sx, sy, sw, sh, sh / 2, on ? theme::ON : theme::OFF);
    int knob = sh - 8;
    canvas.fillCircle(on ? (sx + sw - 4 - knob / 2) : (sx + 4 + knob / 2), sy + sh / 2, knob / 2, theme::WHITE);
    canvas.setTextSize(2);
    canvas.setTextColor(theme::WHITE);
    canvas.setTextDatum(MC_DATUM);
    canvas.drawString(on ? "ON" : "OFF", on ? (sx + 30) : (sx + sw - 30), sy + sh / 2);
    screen::markDirty(x, y, w, h);
}

void drawNavButton(int x, int y, int w, int h, const char *title, const String &detail) {
    auto &canvas = screen::canvas();
    canvas.fillRoundRect(x, y, w, h, 8, theme::BTN);
    canvas.drawRoundRect(x, y, w, h, 8, theme::BORDER);
    canvas.setFont(&fonts::Font0);
    canvas.setTextColor(theme::WHITE);
    canvas.setTextSize(3);
    canvas.setTextDatum(ML_DATUM);
    canvas.drawString(title, x + 24, y + 28);

    canvas.setTextColor(theme::DIM);
    canvas.setTextSize(2);
    // Shrink rather than run under the chevron: place names and SSIDs are
    // whatever length they happen to be.
    int maxW = w - 24 - 48;
    int size = 2;
    while (size > 1 && canvas.textWidth(detail) > maxW) {
        size--;
        canvas.setTextSize(size);
    }
    canvas.drawString(detail, x + 24, y + 60);

    canvas.setTextColor(theme::GREY);
    canvas.setTextSize(3);
    canvas.setTextDatum(MR_DATUM);
    canvas.drawString(">", x + w - 24, y + h / 2);
    screen::markDirty(x, y, w, h);
}

void drawSliderTrack(int x, int y, int knobX) {
    auto &canvas = screen::canvas();
    canvas.fillRoundRect(x, y, SLIDER_W, SLIDER_TRACK_H, SLIDER_TRACK_H / 2, theme::TRACK);
    canvas.fillRoundRect(x, y, knobX - x, SLIDER_TRACK_H, SLIDER_TRACK_H / 2, theme::KNOB);
    canvas.fillCircle(knobX, y + SLIDER_TRACK_H / 2, KNOB_R, theme::KNOB);
    canvas.fillCircle(knobX, y + SLIDER_TRACK_H / 2, KNOB_R - 8, theme::WHITE);
}

// Drawn rather than a bitmap: the geometry is exact at any size.
void drawGear(int cx, int cy, int r, uint16_t color, uint16_t bg) {
    auto &canvas = screen::canvas();
    constexpr int TEETH = 8;
    const float ri = r * 0.90f;  // tooth root, just inside the rim
    const float ro = r * 1.32f;  // tooth tip
    for (int i = 0; i < TEETH; i++) {
        float a = (float)i * 2.0f * (float)PI / TEETH;
        float root = 0.26f;  // half-angle at the root
        float tip = 0.15f;   // narrower at the tip, so the teeth taper
        int x1 = cx + (int)lroundf(ri * cosf(a - root)), y1 = cy + (int)lroundf(ri * sinf(a - root));
        int x2 = cx + (int)lroundf(ro * cosf(a - tip)), y2 = cy + (int)lroundf(ro * sinf(a - tip));
        int x3 = cx + (int)lroundf(ro * cosf(a + tip)), y3 = cy + (int)lroundf(ro * sinf(a + tip));
        int x4 = cx + (int)lroundf(ri * cosf(a + root)), y4 = cy + (int)lroundf(ri * sinf(a + root));
        canvas.fillTriangle(x1, y1, x2, y2, x3, y3, color);
        canvas.fillTriangle(x1, y1, x3, y3, x4, y4, color);
    }
    canvas.fillCircle(cx, cy, r, color);
    canvas.fillCircle(cx, cy, (int)lroundf(r * 0.40f), bg);
}

}  // namespace ui
