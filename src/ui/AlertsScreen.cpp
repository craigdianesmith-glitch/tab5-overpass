#include "ui/AlertsScreen.h"

#include <M5Unified.h>

#include <algorithm>

#include "app/Alerts.h"
#include "app/AppState.h"
#include "app/Settings.h"
#include "clock_zone.h"
#include "screen.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

using namespace ui;

namespace {

// Left column: the lead times, the volume and the sounds, mute, the sky view.
constexpr int LEADS_LABEL_Y = 84, LEADS_Y = 110, LEADS_H = 70, CHIP_GAP = 12;
constexpr int CHIP_W = (COL_W - 3 * CHIP_GAP) / 4;
constexpr int LEADS_NOTE_Y = 190;
constexpr int VOL_LABEL_Y = 226, VOL_VALUE_Y = 252;
constexpr int SLIDER_X = COL1_X + SLIDER_INSET, SLIDER_Y = 314, CAPS_Y = 352;
constexpr int TEST_Y = 388, TEST_H = 60, TEST_W = (COL_W - CHIP_GAP) / 2;
constexpr int MUTE_Y = 466, MUTE_H = 80;
constexpr int SKY_LABEL_Y = 572, SKY_Y = 598, SKY_H = 80;

// Right column: quiet hours, which passes, what's next.
constexpr int QUIET_LABEL_Y = 84, QUIET_Y = 110, QUIET_H = 80;
constexpr int FROM_Y = 206, UNTIL_Y = 294, STEP_H = 76, STEP_W = 80;
constexpr int ZONE_NOTE_Y = 380;
constexpr int MAG_LABEL_Y = 420, MAG_Y = 446, MAG_H = 96;
constexpr float MAG_MIN = -3.0f, MAG_MAX = 6.0f, MAG_STEP = 0.5f;
constexpr int NEXT_LABEL_Y = 570, NEXT_Y = 596, NEXT_H = 110;

constexpr alerts::Lead kChipLeads[4] = {alerts::kLead15, alerts::kLead5, alerts::kLead1, alerts::kLeadRise};
constexpr const char *kChipNames[4] = {"15 min", "5 min", "1 min", "Rise"};

AlertPrefs g_p{};
bool g_sliding = false;
String g_shownStatus;
uint32_t g_statusMs = 0;

void save() {
    AppState::setAlertPrefs(g_p);
    saveAlertPrefs(g_p);
}

void drawLeads() {
    auto &c = screen::canvas();
    c.fillRect(COL1_X, LEADS_Y, COL_W, LEADS_H, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextDatum(MC_DATUM);
    c.setTextSize(3);
    for (int i = 0; i < 4; ++i) {
        const bool on = g_p.leads & kChipLeads[i];
        const int x = COL1_X + i * (CHIP_W + CHIP_GAP);
        c.fillRoundRect(x, LEADS_Y, CHIP_W, LEADS_H, 8, on ? theme::KNOB : theme::BTN);
        c.drawRoundRect(x, LEADS_Y, CHIP_W, LEADS_H, 8, theme::BORDER);
        c.setTextColor(on ? theme::WHITE : theme::GREY);
        c.drawString(kChipNames[i], x + CHIP_W / 2, LEADS_Y + LEADS_H / 2);
    }
    screen::markDirty(COL1_X, LEADS_Y, COL_W, LEADS_H);
}

void drawVolume() {
    auto &c = screen::canvas();
    const int top = VOL_VALUE_Y - 4, h = CAPS_Y + 24 - top;
    c.fillRect(COL1_X, top, COL_W, h, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextSize(3);
    c.setTextDatum(TL_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString(String(g_p.volumePct) + " %", SLIDER_X, VOL_VALUE_Y);
    drawSliderTrack(SLIDER_X, SLIDER_Y, SLIDER_X + g_p.volumePct * SLIDER_W / 100);
    c.setTextSize(2);
    c.setTextColor(theme::DIM);
    c.drawString("Off", SLIDER_X, CAPS_Y);
    c.setTextDatum(TR_DATUM);
    c.drawString("100 %", SLIDER_X + SLIDER_W, CAPS_Y);
    screen::markDirty(COL1_X, top, COL_W, h);
}

void drawTests() {
    auto &c = screen::canvas();
    c.setFont(&fonts::Font0);
    c.setTextDatum(MC_DATUM);
    c.setTextSize(2);
    const char *names[2] = {"Play the chime", "Play the rise"};
    for (int i = 0; i < 2; ++i) {
        const int x = COL1_X + i * (TEST_W + CHIP_GAP);
        c.fillRoundRect(x, TEST_Y, TEST_W, TEST_H, 8, theme::BTN);
        c.drawRoundRect(x, TEST_Y, TEST_W, TEST_H, 8, theme::BORDER);
        c.setTextColor(passalerts::speakerOk() ? theme::WHITE : theme::DIM);
        c.drawString(names[i], x + TEST_W / 2, TEST_Y + TEST_H / 2);
    }
    screen::markDirty(COL1_X, TEST_Y, COL_W, TEST_H);
}

void drawMute() {
    drawToggle(COL1_X, MUTE_Y, COL_W, MUTE_H, "Mute", "No sound; the banner still shows", g_p.mute);
}

void drawSkyView() {
    drawToggle(COL1_X, SKY_Y, COL_W, SKY_H, "Sky view on alerts", "Opens its sky when left idle", g_p.skyView);
}

void drawQuiet() {
    char d[64];
    snprintf(d, sizeof d, "No sound from %02u:00 until %02u:00", (unsigned)g_p.quietFrom, (unsigned)g_p.quietUntil);
    drawToggle(COL2_X, QUIET_Y, COL_W, QUIET_H, "Quiet hours", d, g_p.quiet);
}

// A row with - and + at its ends and its value between, as Settings' sky.
void drawStepper(int y, int h, const String &line1, const String &line2, bool canDown, bool canUp) {
    auto &c = screen::canvas();
    c.fillRect(COL2_X, y, COL_W, h, theme::BG);
    c.fillRoundRect(COL2_X, y, STEP_W, h, 8, canDown ? theme::BTN : theme::OFF);
    c.fillRoundRect(COL2_X + COL_W - STEP_W, y, STEP_W, h, 8, canUp ? theme::BTN : theme::OFF);
    c.setFont(&fonts::Font0);
    c.setTextDatum(MC_DATUM);
    c.setTextSize(4);
    c.setTextColor(canDown ? theme::WHITE : theme::DIM);
    c.drawString("-", COL2_X + STEP_W / 2, y + h / 2);
    c.setTextColor(canUp ? theme::WHITE : theme::DIM);
    c.drawString("+", COL2_X + COL_W - STEP_W / 2, y + h / 2);
    c.setTextSize(3);
    c.setTextColor(theme::WHITE);
    c.drawString(line1, COL2_X + COL_W / 2, line2.length() ? y + h / 2 - 14 : y + h / 2);
    if (line2.length()) {
        c.setTextSize(2);
        c.setTextColor(theme::GREY);
        c.drawString(line2, COL2_X + COL_W / 2, y + h / 2 + 20);
    }
    screen::markDirty(COL2_X, y, COL_W, h);
}

String hourText(uint8_t h) {
    char t[8];
    snprintf(t, sizeof t, "%02u:00", (unsigned)h);
    return t;
}

void drawHours() {
    drawStepper(FROM_Y, STEP_H, "From " + hourText(g_p.quietFrom), "", true, true);
    drawStepper(UNTIL_Y, STEP_H, "Until " + hourText(g_p.quietUntil), "", true, true);
    // The zone the hours are in: the location's (its abbreviation now).
    auto &c = screen::canvas();
    c.fillRect(COL2_X, ZONE_NOTE_Y, COL_W, 20, theme::BG);
    const Location loc = AppState::location();
    struct tm tm;
    const char *name = "";
    const time_t now = time(nullptr);
    timeZoneLocal(now > 1700000000 ? now : 1767225600, timeZoneAt(loc.lat, loc.lon), tm, name);
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(TL_DATUM);
    c.setTextColor(theme::DIM);
    c.drawString(String("In the location's time (") + name + ")", COL2_X, ZONE_NOTE_Y);
    screen::markDirty(COL2_X, ZONE_NOTE_Y, COL_W, 20);
}

void drawMag() {
    const float m = AppState::maxMagnitude();
    char t[40];
    snprintf(t, sizeof t, "Brighter than mag %.1f", m);
    drawStepper(MAG_Y, MAG_H, t, "ISS, Tiangong, Hubble: always", m > MAG_MIN + 0.01f, m < MAG_MAX - 0.01f);
}

void drawStatus() {
    auto &c = screen::canvas();
    c.fillRect(COL2_X, NEXT_Y, COL_W, NEXT_H, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(TL_DATUM);
    String s = passalerts::status();
    g_shownStatus = s;
    g_statusMs = millis();
    // Wrapped at the column's width (46 characters), at most three lines.
    constexpr int CHARS = COL_W / 12;
    int y = NEXT_Y;
    c.setTextColor(theme::GREY);
    for (int line = 0; line < 3 && s.length(); ++line) {
        int cut = s.length();
        if (cut > CHARS) {
            cut = s.lastIndexOf(' ', CHARS);
            if (cut <= 0) cut = CHARS;
        }
        c.drawString(s.substring(0, cut), COL2_X, y);
        s = s.substring(cut);
        s.trim();
        y += 24;
    }
    if (!passalerts::speakerOk()) {
        c.setTextColor(theme::ERROR);
        c.drawString("The speaker did not start: no sound", COL2_X, y);
    }
    screen::markDirty(COL2_X, NEXT_Y, COL_W, NEXT_H);
}

bool inSliderBand(int x, int y) {
    return inside(x, y, SLIDER_X - KNOB_R, SLIDER_Y - SLIDER_BAND_ABOVE, SLIDER_W + 2 * KNOB_R, SLIDER_BAND_H);
}

}  // namespace

void alertsScreenEnter() {
    g_p = AppState::alertPrefs();
    g_sliding = false;
    alertsScreenDraw();
}

void alertsScreenDraw() {
    screen::clear(theme::BG);
    drawTitle("Alerts", "for visible passes");
    drawBackButton();
    sectionLabel("ALERT ME", COL1_X, LEADS_LABEL_Y);
    drawLeads();
    auto &c = screen::canvas();
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(TL_DATUM);
    c.setTextColor(theme::DIM);
    c.drawString("Minutes before it can be seen, and as it can", COL1_X, LEADS_NOTE_Y);
    sectionLabel("VOLUME", COL1_X, VOL_LABEL_Y);
    drawVolume();
    drawTests();
    drawMute();
    sectionLabel("SKY VIEW", COL1_X, SKY_LABEL_Y);
    drawSkyView();

    sectionLabel("QUIET HOURS", COL2_X, QUIET_LABEL_Y);
    drawQuiet();
    drawHours();
    sectionLabel("WHICH PASSES", COL2_X, MAG_LABEL_Y);
    drawMag();
    sectionLabel("NEXT", COL2_X, NEXT_LABEL_Y);
    drawStatus();
    screen::markAllDirty();
    screen::flush();
}

void alertsScreenTick() {
    if (millis() - g_statusMs < 2000) return;
    g_statusMs = millis();
    if (passalerts::status() != g_shownStatus) {
        drawStatus();
        screen::flush();
    }
}

AlertsAction alertsScreenHandleTouch(int x, int y, bool pressed, bool clicked) {
    // The slider keeps a finger that started on it, wherever it wanders; saved as it lifts.
    if (pressed && (g_sliding || inSliderBand(x, y))) {
        g_sliding = true;
        const int pct = std::min(std::max((x - SLIDER_X) * 100 / SLIDER_W, 0), 100);
        if (pct != g_p.volumePct) {
            g_p.volumePct = (uint8_t)pct;
            drawVolume();
            screen::flush();
        }
        return AlertsAction::NONE;
    }
    if (!pressed && g_sliding) {
        g_sliding = false;
        save();
        passalerts::playTest(alerts::Sound::Chime);  // how loud it is now
        return AlertsAction::NONE;
    }
    if (!clicked) return AlertsAction::NONE;
    if (hitBack(x, y)) return AlertsAction::BACK;

    for (int i = 0; i < 4; ++i)
        if (inside(x, y, COL1_X + i * (CHIP_W + CHIP_GAP), LEADS_Y, CHIP_W, LEADS_H)) {
            g_p.leads ^= kChipLeads[i];
            save();
            drawLeads();
            screen::flush();
            return AlertsAction::NONE;
        }
    for (int i = 0; i < 2; ++i)
        if (inside(x, y, COL1_X + i * (TEST_W + CHIP_GAP), TEST_Y, TEST_W, TEST_H)) {
            passalerts::playTest(i == 0 ? alerts::Sound::Chime : alerts::Sound::Rise);
            return AlertsAction::NONE;
        }
    if (inside(x, y, COL1_X, MUTE_Y, COL_W, MUTE_H)) {
        g_p.mute = !g_p.mute;
        save();
        drawMute();
        screen::flush();
        return AlertsAction::NONE;
    }
    if (inside(x, y, COL1_X, SKY_Y, COL_W, SKY_H)) {
        g_p.skyView = !g_p.skyView;
        save();
        drawSkyView();
        screen::flush();
        return AlertsAction::NONE;
    }
    if (inside(x, y, COL2_X, QUIET_Y, COL_W, QUIET_H)) {
        g_p.quiet = !g_p.quiet;
        save();
        drawQuiet();
        screen::flush();
        return AlertsAction::NONE;
    }
    // The hours, round the clock either way.
    for (int row = 0; row < 2; ++row) {
        const int ry = row == 0 ? FROM_Y : UNTIL_Y;
        const int step = inside(x, y, COL2_X, ry, STEP_W, STEP_H) ? -1
                       : inside(x, y, COL2_X + COL_W - STEP_W, ry, STEP_W, STEP_H) ? 1 : 0;
        if (!step) continue;
        uint8_t &h = row == 0 ? g_p.quietFrom : g_p.quietUntil;
        h = (uint8_t)((h + 24 + step) % 24);
        save();
        drawQuiet();
        drawHours();
        screen::flush();
        return AlertsAction::NONE;
    }
    {
        const int step = inside(x, y, COL2_X, MAG_Y, STEP_W, MAG_H) ? -1
                       : inside(x, y, COL2_X + COL_W - STEP_W, MAG_Y, STEP_W, MAG_H) ? 1 : 0;
        const float m = AppState::maxMagnitude() + step * MAG_STEP;
        if (step && m >= MAG_MIN - 0.01f && m <= MAG_MAX + 0.01f) {
            AppState::setMaxMagnitude(m);
            saveMaxMagnitude(m);
            drawMag();
            screen::flush();
        }
    }
    return AlertsAction::NONE;
}
