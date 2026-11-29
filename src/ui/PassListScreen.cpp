#include "ui/PassListScreen.h"

#include <M5Unified.h>
#include <WiFi.h>

#include "app/AppState.h"
#include "astro.h"
#include "clock_zone.h"
#include "data/Catalogue.h"
#include "keyboard.h"
#include "overpass_config.h"
#include "pass_filter.h"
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
// The filter (the user's request, 29 Nov 2026): a button beside "Show all", and a panel in the
// list's place with the name box, the brightness steppers and the keyboard below.
constexpr int FILTER_W = 170, FILTER_X = SHOW_X - 12 - FILTER_W;
constexpr int CLEAR_X = EARLIER_X, DONE_X = LATER_X, PANEL_BTN_Y = HEAD_Y - 6;
constexpr int NAME_Y = 312, NAME_H = 56, NAME_X = 150, NAME_W = 560;
constexpr int MAG_Y = 380, MAG_H = 48, STEP_W = 64, VALUE_W = 130;
constexpr int MIN_LABEL_X = CARD_X + 4, MIN_X = 150;      // [-] value [+]
constexpr int MAX_LABEL_X = 520, MAX_X = 640;


time_t g_shownSecond = 0;
uint32_t g_shownPasses = UINT32_MAX;
bool g_showAll = false;
int g_page = 0;
std::shared_ptr<const PassTable> g_table;
std::vector<const PassRow *> g_list;  // the visible passes shown, still to come
uint32_t g_chosen = 0;
double g_chosenAos = 0;
passfilter::Filter g_filter;
bool g_filterOpen = false;
String g_nameText;  // what's typed, the keyboard's copy of g_filter.name

// Favourites (overpass_config.h): always in the list, and alerted.
bool isFavourite(uint32_t norad) { return isFavouriteSatellite(norad); }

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
        if (!passfilter::matches(g_filter, r.name, r.peakMag)) continue;
        g_list.push_back(&r);
    }
    const int pages = std::max(1, ((int)g_list.size() + ROWS - 1) / ROWS);
    g_page = std::min(g_page, pages - 1);
}

String magText(float m) { return std::isnan(m) ? String("any") : String(m, 1); }

// "mag -2.0 to 3.0, name ISS", as short as the filter allows.
String filterSummary() {
    String s;
    const bool lo = !std::isnan(g_filter.minMag), hi = !std::isnan(g_filter.maxMag);
    if (lo && hi) s = "mag " + magText(g_filter.minMag) + " to " + magText(g_filter.maxMag);
    else if (hi) s = "mag " + magText(g_filter.maxMag) + " or brighter";
    else if (lo) s = "mag " + magText(g_filter.minMag) + " or fainter";
    if (g_filter.name[0]) s += String(s.length() ? ", " : "") + "name \"" + g_filter.name + "\"";
    return s;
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
                     : g_filter.active() ? "No passes match the filter"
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
    // The filter's button, green while a filter is on.
    c.fillRoundRect(FILTER_X, HEAD_Y, FILTER_W, SHOW_H, 6, g_filter.active() ? theme::ON : theme::OFF);
    c.setTextColor(theme::WHITE);
    c.drawString(g_filter.active() ? "Filter on" : "Filter", FILTER_X + FILTER_W / 2, HEAD_Y + SHOW_H / 2);
    if (g_list.empty() && g_table && g_filter.active()) {
        c.setTextColor(theme::DIM);
        c.drawString("No passes match the filter. Tap Filter to change it.", 640, LIST_Y + 2 * ROW_H);
    }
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
    if (g_filter.active()) {
        c.setTextDatum(ML_DATUM);
        c.setTextColor(theme::ON);
        // Short enough to stop short of Earlier, a 24-character name and all.
        String t = String((int)g_list.size()) + (g_list.size() == 1 ? " pass: " : " passes: ") + filterSummary();
        if (pages > 1) t += ", page " + String(g_page + 1) + " of " + String(pages);
        c.drawString(t, CARD_X + 4, PAGE_Y + PAGE_H / 2);
        c.setTextDatum(MC_DATUM);
    }
    if (pages > 1) {
        c.fillRoundRect(EARLIER_X, PAGE_Y, PAGE_W, PAGE_H, 6, g_page > 0 ? theme::BTN : theme::OFF);
        c.setTextColor(g_page > 0 ? theme::WHITE : theme::DIM);
        c.drawString("Earlier", EARLIER_X + PAGE_W / 2, PAGE_Y + PAGE_H / 2);
        c.fillRoundRect(LATER_X, PAGE_Y, PAGE_W, PAGE_H, 6, g_page < pages - 1 ? theme::BTN : theme::OFF);
        c.setTextColor(g_page < pages - 1 ? theme::WHITE : theme::DIM);
        c.drawString("Later", LATER_X + PAGE_W / 2, PAGE_Y + PAGE_H / 2);
        if (!g_filter.active()) {
            c.setTextDatum(ML_DATUM);
            c.setTextColor(theme::DIM);
            char t[48];
            snprintf(t, sizeof t, "%d passes, page %d of %d", (int)g_list.size(), g_page + 1, pages);
            c.drawString(t, CARD_X + 4, PAGE_Y + PAGE_H / 2);
        }
    }
    screen::markDirty(0, HEAD_Y, 1280, PAGE_Y + PAGE_H - HEAD_Y);
}

