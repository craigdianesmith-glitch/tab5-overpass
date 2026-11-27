#include "ui/DetailScreen.h"

#include <M5Unified.h>

#include <memory>

#include "app/AppState.h"
#include "clock_zone.h"
#include "data/Catalogue.h"
#include "facts.h"
#include "passes.h"
#include "satellite.h"
#include "screen.h"
#include "ui/Theme.h"
#include "ui/TimeText.h"
#include "ui/Widgets.h"

namespace {

constexpr int LIVE_X = 40, ORBIT_X = 680, BLOCK_Y = 130, LINE_H = 40, LINES = 6;
constexpr int PASS_Y = BLOCK_Y + LINES * LINE_H + 40;
constexpr int VIEW_X = 860, VIEW_Y = 620, VIEW_W = 380, VIEW_H = 80;

std::unique_ptr<astro::Satellite> g_sat;
time_t g_shownSecond = 0;

int zoneNow() {
    const Location loc = AppState::location();
    return timeZoneAt(loc.lat, loc.lon);
}

const char *compass(float az) {
    static const char *const names[] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                        "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
    return names[(int)((az + 11.25f) / 22.5f) % 16];
}

void row(int x, int y, const char *label, const String &value, uint16_t colour = theme::WHITE) {
    auto &c = screen::canvas();
    c.setFont(&fonts::Font0);
    c.setTextDatum(TL_DATUM);
    c.setTextSize(2);
    c.setTextColor(theme::DIM);
    c.drawString(label, x, y + 6);
    c.setTextSize(3);
    c.setTextColor(colour);
    c.drawString(value, x + 220, y);
}

void drawLive() {
    auto &c = screen::canvas();
    c.fillRect(LIVE_X, BLOCK_Y, 600, LINES * LINE_H, theme::BG);
    const time_t now = time(nullptr);
    const double jd = astro::jdFromUnix((double)now);
    astro::Vec3 r, v;
    if (!g_sat || now < 1700000000 || !g_sat->at(jd, r, v)) {
        row(LIVE_X, BLOCK_Y, "Now", "unknown", theme::DIM);
    } else {
        const Location loc = AppState::location();
        const astro::Observer o{loc.lat, loc.lon, loc.altM};
        const astro::Look l = astro::look(o, jd, r, v);
        const bool lit = astro::sunlit(r, astro::sunPosition(jd));
        char text[64];
        snprintf(text, sizeof text, "%.0f km", astro::norm(r) - astro::kEarthRadiusKm);
        row(LIVE_X, BLOCK_Y, "Height", text);
        snprintf(text, sizeof text, "%.2f km/s", astro::norm(v));
        row(LIVE_X, BLOCK_Y + LINE_H, "Speed", text);
        snprintf(text, sizeof text, "%.0f km", l.rangeKm);
        row(LIVE_X, BLOCK_Y + 2 * LINE_H, "Distance", text);
        snprintf(text, sizeof text, "%s, %.0f deg %s", compass(l.azDeg), fabs(l.elDeg), l.elDeg >= 0 ? "up" : "below");
        row(LIVE_X, BLOCK_Y + 3 * LINE_H, "Direction", text, l.elDeg >= 0 ? theme::ON : theme::WHITE);
        row(LIVE_X, BLOCK_Y + 4 * LINE_H, "Light", lit ? "in sunlight" : "in Earth's shadow");
        // Where it is over the Earth (the point below it).
        const astro::Vec3 e = astro::temeToEcef(r, jd);
        const double lat = atan2(e.z, sqrt(e.x * e.x + e.y * e.y)) / astro::kDeg;
        const double lon = atan2(e.y, e.x) / astro::kDeg;
        snprintf(text, sizeof text, "%.1f %c, %.1f %c", fabs(lat), lat >= 0 ? 'N' : 'S', fabs(lon), lon >= 0 ? 'E' : 'W');
        row(LIVE_X, BLOCK_Y + 5 * LINE_H, "Over", text);
    }
    screen::markDirty(LIVE_X, BLOCK_Y, 600, LINES * LINE_H);
    g_shownSecond = now;
}

void drawOrbit() {
    auto &c = screen::canvas();
    c.fillRect(ORBIT_X, BLOCK_Y, 600, LINES * LINE_H, theme::BG);
    char text[64];
    snprintf(text, sizeof text, "%.1f deg", g_sat->inclinationDeg());
    row(ORBIT_X, BLOCK_Y, "Inclination", text);
    snprintf(text, sizeof text, "%.1f min", g_sat->periodMinutes());
    row(ORBIT_X, BLOCK_Y + LINE_H, "Period", text);
    snprintf(text, sizeof text, "%.0f to %.0f km", g_sat->perigeeKm(), g_sat->apogeeKm());
    row(ORBIT_X, BLOCK_Y + 2 * LINE_H, "Height range", text);
    snprintf(text, sizeof text, "%.5f", g_sat->eccentricity());
    row(ORBIT_X, BLOCK_Y + 3 * LINE_H, "Eccentricity", text);
    // The elements' age: amber past 3 days, red past 7 (DESIGN.md 5.1).
    const double ageDays = astro::jdFromUnix((double)time(nullptr)) - g_sat->epochJd();
    snprintf(text, sizeof text, "%.1f days old", ageDays);
    row(ORBIT_X, BLOCK_Y + 4 * LINE_H, "Elements", text,
        ageDays > 7 ? theme::ERROR : ageDays > 3 ? theme::AMBER : theme::WHITE);
    row(ORBIT_X, BLOCK_Y + 5 * LINE_H, "Designator", String(g_sat->intlDesignator().c_str()));
    screen::markDirty(ORBIT_X, BLOCK_Y, 600, LINES * LINE_H);
}

String passWords(const astro::Pass &p, int zone) {
    const time_t a = (time_t)llround(astro::unixFromJd(p.visible ? p.visStartJd : p.aosJd));
    char text[160];
    snprintf(text, sizeof text, "%s %s, %s to %s, highest %.0f deg", timetext::date(a, zone).c_str(),
             timetext::clock(a, zone, false).c_str(), compass(p.visible ? p.visStartAz : p.aosAz),
             compass(p.visible ? p.visEndAz : p.losAz), p.maxEl);
    return text;
}

void drawPasses() {
    auto &c = screen::canvas();
    c.fillRect(LIVE_X, PASS_Y, 800, 130, theme::BG);
    const time_t now = time(nullptr);
    c.setFont(&fonts::Font0);
    c.setTextDatum(TL_DATUM);
    if (now < 1700000000) {
        c.setTextSize(2);
        c.setTextColor(theme::DIM);
        c.drawString("Passes: waiting for the clock to be set", LIVE_X, PASS_Y);
        screen::markDirty(LIVE_X, PASS_Y, 800, 130);
        return;
    }
    const Location loc = AppState::location();
    const astro::Observer o{loc.lat, loc.lon, loc.altM};
    const double j0 = astro::jdFromUnix((double)now);
    astro::PassSettings set;
    set.keepTrack = false;
    const auto passes = astro::findPasses(*g_sat, o, j0, j0 + 2.0, set);
    const int zone = zoneNow();
    const astro::Pass *next = passes.empty() ? nullptr : &passes.front();
    const astro::Pass *seen = nullptr;
    for (const auto &p : passes)
        if (p.visible) { seen = &p; break; }
    c.setTextSize(2);
    c.setTextColor(theme::DIM);
    c.drawString("NEXT PASS", LIVE_X, PASS_Y);
    c.drawString("NEXT VISIBLE PASS", LIVE_X, PASS_Y + 64);
    c.setTextSize(3);
    c.setTextColor(next ? theme::WHITE : theme::DIM);
    c.drawString(next ? passWords(*next, zone) : String("none in the next 48 hours"), LIVE_X, PASS_Y + 22);
    c.setTextColor(seen ? theme::ON : theme::DIM);
    c.drawString(seen ? passWords(*seen, zone) : String("none in the next 48 hours"), LIVE_X, PASS_Y + 86);
    screen::markDirty(LIVE_X, PASS_Y, 800, 130);
}

// What it is (DESIGN.md 7.3, the offline facts pack from Wikidata, lib/facts): like overhead's
// aircraft details. Only what Wikidata holds; nothing when it holds nothing.
constexpr int FACTS_Y = PASS_Y + 140, FACTS_W = 800, FACTS_LINE = 24;

String longDate(const char *iso) {
    static const char *const months[] = {"January", "February", "March", "April", "May", "June", "July",
                                         "August", "September", "October", "November", "December"};
    const String s(iso);
    if (s.length() >= 10) return String(s.substring(8, 10).toInt()) + " " + months[(s.substring(5, 7).toInt() + 11) % 12] + " " + s.substring(0, 4);
    if (s.length() >= 7) return String(months[(s.substring(5, 7).toInt() + 11) % 12]) + " " + s.substring(0, 4);
    return s;
}

String sizeWords(const facts::Facts &f) {
    char t[96] = "";
    String mass;
    if (f.massKg >= 1000) mass = String(f.massKg / 1000.0f, f.massKg >= 100000 ? 0 : 1) + " tonnes";
    else if (f.massKg > 0) mass = String((int)lroundf(f.massKg)) + " kg";
    if (f.lengthM > 0 && (f.widthM > 0 || f.diameterM > 0))
        snprintf(t, sizeof t, "%.1f by %.1f m", f.lengthM, f.widthM > 0 ? f.widthM : f.diameterM);
    else if (f.lengthM > 0) snprintf(t, sizeof t, "%.1f m long", f.lengthM);
    else if (f.diameterM > 0) snprintf(t, sizeof t, "%.1f m across", f.diameterM);
    String s(t);
    if (mass.length()) s = s.length() ? s + ", " + mass : mass;
    return s;
}

void drawFacts() {
    const facts::Facts *f = facts::find(g_sat->norad());
    if (!f) return;
    auto &c = screen::canvas();
    c.fillRect(LIVE_X, FACTS_Y, FACTS_W, 720 - FACTS_Y, theme::BG);
    c.setFont(&fonts::Font0);
    c.setTextDatum(TL_DATUM);
    int y = FACTS_Y;
    auto line = [&](const String &text, uint16_t colour, int size) {
        if (!text.length() || y > 720 - FACTS_LINE) return;
        c.setTextSize(size);
        c.setTextColor(colour);
        String t = text;
        const int max = FACTS_W / (6 * size);
        if ((int)t.length() > max) t = t.substring(0, max - 3) + "...";
        c.drawString(t, LIVE_X, y);
        y += FACTS_LINE;
    };
    c.setTextSize(2);
    c.setTextColor(theme::DIM);
    c.drawString("ABOUT IT", LIVE_X, y);
    y += 22;
    String what = f->description;
    if (what.length()) what[0] = toupper(what[0]);
    line(what, theme::WHITE, 2);
    String who = f->operatorName;
    if (f->country[0]) who = who.length() ? who + " (" + f->country + ")" : String(f->country);
    line(who.length() ? "Run by " + who : String(""), theme::GREY, 2);
    if (f->launchDate[0] && strcmp(f->kind, "rocket body") != 0) {
        String l = "Launched " + longDate(f->launchDate);
        if (f->launchVehicle[0]) l += " on a " + String(f->launchVehicle);
        // The site only when the line has room for it.
        if (f->launchSite[0] && (int)(l.length() + 6 + strlen(f->launchSite)) <= FACTS_W / 12) l += " from " + String(f->launchSite);
        line(l, theme::GREY, 2);
    }
    line(sizeWords(*f), theme::GREY, 2);
    line(f->storyLine, theme::AMBER, 2);
    screen::markDirty(LIVE_X, FACTS_Y, FACTS_W, 720 - FACTS_Y);
}

void drawViewButton() {
    auto &c = screen::canvas();
    c.fillRoundRect(VIEW_X, VIEW_Y, VIEW_W, VIEW_H, 10, theme::KNOB);
    c.setFont(&fonts::Font0);
    c.setTextSize(3);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString("Satellite's view", VIEW_X + VIEW_W / 2, VIEW_Y + VIEW_H / 2);
    screen::markDirty(VIEW_X, VIEW_Y, VIEW_W, VIEW_H);
}

}  // namespace

bool detailEnter(uint32_t norad) {
    g_sat = catalogue::satellite(norad);
    if (!g_sat) return false;
    screen::clear(theme::BG);
    char sub[96];
    const facts::Facts *f = facts::find(norad);
    if (f && f->kind[0]) snprintf(sub, sizeof sub, "NORAD %u, %s", (unsigned)norad, f->kind);
    else snprintf(sub, sizeof sub, "NORAD %u", (unsigned)norad);
    ui::drawTitle(g_sat->name().c_str(), sub);
    ui::drawBackButton();
    drawLive();
    drawOrbit();
    drawPasses();
    drawFacts();
    drawViewButton();
    screen::markAllDirty();
    screen::flush();
    return true;
}

void detailTick() {
    if (g_sat && time(nullptr) != g_shownSecond) {
        drawLive();
        screen::flush();
    }
}

DetailAction detailHandleTouch(int x, int y) {
    if (ui::hitBack(x, y)) return DetailAction::BACK;
    if (ui::inside(x, y, VIEW_X, VIEW_Y, VIEW_W, VIEW_H)) return DetailAction::OPEN_VIEW;
    return DetailAction::NONE;
}

uint32_t detailNorad() { return g_sat ? g_sat->norad() : 0; }
