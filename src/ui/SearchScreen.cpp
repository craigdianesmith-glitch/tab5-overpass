#include "ui/SearchScreen.h"

#include <M5Unified.h>

#include <vector>

#include "data/Catalogue.h"
#include "keyboard.h"
#include "screen.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

namespace {

// The box with what's typed, and the matches between it and the keyboard.
constexpr int BOX_X = 40, BOX_Y = 70, BOX_W = 1200, BOX_H = 56;
constexpr int LIST_Y = 140, ROW_H = 48, ROWS = 6;  // down to 428, the keyboard at 436
constexpr size_t MAX_QUERY = 24;

// Best known first, with nothing typed: the ISS, Tiangong (its core module), Hubble.
constexpr uint32_t kSuggested[] = {25544, 48274, 20580};

String g_query;
std::vector<catalogue::Entry> g_all;
std::vector<int> g_shown;  // indexes into g_all
uint32_t g_chosen = 0;

String upper(const String &s) {
    String u = s;
    u.toUpperCase();
    return u;
}

void match() {
    g_shown.clear();
    if (g_query.length() == 0) {
        for (uint32_t n : kSuggested)
            for (size_t i = 0; i < g_all.size(); ++i)
                if (g_all[i].norad == n) g_shown.push_back(i);
        return;
    }
    const String q = upper(g_query);
    bool digits = true;
    for (char ch : g_query) digits = digits && isdigit((unsigned char)ch);
    // Names starting with it first, then names containing it, then catalogue numbers.
    for (int pass = 0; pass < 3 && (int)g_shown.size() < ROWS; ++pass) {
        for (size_t i = 0; i < g_all.size() && (int)g_shown.size() < ROWS; ++i) {
            const String name = upper(g_all[i].name);
            bool hit = pass == 0 ? name.startsWith(q)
                     : pass == 1 ? (!name.startsWith(q) && name.indexOf(q) > 0)
                                 : (digits && String(g_all[i].norad).startsWith(g_query) && name.indexOf(q) < 0);
            if (hit) g_shown.push_back(i);
        }
    }
}

void drawBox() {
    auto &c = screen::canvas();
    c.fillRect(BOX_X - 4, BOX_Y - 4, BOX_W + 8, BOX_H + 8, theme::BG);
    c.fillRoundRect(BOX_X, BOX_Y, BOX_W, BOX_H, 8, theme::OFF);
    c.setFont(&fonts::Font0);
    c.setTextSize(3);
    c.setTextDatum(ML_DATUM);
    if (g_query.length()) {
        c.setTextColor(theme::WHITE);
        c.drawString(g_query + "_", BOX_X + 20, BOX_Y + BOX_H / 2);
    } else {
        c.setTextColor(theme::DIM);
        c.drawString("Type a name or catalogue number", BOX_X + 20, BOX_Y + BOX_H / 2);
    }
    screen::markDirty(BOX_X - 4, BOX_Y - 4, BOX_W + 8, BOX_H + 8);
}

void drawList() {
    auto &c = screen::canvas();
    c.fillRect(0, LIST_Y, 1280, ROWS * ROW_H, theme::BG);
    c.setFont(&fonts::Font0);
    if (g_all.empty()) {
        c.setTextSize(2);
        c.setTextDatum(TC_DATUM);
        c.setTextColor(theme::DIM);
        c.drawString("No satellites yet: they're fetched once the WiFi is up and the clock is set.", 640, LIST_Y + 40);
    } else if (g_shown.empty()) {
        c.setTextSize(2);
        c.setTextDatum(TC_DATUM);
        c.setTextColor(theme::DIM);
        c.drawString("No satellite matches. Overpass knows CelesTrak's brightest " + String(g_all.size()) + ".", 640,
                     LIST_Y + 40);
    }
    for (size_t r = 0; r < g_shown.size(); ++r) {
        const auto &e = g_all[g_shown[r]];
        const int y = LIST_Y + r * ROW_H;
        c.fillRoundRect(BOX_X, y + 3, BOX_W, ROW_H - 6, 6, theme::BTN);
        c.setTextDatum(ML_DATUM);
        c.setTextSize(3);
        c.setTextColor(theme::WHITE);
        c.drawString(e.name, BOX_X + 20, y + ROW_H / 2);
        c.setTextDatum(MR_DATUM);
        c.setTextSize(2);
        c.setTextColor(theme::GREY);
        c.drawString(String(e.norad), BOX_X + BOX_W - 20, y + ROW_H / 2);
    }
    screen::markDirty(0, LIST_Y, 1280, ROWS * ROW_H);
}

}  // namespace

#ifndef RELEASE_BUILD
void searchDevQuery(const char *q) { g_query = q; }  // ##R (development builds): a query typed in
#endif

void searchEnter() {
    catalogue::entries(g_all);
    match();
    screen::clear(theme::BG);
    ui::drawTitle("Find a satellite");
    ui::drawBackButton();
    drawBox();
    drawList();
    keyboard::draw();
    screen::markAllDirty();
    screen::flush();
}

SearchAction searchHandleTouch(int x, int y) {
    if (ui::hitBack(x, y)) return SearchAction::BACK;
    if (keyboard::contains(x, y)) {
        const keyboard::Result r = keyboard::handleTouch(x, y, g_query, MAX_QUERY);
        if (r == keyboard::Result::EDITED) {
            match();
            drawBox();
            drawList();
        } else if (r == keyboard::Result::SUBMIT && !g_shown.empty()) {
            g_chosen = g_all[g_shown[0]].norad;
            return SearchAction::OPEN;
        }
        keyboard::draw();
        screen::flush();
        return SearchAction::NONE;
    }
    if (y >= LIST_Y && y < LIST_Y + ROWS * ROW_H && x >= BOX_X && x < BOX_X + BOX_W) {
        const size_t r = (y - LIST_Y) / ROW_H;
        if (r < g_shown.size()) {
            g_chosen = g_all[g_shown[r]].norad;
            return SearchAction::OPEN;
        }
    }
    return SearchAction::NONE;
}

uint32_t searchChosen() { return g_chosen; }