void drawButton(int x, int y, int w, int h, const String &label, uint16_t bg, uint16_t fg = theme::WHITE) {
    auto &c = screen::canvas();
    c.fillRoundRect(x, y, w, h, 6, bg);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(fg);
    c.drawString(label, x + w / 2, y + h / 2);
}

// One brightness stepper: its label, [-], the value ("any" when off), [+].
void drawStepper(int labelX, int x, const char *label, float value) {
    auto &c = screen::canvas();
    c.setTextSize(2);
    c.setTextDatum(ML_DATUM);
    c.setTextColor(theme::GREY);
    c.drawString(label, labelX, MAG_Y + MAG_H / 2);
    c.setTextSize(3);
    drawButton(x, MAG_Y, STEP_W, MAG_H, "-", theme::BTN);
    drawButton(x + STEP_W + 4, MAG_Y, VALUE_W, MAG_H, magText(value), theme::OFF, std::isnan(value) ? theme::DIM : theme::WHITE);
    drawButton(x + STEP_W + 8 + VALUE_W, MAG_Y, STEP_W, MAG_H, "+", theme::BTN);
}

// The filter panel, in the list's place (HEAD_Y down to the keyboard).
void drawPanel() {
    auto &c = screen::canvas();
    c.fillRect(0, HEAD_Y - 8, 1280, keyboard::TOP_Y - (HEAD_Y - 8), theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextDatum(TL_DATUM);
    c.setTextSize(2);
    c.setTextColor(theme::DIM);
    c.drawString(g_showAll ? "FILTER EVERY SUNLIT PASS" : "FILTER THE NAKED-EYE PASSES", CARD_X + 4, HEAD_Y + 8);
    drawButton(CLEAR_X, PANEL_BTN_Y, PAGE_W, PAGE_H, "Clear", g_filter.active() ? theme::BTN : theme::OFF,
               g_filter.active() ? theme::WHITE : theme::DIM);
    drawButton(DONE_X, PANEL_BTN_Y, PAGE_W, PAGE_H, "Done", theme::ON);
    // The name.
    c.setTextDatum(ML_DATUM);
    c.setTextColor(theme::GREY);
    c.drawString("Name", MIN_LABEL_X, NAME_Y + NAME_H / 2);
    c.fillRoundRect(NAME_X, NAME_Y, NAME_W, NAME_H, 8, theme::OFF);
    c.setTextSize(3);
    if (g_nameText.length()) {
        c.setTextColor(theme::WHITE);
        c.drawString(g_nameText + "_", NAME_X + 20, NAME_Y + NAME_H / 2);
    } else {
        c.setTextColor(theme::DIM);
        c.drawString("Any name", NAME_X + 20, NAME_Y + NAME_H / 2);
    }
    // How many get through, as it's changed.
    c.setTextSize(2);
    c.setTextColor(g_list.empty() && g_filter.active() ? theme::AMBER : theme::GREY);
    c.drawString(String((int)g_list.size()) + (g_list.size() == 1 ? " pass matches" : " passes match"), NAME_X + NAME_W + 30,
                 NAME_Y + NAME_H / 2);
    drawStepper(MIN_LABEL_X, MIN_X, "Min mag", g_filter.minMag);
    drawStepper(MAX_LABEL_X, MAX_X, "Max mag", g_filter.maxMag);
    c.setTextSize(2);
    c.setTextDatum(ML_DATUM);
    c.setTextColor(theme::DIM);
    c.drawString("Lower is brighter.", MAX_X + 2 * STEP_W + VALUE_W + 30, MAG_Y + 12);
    c.drawString("Tap a value for any.", MAX_X + 2 * STEP_W + VALUE_W + 30, MAG_Y + 36);
    screen::markDirty(0, HEAD_Y - 8, 1280, keyboard::TOP_Y - (HEAD_Y - 8));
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
    if (g_filterOpen) {
        drawPanel();  // the keyboard covers the status line
    } else {
        drawList(now);
        drawStatus(now);
    }
    g_shownPasses = AppState::passesVersion();
}

// The filter panel's touches: the keyboard edits the name, the steppers the range, a value
// back to "any", Clear all of it, Done (or the keyboard's OK) back to the list.
void closePanel(time_t now) {
    g_filterOpen = false;
    g_page = 0;
    screen::canvas().fillRect(0, HEAD_Y - 8, 1280, 720 - (HEAD_Y - 8), theme::BG);
    screen::markDirty(0, HEAD_Y - 8, 1280, 720 - (HEAD_Y - 8));
    drawAll(now);
    screen::flush();
}

PassListAction filterTouch(int x, int y, time_t now) {
    bool changed = false;
    if (keyboard::contains(x, y)) {
        const keyboard::Result r = keyboard::handleTouch(x, y, g_nameText, passfilter::kMaxName);
        if (r == keyboard::Result::SUBMIT) {
            closePanel(now);
            return PassListAction::NONE;
        }
        if (r == keyboard::Result::EDITED) {
            passfilter::setName(g_filter, g_nameText.c_str());
            changed = true;
        }
        keyboard::draw();
    } else if (ui::inside(x, y, DONE_X, PANEL_BTN_Y, PAGE_W, PAGE_H)) {
        closePanel(now);
        return PassListAction::NONE;
    } else if (ui::inside(x, y, CLEAR_X, PANEL_BTN_Y, PAGE_W, PAGE_H)) {
        passfilter::clear(g_filter);
        g_nameText = "";
        changed = true;
    } else if (y >= MAG_Y - 6 && y < MAG_Y + MAG_H + 6) {
        // Each stepper: [-] at x, the value after it, [+] after that.
        const struct { int x; bool isMin; } steppers[] = {{MIN_X, true}, {MAX_X, false}};
        for (const auto &s : steppers) {
            const int valueX = s.x + STEP_W + 4, plusX = valueX + VALUE_W + 4;
            float &v = s.isMin ? g_filter.minMag : g_filter.maxMag;
            if (ui::inside(x, y, s.x - 6, MAG_Y - 6, STEP_W + 8, MAG_H + 12)) {
                s.isMin ? passfilter::stepMin(g_filter, -1) : passfilter::stepMax(g_filter, -1);
                changed = true;
            } else if (ui::inside(x, y, plusX, MAG_Y - 6, STEP_W + 8, MAG_H + 12)) {
                s.isMin ? passfilter::stepMin(g_filter, +1) : passfilter::stepMax(g_filter, +1);
                changed = true;
            } else if (ui::inside(x, y, valueX, MAG_Y - 6, VALUE_W, MAG_H + 12) && !std::isnan(v)) {
                v = NAN;
                changed = true;
            }
        }
    }
    if (changed) {
        g_page = 0;
        rebuildList(now);
        drawCard(now);
        drawPanel();
    }
    screen::flush();
    return PassListAction::NONE;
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
    g_filterOpen = false;  // back from another screen: the list, the filter kept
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
    if (g_filterOpen) return filterTouch(x, y, now);
    if (ui::inside(x, y, FILTER_X, HEAD_Y - 6, FILTER_W, SHOW_H + 12)) {
        g_filterOpen = true;
        g_nameText = g_filter.name;
        keyboard::reset();
        drawAll(now);
        keyboard::draw();
        screen::flush();
        return PassListAction::NONE;
    }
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

void passListDevFilter() {
    static int step = 0;
    const time_t now = time(nullptr);
    switch (step) {
        case 0:
            passfilter::clear(g_filter);
            g_filter.maxMag = 3.0f;
            g_nameText = "";
            g_filterOpen = true;
            keyboard::reset();
            drawAll(now);
            keyboard::draw();
            break;
        case 1:
            g_nameText = "ISS";
            passfilter::setName(g_filter, g_nameText.c_str());
            drawAll(now);
            break;
        case 2:
            closePanel(now);
            break;
        default:
            passfilter::clear(g_filter);
            g_nameText = "";
            drawAll(now);
            break;
    }
    screen::flush();
    size_t all = 0;
    if (g_table) {
        const double jdNow = astro::jdFromUnix((double)now);
        for (const auto &r : g_table->rows) all += r.visible && r.visEndJd >= jdNow && (g_showAll || r.nakedEye);
    }
    Serial.printf("[filter] step %d: panel %s, %s - %u of %u passes\n", step, g_filterOpen ? "open" : "closed",
                  g_filter.active() ? filterSummary().c_str() : "no filter", (unsigned)g_list.size(), (unsigned)all);
    step = (step + 1) % 4;
}

uint32_t passListChosen() { return g_chosen; }
double passListChosenAos() { return g_chosenAos; }
