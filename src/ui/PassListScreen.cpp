#include "ui/PassListScreen.h"

#include <M5Unified.h>
#include <WiFi.h>

#include "app/AppState.h"
#include "clock_zone.h"
#include "screen.h"
#include "ui/Theme.h"
#include "ui/TimeText.h"
#include "ui/Widgets.h"
#include "wifi_link.h"

namespace {

// Top bar: the place on the left, the local time right of centre, the cog.
constexpr int BAR_H = 64;
// The search button (a lens), left of the cog.
constexpr int FIND_X = ui::COG_X - ui::ICON_SIZE - 24;
constexpr int CLOCK_RIGHT = FIND_X - 28, CLOCK_W = 420;
constexpr int TITLE_Y = 250;
constexpr int SYNC_Y = 340, SYNC_H = 30;
constexpr int PLACE_Y = 392, PLACE_H = 24;
constexpr int WIFI_Y = 428, WIFI_H = 24;
constexpr int NOTE_Y = 520;

time_t g_shownSecond = 0;
bool g_shownSynced = false;
bool g_shownLink = false;
String g_shownNetwork;

int zoneNow() {
    Location loc = AppState::location();
    return timeZoneAt(loc.lat, loc.lon);
}

bool clockValid(time_t now) { return now > 1700000000; }

void drawClock() {
    auto &c = screen::canvas();
    time_t now = time(nullptr);
    c.fillRect(CLOCK_RIGHT - CLOCK_W, 0, CLOCK_W, BAR_H, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextDatum(TR_DATUM);
    if (clockValid(now)) {
        int zone = zoneNow();
        c.setTextSize(3);
        c.setTextColor(theme::WHITE);
        c.drawString(timetext::clock(now, zone), CLOCK_RIGHT, 12);
        c.setTextSize(2);
        c.setTextColor(theme::DIM);
        c.drawString(timetext::date(now, zone), CLOCK_RIGHT, 42);
    } else {
        c.setTextSize(3);
        c.setTextColor(theme::DIM);
        c.drawString("--:--:--", CLOCK_RIGHT, 12);
    }
    screen::markDirty(CLOCK_RIGHT - CLOCK_W, 0, CLOCK_W, BAR_H);
    g_shownSecond = now;
}

void drawSync() {
    auto &c = screen::canvas();
    bool synced = AppState::timeSynced();
    c.fillRect(0, SYNC_Y, 1280, SYNC_H, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextSize(3);
    c.setTextDatum(TC_DATUM);
    if (synced) {
        time_t at = AppState::lastSync();
        c.setTextColor(theme::ON);
        c.drawString("Time synced  (" + timetext::clock(at, zoneNow(), false) + ")", 640, SYNC_Y);
    } else {
        c.setTextColor(theme::AMBER);
        c.drawString("Waiting for time sync", 640, SYNC_Y);
    }
    screen::markDirty(0, SYNC_Y, 1280, SYNC_H);
    g_shownSynced = synced;
}

void drawPlace() {
    auto &c = screen::canvas();
    Location loc = AppState::location();
    char text[96];
    snprintf(text, sizeof text, "%.4f %c, %.4f %c, %.0f m", fabs(loc.lat), loc.lat >= 0 ? 'N' : 'S', fabs(loc.lon),
             loc.lon >= 0 ? 'E' : 'W', loc.altM);
    c.fillRect(0, PLACE_Y, 1280, PLACE_H, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(TC_DATUM);
    c.setTextColor(theme::GREY);
    c.drawString(text, 640, PLACE_Y);
    screen::markDirty(0, PLACE_Y, 1280, PLACE_H);
}

void drawWifi() {
    auto &c = screen::canvas();
    bool up = WiFi.status() == WL_CONNECTED;
    String network = wifiwatch::joinedNetwork();
    c.fillRect(0, WIFI_Y, 1280, WIFI_H, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(TC_DATUM);
    c.setTextColor(theme::DIM);
    c.drawString(up ? (network.length() ? "WiFi: " + network : String("WiFi: connected")) : String("WiFi: not connected"),
                 640, WIFI_Y);
    screen::markDirty(0, WIFI_Y, 1280, WIFI_H);
    g_shownLink = up;
    g_shownNetwork = network;
}

}  // namespace

void passListEnter() {
    auto &c = screen::canvas();
    screen::clear(theme::BG);

    Location loc = AppState::location();
    c.setFont(&fonts::Font0);
    c.setTextColor(theme::WHITE);
    c.setTextSize(3);
    c.setTextDatum(TL_DATUM);
    c.drawString(loc.label, 16, 12);
    ui::drawGear(ui::COG_X + ui::ICON_SIZE / 2, ui::ICON_Y + ui::ICON_SIZE / 2, ui::ICON_SIZE / 2 - 6, theme::GREY,
                 theme::BG);
    // The lens: a ring and its handle.
    {
        const int cx = FIND_X + ui::ICON_SIZE / 2 - 4, cy = ui::ICON_Y + ui::ICON_SIZE / 2 - 4, r = 15;
        for (int k = 0; k < 4; ++k) c.drawCircle(cx, cy, r - k, theme::GREY);
        for (int k = -2; k <= 2; ++k) c.drawLine(cx + 11 + k, cy + 11 - k, cx + 22 + k, cy + 22 - k, theme::GREY);
    }

    c.setFont(&fonts::FreeSansBold24pt7b);
    c.setTextSize(2);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString("Overpass", 640, TITLE_Y);

    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(TC_DATUM);
    c.setTextColor(theme::DIM);
    c.drawString("Visible satellite passes will be listed here.", 640, NOTE_Y);

    drawClock();
    drawSync();
    drawPlace();
    drawWifi();
    screen::markAllDirty();
    screen::flush();
}

void passListTick() {
    bool changed = false;
    if (time(nullptr) != g_shownSecond) {
        drawClock();
        changed = true;
    }
    if (AppState::timeSynced() != g_shownSynced) {
        drawSync();
        changed = true;
    }
    if ((WiFi.status() == WL_CONNECTED) != g_shownLink || wifiwatch::joinedNetwork() != g_shownNetwork) {
        drawWifi();
        changed = true;
    }
    if (changed) {
        screen::flush();
    }
}

PassListAction passListHandleTouch(int x, int y) {
    // A little larger than the cog itself, for a finger.
    if (ui::inside(x, y, ui::COG_X - 12, 0, ui::ICON_SIZE + 24, ui::ICON_SIZE + 18)) {
        return PassListAction::OPEN_SETTINGS;
    }
    if (ui::inside(x, y, FIND_X - 12, 0, ui::ICON_SIZE + 24, ui::ICON_SIZE + 18)) {
        return PassListAction::OPEN_SEARCH;
    }
    return PassListAction::NONE;
}
