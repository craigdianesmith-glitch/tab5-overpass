#include "ui/SettingsScreen.h"

#include <M5Unified.h>
#include <WiFi.h>

#include <algorithm>

#include "app/AppState.h"
#include "app/Settings.h"
#include "astro.h"
#include "clock_zone.h"
#include "data/Catalogue.h"
#include "overpass_config.h"
#include "screen.h"
#include "ui/Theme.h"
#include "ui/TimeText.h"
#include "ui/Widgets.h"
#include "wifi_watch.h"

using namespace ui;

namespace {

// Left column: brightness, then the time zone. Closer together than before 28 Nov 2026 (the
// slider 14 pixels up, the zone's box 22 shorter), for the globe's second switch.
constexpr int BRIGHT_LABEL_Y = 84, BRIGHT_VALUE_Y = 110;
constexpr int SLIDER_X = COL1_X + SLIDER_INSET, SLIDER_Y = 172;
constexpr int CAPS_Y = 210;
constexpr int MIN_PCT = 10, MAX_PCT = 100;

constexpr int ZONE_LABEL_Y = 250, ZONE_Y = 276, ZONE_H = 128;
// Then the globe's switches - live clouds and country names, each on or off - and About: the
// credits and licences.
constexpr int CLOUDS_LABEL_Y = 424, CLOUDS_Y = 450, CLOUDS_H = 60;
constexpr int NAMES_Y = CLOUDS_Y + CLOUDS_H + 8, NAMES_H = 60;
constexpr int ABOUT_LABEL_Y = 600, ABOUT_Y = 626, ABOUT_H = 80;

// Right column: where to, and the network.
constexpr int NAV_H = 90;
constexpr int LOC_LABEL_Y = 84, LOC_Y = 110;
constexpr int WIFI_LABEL_Y = 230, WIFI_Y = 256;
// Then the sky (its Bortle class, with - and +), the satellite data, and the way to the pass
// alerts' page (28 Nov 2026: the sky 6 pixels shorter and the data 10, for it).
constexpr int SKY_LABEL_Y = 376, SKY_Y = 402, SKY_H = 90, STEP_W = 80;
constexpr int DATA_LABEL_Y = 506, DATA_Y = 530, DATA_H = 60, RETRY_W = 170;
constexpr int ALERTS_LABEL_Y = 600, ALERTS_Y = 626, ALERTS_H = 80;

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
    c.drawString(timetext::zoneSummary(now > 1700000000 ? now : 1767225600, zone), COL1_X + 24, ZONE_Y + 16);
    c.setTextSize(2);
    c.setTextColor(theme::DIM);
    c.drawString(now > 1700000000 ? "Now " + timetext::clock(now, zone, false) + "   " + timetext::date(now, zone)
                                  : String("The clock is not set yet"),
                 COL1_X + 24, ZONE_Y + 50);
    c.drawString("Set by the location, with its summer time.", COL1_X + 24, ZONE_Y + 76);
    // The zone map's credit, which its licence asks to travel with it.
    c.drawString("Zone map (c) OpenStreetMap, ODbL", COL1_X + 24, ZONE_Y + 102);
    screen::markDirty(COL1_X, ZONE_Y, COL_W, ZONE_H);
    g_zoneMinute = (int)(now / 60);
}

void drawClouds() {
    drawToggle(COL1_X, CLOUDS_Y, COL_W, CLOUDS_H, "Live clouds", "NOAA's satellite mosaic, hourly", AppState::cloudsOn());
}

void drawNames() {
    drawToggle(COL1_X, NAMES_Y, COL_W, NAMES_H, "Country names", "On the Earth, where they fit", AppState::namesOn());
}

