#include "ui/PassListScreen.h"

#include <M5Unified.h>
#include <WiFi.h>

#include "app/AppState.h"
#include "astro.h"
#include "clock_zone.h"
#include "data/Catalogue.h"
#include "screen.h"
#include "ui/Theme.h"
#include "ui/TimeText.h"
#include "ui/Widgets.h"

namespace {

// Top bar: the place on the left, the local time, the search lens and the cog on the right.
constexpr int BAR_H = 64;
constexpr int FIND_X = ui::COG_X - ui::ICON_SIZE - 24;
constexpr int CLOCK_RIGHT = FIND_X - 28, CLOCK_W = 420;
// The next visible pass, then the list, then a status line.
constexpr int CARD_X = 24, CARD_Y = 76, CARD_W = 1232, CARD_H = 170;
constexpr int HEAD_Y = 262, LIST_Y = 296, ROW_H = 42, ROWS = 8;
constexpr int PAGE_Y = LIST_Y + ROWS * ROW_H + 6, PAGE_W = 170, PAGE_H = 44;
constexpr int EARLIER_X = 1256 - 2 * PAGE_W - 12, LATER_X = 1256 - PAGE_W;
constexpr int SHOW_X = 1256 - 240, SHOW_W = 240, SHOW_H = 32;
constexpr int STATUS_Y = 690;

// Favourites: always in the list (and, from M5, alerted): the ISS, Tiangong, Hubble.
constexpr uint32_t kFavourites[] = {25544, 48274, 20580};

time_t g_shownSecond = 0;
uint32_t g_shownPasses = UINT32_MAX;
bool g_showAll = false;
int g_page = 0;
std::shared_ptr<const PassTable> g_table;
std::vector<const PassRow *> g_list;  // the visible passes shown, still to come
uint32_t g_chosen = 0;
double g_chosenAos = 0;

bool isFavourite(uint32_t norad) {
    for (uint32_t f : kFavourites)
        if (f == norad) return true;
    return false;
}

int zoneNow() {
    Location loc = AppState::location();
    return timeZoneAt(loc.lat, loc.lon);
}

bool clockValid(time_t now) { return now > 1700000000; }

const char *compass(float az) {
    static const char *const names[] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                        "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
    return names[(int)((az + 11.25f) / 22.5f) % 16];
}

time_t unixOf(double jd) { return (time_t)llround(astro::unixFromJd(jd)); }

String brightness(float mag, bool approx) {
    if (isnan(mag)) return "brightness unknown";
    char t[24];
    snprintf(t, sizeof t, "mag %s%.1f", approx ? "~" : "", mag);
    return t;
}

String inHowLong(time_t from, time_t to) {
    const long s = (long)(to - from);
    char t[32];
    if (s <= 0) return "now";
    if (s < 3600) snprintf(t, sizeof t, "in %ld min", (s + 59) / 60);
    else snprintf(t, sizeof t, "in %ld h %02ld min", s / 3600, (s % 3600) / 60);
    return t;
}

void rebuildList(time_t now) {
    g_table = AppState::passes();
    g_list.clear();
    if (!g_table) return;
    const double jdNow = astro::jdFromUnix((double)now);
    for (const auto &r : g_table->rows) {
        if (!r.visible || r.visEndJd < jdNow) continue;
        if (!g_showAll && !r.nakedEye) continue;
        g_list.push_back(&r);
    }
    const int pages = std::max(1, ((int)g_list.size() + ROWS - 1) / ROWS);
    g_page = std::min(g_page, pages - 1);
}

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

void drawCard(time_t now) {
    auto &c = screen::canvas();
    c.fillRect(CARD_X, CARD_Y, CARD_W, CARD_H, theme::BG);
    c.fillRoundRect(CARD_X, CARD_Y, CARD_W, CARD_H, 12, theme::BTN);
    c.setFont(&fonts::Font0);
    const PassRow *next = g_list.empty() ? nullptr : g_list.front();
    if (!next) {
        c.setTextDatum(MC_DATUM);
        c.setTextSize(3);
        c.setTextColor(theme::GREY);
        c.drawString(!clockValid(now) ? "Waiting for the clock to be set"
                     : !g_table      ? "Working out the passes..."
                                     : "No visible passes in the next 48 hours",
                     CARD_X + CARD_W / 2, CARD_Y + CARD_H / 2);
        screen::markDirty(CARD_X, CARD_Y, CARD_W, CARD_H);
        return;
    }
    const int zone = zoneNow();
    const time_t start = unixOf(next->visStartJd), end = unixOf(next->visEndJd);
    c.setTextDatum(TL_DATUM);
    c.setTextSize(2);
    c.setTextColor(theme::DIM);
    c.drawString("NEXT VISIBLE PASS", CARD_X + 24, CARD_Y + 16);
    c.setTextSize(5);
    c.setTextColor(theme::WHITE);
    c.drawString(next->name, CARD_X + 24, CARD_Y + 44);
    c.setTextDatum(TR_DATUM);
    c.setTextSize(4);
    c.setTextColor(now >= start ? theme::ON : theme::AMBER);
    c.drawString(now >= start ? (now <= end ? String("up now") : String("just ended")) : inHowLong(now, start),
                 CARD_X + CARD_W - 24, CARD_Y + 48);
    // Watch it vanish (DESIGN.md 7.7): when the pass ends in the Earth's shadow, the second it
    // fades out, counted down once it's up.
    if (next->visibleEnds == 1 /* astro::Pass::End::Shadow */ && next->shadowInJd > 0) {
        const time_t gone = unixOf(next->shadowInJd);
        String v = "vanishes into shadow at " + timetext::clock(gone, zone);
        if (now >= start && now < gone) {
            const long sLeft = (long)(gone - now);
            v = "vanishes into shadow in " + (sLeft >= 60 ? String(sLeft / 60) + " min " : String("")) + String(sLeft % 60) + " s";
        }
        c.setTextDatum(TR_DATUM);
        c.setTextSize(2);
        c.setTextColor(theme::AMBER);
        c.drawString(v, CARD_X + CARD_W - 24, CARD_Y + 92);
    }
    // (Brightness only when it's known: the line has to fit the card.)
    char line[160];
    snprintf(line, sizeof line, "%s %s  -  %s to %s  -  highest %.0f deg%s%s", timetext::date(start, zone).c_str(),
             timetext::clock(start, zone, false).c_str(), compass(next->visStartAz), compass(next->visEndAz), next->maxEl,
             isnan(next->peakMag) ? "" : "  -  ", isnan(next->peakMag) ? "" : brightness(next->peakMag, next->magApprox).c_str());
    c.setTextDatum(TL_DATUM);
    c.setTextSize(3);
    c.setTextColor(theme::GREY);
    c.drawString(line, CARD_X + 24, CARD_Y + 116);
    screen::markDirty(CARD_X, CARD_Y, CARD_W, CARD_H);
}

void drawList(time_t now) {
    auto &c = screen::canvas();
    c.fillRect(0, HEAD_Y, 1280, PAGE_Y + PAGE_H - HEAD_Y, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextDatum(TL_DATUM);
    c.setTextSize(2);
    c.setTextColor(theme::DIM);
    c.drawString(g_showAll ? "EVERY SUNLIT PASS IN A DARK SKY, NEXT 48 HOURS"
                           : "NAKED-EYE PASSES, NEXT 48 HOURS  (BORTLE " + String(AppState::settings().bortle) + ")",
                 CARD_X + 4, HEAD_Y + 8);
    // The switch between highlights and every visible pass.
    c.fillRoundRect(SHOW_X, HEAD_Y, SHOW_W, SHOW_H, 6, theme::OFF);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString(g_showAll ? "Naked eye only" : "Show all", SHOW_X + SHOW_W / 2, HEAD_Y + SHOW_H / 2);
    const int zone = zoneNow();
    const int first = g_page * ROWS;
    for (int i = 0; i < ROWS && first + i < (int)g_list.size(); ++i) {
        const PassRow &r = *g_list[first + i];
        const int y = LIST_Y + i * ROW_H;
        const time_t start = unixOf(r.visStartJd);
        if (i % 2 == 0) c.fillRect(CARD_X, y, CARD_W, ROW_H, theme::rgb(0x18, 0x1E, 0x24));
        c.setTextDatum(ML_DATUM);
        c.setTextSize(2);
        c.setTextColor(theme::GREY);
        c.drawString(timetext::date(start, zone).substring(0, 3) + " " + timetext::clock(start, zone, false), CARD_X + 12, y + ROW_H / 2);
        c.setTextColor(isFavourite(r.norad) ? theme::WHITE : theme::GREY);
        c.setTextSize(3);
        c.drawString(r.name, CARD_X + 230, y + ROW_H / 2);
        c.setTextSize(2);
        c.setTextColor(theme::GREY);
        char t[64];
        snprintf(t, sizeof t, "%s to %s", compass(r.visStartAz), compass(r.visEndAz));
        c.drawString(t, CARD_X + 720, y + ROW_H / 2);
        snprintf(t, sizeof t, "%.0f deg", r.maxEl);
        c.drawString(t, CARD_X + 880, y + ROW_H / 2);
        // "~" when the brightness rests on a typical standard magnitude, not the satellite's own.
        c.drawString(isnan(r.peakMag) ? String("-") : (r.magApprox ? "~" : "") + String(r.peakMag, 1), CARD_X + 980, y + ROW_H / 2);
        c.setTextDatum(MR_DATUM);
        c.setTextColor(now >= start ? theme::ON : theme::DIM);
        c.drawString(now >= start ? String("up now") : inHowLong(now, start), CARD_X + CARD_W - 12, y + ROW_H / 2);
    }
    // Paging.
    const int pages = std::max(1, ((int)g_list.size() + ROWS - 1) / ROWS);
    c.setTextDatum(MC_DATUM);
    c.setTextSize(2);
    if (pages > 1) {
        c.fillRoundRect(EARLIER_X, PAGE_Y, PAGE_W, PAGE_H, 6, g_page > 0 ? theme::BTN : theme::OFF);
        c.setTextColor(g_page > 0 ? theme::WHITE : theme::DIM);
        c.drawString("Earlier", EARLIER_X + PAGE_W / 2, PAGE_Y + PAGE_H / 2);
        c.fillRoundRect(LATER_X, PAGE_Y, PAGE_W, PAGE_H, 6, g_page < pages - 1 ? theme::BTN : theme::OFF);
        c.setTextColor(g_page < pages - 1 ? theme::WHITE : theme::DIM);
        c.drawString("Later", LATER_X + PAGE_W / 2, PAGE_Y + PAGE_H / 2);
        c.setTextDatum(ML_DATUM);
        c.setTextColor(theme::DIM);
        char t[48];
        snprintf(t, sizeof t, "%d passes, page %d of %d", (int)g_list.size(), g_page + 1, pages);
        c.drawString(t, CARD_X + 4, PAGE_Y + PAGE_H / 2);
    }
    screen::markDirty(0, HEAD_Y, 1280, PAGE_Y + PAGE_H - HEAD_Y);
}

void drawStatus(time_t now) {
    auto &c = screen::canvas();
    c.fillRect(0, STATUS_Y - 4, 1280, 30, theme::BG);
    String s;
    if (catalogue::refusedCode() != 0) s = "CelesTrak answered " + String(catalogue::refusedCode()) + ": satellite updates stopped";
    else if (!AppState::timeSynced()) s = "Waiting for time sync";
    else if (WiFi.status() != WL_CONNECTED) s = "WiFi not connected";
    else s = "Time synced";
    const time_t fetched = catalogue::fetchedAt();
    if (fetched > 0 && clockValid(now)) {
        const long h = (long)((now - fetched) / 3600);
        s += "  -  satellite data " + (h < 1 ? String("under an hour") : String(h) + (h == 1 ? " hour" : " hours")) + " old";
    }
    if (g_table) s += "  -  " + String((int)g_table->rows.size()) + " passes worked out";
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(TC_DATUM);
    c.setTextColor(theme::DIM);
    c.drawString(s, 640, STATUS_Y);
    screen::markDirty(0, STATUS_Y - 4, 1280, 30);
}

void drawAll(time_t now) {
    rebuildList(now);
    drawCard(now);
    drawList(now);
    drawStatus(now);
    g_shownPasses = AppState::passesVersion();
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
    const time_t now = time(nullptr);
    drawClock();
    drawAll(now);
    screen::markAllDirty();
    screen::flush();
}

void passListTick() {
    const time_t now = time(nullptr);
    if (now == g_shownSecond && AppState::passesVersion() == g_shownPasses) return;
    drawClock();
    // A new table, or a minute gone (the countdowns, and passes ending): the lot again.
    if (AppState::passesVersion() != g_shownPasses || now % 60 == 0) {
        drawAll(now);
    } else {
        drawCard(now);  // the next pass's countdown
    }
    screen::flush();
}

PassListAction passListHandleTouch(int x, int y) {
    // A little larger than the icons themselves, for a finger.
    if (ui::inside(x, y, ui::COG_X - 12, 0, ui::ICON_SIZE + 24, ui::ICON_SIZE + 18)) return PassListAction::OPEN_SETTINGS;
    if (ui::inside(x, y, FIND_X - 12, 0, ui::ICON_SIZE + 24, ui::ICON_SIZE + 18)) return PassListAction::OPEN_SEARCH;
    const time_t now = time(nullptr);
    if (ui::inside(x, y, SHOW_X, HEAD_Y - 6, SHOW_W, SHOW_H + 12)) {
        g_showAll = !g_showAll;
        g_page = 0;
        drawAll(now);
        screen::flush();
        return PassListAction::NONE;
    }
    const int pages = std::max(1, ((int)g_list.size() + ROWS - 1) / ROWS);
    if (pages > 1 && ui::inside(x, y, EARLIER_X, PAGE_Y, PAGE_W, PAGE_H) && g_page > 0) {
        --g_page;
        drawList(now);
        screen::flush();
        return PassListAction::NONE;
    }
    if (pages > 1 && ui::inside(x, y, LATER_X, PAGE_Y, PAGE_W, PAGE_H) && g_page < pages - 1) {
        ++g_page;
        drawList(now);
        screen::flush();
        return PassListAction::NONE;
    }
    if (ui::inside(x, y, CARD_X, CARD_Y, CARD_W, CARD_H) && !g_list.empty()) {
        g_chosen = g_list.front()->norad;
        g_chosenAos = g_list.front()->aosJd;
        return PassListAction::OPEN_DETAIL;
    }
    if (y >= LIST_Y && y < LIST_Y + ROWS * ROW_H) {
        const int i = g_page * ROWS + (y - LIST_Y) / ROW_H;
        if (i < (int)g_list.size()) {
            g_chosen = g_list[i]->norad;
            g_chosenAos = g_list[i]->aosJd;
            return PassListAction::OPEN_DETAIL;
        }
    }
    return PassListAction::NONE;
}

uint32_t passListChosen() { return g_chosen; }
double passListChosenAos() { return g_chosenAos; }
