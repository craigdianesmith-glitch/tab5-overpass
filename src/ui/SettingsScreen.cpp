#include "ui/SettingsScreen.h"

#include <M5Unified.h>
#include <WiFi.h>

#include <algorithm>

#include "app/AppState.h"
#include "app/Settings.h"
#include "clock_zone.h"
#include "overpass_config.h"
#include "screen.h"
#include "ui/Theme.h"
#include "ui/TimeText.h"
#include "ui/Widgets.h"
#include "wifi_link.h"

using namespace ui;

namespace {

// Left column: brightness, then the time zone.
constexpr int BRIGHT_LABEL_Y = 84, BRIGHT_VALUE_Y = 112;
constexpr int SLIDER_X = COL1_X + SLIDER_INSET, SLIDER_Y = 186;
constexpr int CAPS_Y = 228;
constexpr int MIN_PCT = 10, MAX_PCT = 100;

constexpr int ZONE_LABEL_Y = 290, ZONE_Y = 316, ZONE_H = 160;

// Right column: where to, and the network.
constexpr int NAV_H = 90;
constexpr int LOC_LABEL_Y = 84, LOC_Y = 110;
constexpr int WIFI_LABEL_Y = 230, WIFI_Y = 256;

uint8_t g_brightness = DEFAULT_BRIGHTNESS_PCT;
bool g_sliding = false;
int g_zoneMinute = -1;

void drawBrightness() {
    auto &c = screen::canvas();
    int top = BRIGHT_VALUE_Y - 4, h = CAPS_Y + 24 - top;
    c.fillRect(COL1_X, top, COL_W, h, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextSize(3);
    c.setTextDatum(TL_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString(String(g_brightness) + " %", SLIDER_X, BRIGHT_VALUE_Y);
    int knobX = SLIDER_X + (g_brightness - MIN_PCT) * SLIDER_W / (MAX_PCT - MIN_PCT);
    drawSliderTrack(SLIDER_X, SLIDER_Y, knobX);
    c.setTextSize(2);
    c.setTextColor(theme::DIM);
    c.drawString(String(MIN_PCT) + " %", SLIDER_X, CAPS_Y);
    c.setTextDatum(TR_DATUM);
    c.drawString(String(MAX_PCT) + " %", SLIDER_X + SLIDER_W, CAPS_Y);
    screen::markDirty(COL1_X, top, COL_W, h);
}

void drawZone() {
    auto &c = screen::canvas();
    Location loc = AppState::location();
    int zone = timeZoneAt(loc.lat, loc.lon);
    time_t now = time(nullptr);
    c.fillRoundRect(COL1_X, ZONE_Y, COL_W, ZONE_H, 8, theme::BTN);
    c.drawRoundRect(COL1_X, ZONE_Y, COL_W, ZONE_H, 8, theme::BORDER);
    c.setFont(&fonts::Font0);
    c.setTextDatum(TL_DATUM);
    c.setTextSize(3);
    c.setTextColor(theme::WHITE);
    c.drawString(timetext::zoneSummary(now > 1700000000 ? now : 1767225600, zone), COL1_X + 24, ZONE_Y + 18);
    c.setTextSize(2);
    c.setTextColor(theme::DIM);
    c.drawString(now > 1700000000 ? "Now " + timetext::clock(now, zone, false) + "   " + timetext::date(now, zone)
                                  : String("The clock is not set yet"),
                 COL1_X + 24, ZONE_Y + 58);
    c.drawString("Set by the location, with its summer time.", COL1_X + 24, ZONE_Y + 90);
    // The zone map's credit, which its licence asks to travel with it.
    c.drawString("Zone map (c) OpenStreetMap, ODbL", COL1_X + 24, ZONE_Y + 122);
    screen::markDirty(COL1_X, ZONE_Y, COL_W, ZONE_H);
    g_zoneMinute = (int)(now / 60);
}

void drawLocation() {
    Location loc = AppState::location();
    char coords[64];
    snprintf(coords, sizeof coords, "   %.4f, %.4f, %.0f m", loc.lat, loc.lon, loc.altM);
    drawNavButton(COL2_X, LOC_Y, COL_W, NAV_H, "Location", loc.label + coords);
}

void drawWifiRow() {
    String network = wifiwatch::joinedNetwork();
    String detail = WiFi.status() == WL_CONNECTED
                        ? (network.length() ? "Connected to " + network : String("Connected")) + "   " +
                              WiFi.localIP().toString()
                        : String("Not connected");
    drawNavButton(COL2_X, WIFI_Y, COL_W, NAV_H, "WiFi settings", detail);
}

bool inSliderBand(int x, int y) {
    return inside(x, y, SLIDER_X - KNOB_R, SLIDER_Y - SLIDER_BAND_ABOVE, SLIDER_W + 2 * KNOB_R, SLIDER_BAND_H);
}

void applyBrightness(uint8_t pct) { M5.Display.setBrightness((uint8_t)(pct * 255 / 100)); }

}  // namespace

void settingsEnter() {
    g_brightness = AppState::settings().brightnessPct;
    g_sliding = false;
    settingsDraw();
}

void settingsDraw() {
    screen::clear(theme::BG);
    drawTitle("Settings", "v" FIRMWARE_VERSION);
    drawBackButton();

    sectionLabel("BRIGHTNESS", COL1_X, BRIGHT_LABEL_Y);
    drawBrightness();
    sectionLabel("TIME ZONE", COL1_X, ZONE_LABEL_Y);
    drawZone();

    sectionLabel("LOCATION", COL2_X, LOC_LABEL_Y);
    drawLocation();
    sectionLabel("NETWORK", COL2_X, WIFI_LABEL_Y);
    drawWifiRow();

    screen::markAllDirty();
    screen::flush();
}

void settingsTick() {
    if ((int)(time(nullptr) / 60) != g_zoneMinute) {
        drawZone();
        screen::flush();
    }
}

SettingsAction settingsHandleTouch(int x, int y, bool pressed, bool clicked) {
    // The slider keeps a finger that started on it, wherever it wanders.
    if (pressed && (g_sliding || inSliderBand(x, y))) {
        g_sliding = true;
        int pct = MIN_PCT + (x - SLIDER_X) * (MAX_PCT - MIN_PCT) / SLIDER_W;
        pct = std::min(std::max(pct, MIN_PCT), MAX_PCT);
        if (pct != g_brightness) {
            g_brightness = (uint8_t)pct;
            applyBrightness(g_brightness);
            drawBrightness();
            screen::flush();
        }
        return SettingsAction::NONE;
    }
    if (!pressed && g_sliding) {
        // Saved as the finger lifts, not on every step of the drag.
        g_sliding = false;
        if (g_brightness != AppState::settings().brightnessPct) {
            AppState::setBrightness(g_brightness);
            saveBrightness(g_brightness);
        }
        return SettingsAction::NONE;
    }
    if (!clicked) {
        return SettingsAction::NONE;
    }
    if (hitBack(x, y)) {
        return SettingsAction::BACK;
    }
    if (inside(x, y, COL2_X, LOC_Y, COL_W, NAV_H)) {
        return SettingsAction::OPEN_LOCATION;
    }
    if (inside(x, y, COL2_X, WIFI_Y, COL_W, NAV_H)) {
        return SettingsAction::OPEN_WIFI;
    }
    return SettingsAction::NONE;
}