// The lead times and how they sound, in a line.
void drawAlertsRow() {
    const AlertPrefs a = AppState::alertPrefs();
    const bool rise = a.leads & 8;
    String mins;
    const int minutes[3] = {15, 5, 1};
    for (int i = 0; i < 3; ++i)
        if (a.leads & (1 << i)) mins += (mins.length() ? ", " : "") + String(minutes[i]);
    String d = mins.length() ? mins + (rise ? " min and at rise" : " min before") : String(rise ? "At rise" : "Off");
    if (a.mute) d += "; muted";
    else if (a.quiet && a.quietFrom != a.quietUntil) d += "; quiet " + String(a.quietFrom) + ":00-" + String(a.quietUntil) + ":00";
    drawNavButton(COL2_X, ALERTS_Y, COL_W, ALERTS_H, "Pass alerts", d);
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

// John Bortle's names for his classes (Sky & Telescope, 2001), shortened.
const char *bortleName(int b) {
    static const char *const names[9] = {"excellent dark site", "truly dark site", "rural sky",
                                         "rural to suburban", "suburban sky", "bright suburban sky",
                                         "suburban to urban", "city sky", "inner city"};
    return names[std::min(std::max(b, 1), 9) - 1];
}

void drawSky() {
    auto &c = screen::canvas();
    const Settings s = AppState::settings();
    const int b = s.bortle;
    c.fillRect(COL2_X, SKY_Y, COL_W, SKY_H, theme::BG);
    c.fillRoundRect(COL2_X, SKY_Y, STEP_W, SKY_H, 8, b > 1 ? theme::BTN : theme::OFF);
    c.fillRoundRect(COL2_X + COL_W - STEP_W, SKY_Y, STEP_W, SKY_H, 8, b < 9 ? theme::BTN : theme::OFF);
    c.setFont(&fonts::Font0);
    c.setTextDatum(MC_DATUM);
    c.setTextSize(4);
    c.setTextColor(b > 1 ? theme::WHITE : theme::DIM);
    c.drawString("-", COL2_X + STEP_W / 2, SKY_Y + SKY_H / 2);
    c.setTextColor(b < 9 ? theme::WHITE : theme::DIM);
    c.drawString("+", COL2_X + COL_W - STEP_W / 2, SKY_Y + SKY_H / 2);
    // Three lines between the - and + (376 px): the class, its name, the eye's limit.
    c.setTextSize(3);
    c.setTextColor(theme::WHITE);
    c.drawString("Bortle " + String(b), COL2_X + COL_W / 2, SKY_Y + 22);
    c.setTextSize(2);
    c.setTextColor(theme::GREY);
    c.drawString(bortleName(b), COL2_X + COL_W / 2, SKY_Y + 52);
    char t[64];
    snprintf(t, sizeof t, "naked eye to mag %.1f, %s", astro::bortleLimit(b), s.bortleFromMap ? "by map" : "by hand");
    c.drawString(t, COL2_X + COL_W / 2, SKY_Y + 72);
    screen::markDirty(COL2_X, SKY_Y, COL_W, SKY_H);
}

void drawData() {
    auto &c = screen::canvas();
    c.fillRect(COL2_X, DATA_Y, COL_W, DATA_H, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextDatum(ML_DATUM);
    c.setTextSize(2);
    const int refused = catalogue::refusedCode();
    const time_t fetched = catalogue::fetchedAt(), now = time(nullptr);
    if (refused) {
        c.setTextColor(theme::AMBER);
        c.drawString("CelesTrak answered " + String(refused) + ":", COL2_X, DATA_Y + 17);
        c.drawString("updates stopped (its rules)", COL2_X, DATA_Y + 43);
        c.fillRoundRect(COL2_X + COL_W - RETRY_W, DATA_Y + 6, RETRY_W, DATA_H - 12, 8, theme::BTN);
        c.setTextDatum(MC_DATUM);
        c.setTextColor(theme::WHITE);
        c.drawString("Try again", COL2_X + COL_W - RETRY_W / 2, DATA_Y + DATA_H / 2);
    } else {
        c.setTextColor(theme::GREY);
        if (fetched > 0 && now > 1700000000) {
            const long h = (long)((now - fetched) / 3600);
            c.drawString("From CelesTrak, " + (h < 1 ? String("under an hour") : String(h) + (h == 1 ? " hour" : " hours")) +
                             " ago; once a day", COL2_X, DATA_Y + DATA_H / 2);
        } else {
            c.drawString("Not fetched yet: needs the WiFi and the clock", COL2_X, DATA_Y + DATA_H / 2);
        }
    }
    screen::markDirty(COL2_X, DATA_Y, COL_W, DATA_H);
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
    sectionLabel("GLOBE", COL1_X, CLOUDS_LABEL_Y);
    drawClouds();
    drawNames();
    sectionLabel("ABOUT", COL1_X, ABOUT_LABEL_Y);
    drawNavButton(COL1_X, ABOUT_Y, COL_W, ABOUT_H, "Credits and licences", "The data and code Overpass is built on");

    sectionLabel("LOCATION", COL2_X, LOC_LABEL_Y);
    drawLocation();
    sectionLabel("NETWORK", COL2_X, WIFI_LABEL_Y);
    drawWifiRow();
    sectionLabel("YOUR SKY", COL2_X, SKY_LABEL_Y);
    drawSky();
    sectionLabel("SATELLITE DATA", COL2_X, DATA_LABEL_Y);
    drawData();
    sectionLabel("ALERTS", COL2_X, ALERTS_LABEL_Y);
    drawAlertsRow();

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
    if (inside(x, y, COL1_X, ABOUT_Y, COL_W, ABOUT_H)) {
        return SettingsAction::OPEN_CREDITS;
    }
    if (inside(x, y, COL2_X, ALERTS_Y, COL_W, ALERTS_H)) {
        return SettingsAction::OPEN_ALERTS;
    }
    // The globe's live clouds: off stops their fetches too (CloudData), on brings back the map held.
    if (inside(x, y, COL1_X, CLOUDS_Y, COL_W, CLOUDS_H)) {
        const bool on = !AppState::cloudsOn();
        AppState::setClouds(on);
        saveClouds(on);
        drawClouds();
        screen::flush();
        return SettingsAction::NONE;
    }
    // The globe's country names (docs/DECISIONS.md, 28 Nov 2026): drawn from its next frame.
    if (inside(x, y, COL1_X, NAMES_Y, COL_W, NAMES_H)) {
        const bool on = !AppState::namesOn();
        AppState::setNames(on);
        saveNames(on);
        drawNames();
        screen::flush();
        return SettingsAction::NONE;
    }
    // The sky's class, a step at a time; saved and the passes worked out again.
    const int b = AppState::settings().bortle;
    const int step = inside(x, y, COL2_X, SKY_Y, STEP_W, SKY_H) ? -1
                   : inside(x, y, COL2_X + COL_W - STEP_W, SKY_Y, STEP_W, SKY_H) ? 1 : 0;
    if (step != 0 && b + step >= 1 && b + step <= 9) {
        AppState::setBortle((uint8_t)(b + step), false);
        saveBortle((uint8_t)(b + step), false);
        drawSky();
        screen::flush();
        return SettingsAction::NONE;
    }
    if (catalogue::refusedCode() && inside(x, y, COL2_X + COL_W - RETRY_W, DATA_Y, RETRY_W, DATA_H)) {
        catalogue::clearRefusal();
        drawData();
        screen::flush();
        return SettingsAction::NONE;
    }
    return SettingsAction::NONE;
}
