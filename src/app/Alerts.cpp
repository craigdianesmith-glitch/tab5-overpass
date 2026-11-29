#include "app/Alerts.h"

#include <M5Unified.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "app/AppState.h"
#include "astro.h"
#include "clock_zone.h"
#include "overpass_config.h"
#include "screen.h"
#include "ui/Theme.h"
#include "ui/TimeText.h"

namespace passalerts {
namespace {

// The banner: across the top bar, clear of the title's start on the left and of the buttons on
// the right (Back at x 1140, home's search lens at 1144), and above everything the sky dome
// draws into its pages (the panel from y 66, the dome from 92), so it survives the dome's
// frames.
constexpr int BANNER_X = 440, BANNER_Y = 4, BANNER_W = 692, BANNER_H = 58;
constexpr uint32_t BANNER_MS = 20000;
constexpr uint32_t CHECK_MS = 1000;
constexpr uint16_t BANNER_BG = theme::rgb(0x1a, 0x26, 0x34);

// Chime, Rise, Sputnik (the boot's), in alerts::Sound's order.
constexpr int kSounds = 3;
int16_t *g_sound[kSounds] = {nullptr, nullptr, nullptr};
size_t g_soundLen[kSounds] = {0, 0, 0};
bool g_speakerOk = false;

alerts::Schedule g_schedule;
uint32_t g_builtVersion = UINT32_MAX;
uint8_t g_builtLeads = 0xFF;
float g_builtMaxMag = NAN;
uint32_t g_lastCheckMs = 0;

bool g_bannerUp = false;
uint32_t g_bannerMs = 0;
char g_line1[64] = "", g_line2[96] = "";
bool g_bannerRise = false;
uint32_t g_norad = 0;
double g_aosJd = 0;

const char *compass(float az) {
    static const char *const names[] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                        "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
    if (!(az >= 0)) az = 0;
    return names[(int)((az + 11.25f) / 22.5f) % 16];
}

int zoneNow() {
    const Location loc = AppState::location();
    return timeZoneAt(loc.lat, loc.lon);
}

const PassRow *findRow(const PassTable &t, uint32_t norad, double aosJd, double within) {
    const PassRow *best = nullptr;
    for (const auto &r : t.rows)
        if (r.norad == norad && fabs(r.aosJd - aosJd) < within && (!best || fabs(r.aosJd - aosJd) < fabs(best->aosJd - aosJd)))
            best = &r;
    return best;
}

void rebuild(const PassTable *table, uint8_t leads, float maxMag, double nowJd) {
    std::vector<alerts::Candidate> cs;
    if (table) {
        cs.reserve(table->rows.size());
        for (const auto &r : table->rows) {
            alerts::Candidate c;
            c.norad = r.norad;
            c.aosJd = r.aosJd;
            c.visStartJd = r.visStartJd;
            c.visEndJd = r.visEndJd;
            c.peakMag = r.peakMag;
            c.visible = r.visible;
            c.favourite = isFavouriteSatellite(r.norad);
            cs.push_back(c);
        }
    }
    g_schedule.rebuild(cs, leads, maxMag, nowJd);
    Serial.printf("[alerts] schedule: %u alerts waiting (leads %s%s%s%s, mag <= %.1f or a favourite)\n",
                  (unsigned)g_schedule.waiting(), leads & alerts::kLead15 ? "15 " : "", leads & alerts::kLead5 ? "5 " : "",
                  leads & alerts::kLead1 ? "1 " : "", leads & alerts::kLeadRise ? "rise" : "", maxMag);
}

// Text with '^' for a degree sign (Font0 has none that UTF-8 reaches): a small ring drawn there.
void drawDegText(M5Canvas &c, const char *text, int x, int y, int size, uint16_t colour) {
    char part[96];
    const char *p = text;
    while (*p) {
        const char *q = strchr(p, '^');
        const size_t n = q ? (size_t)(q - p) : strlen(p);
        memcpy(part, p, std::min(n, sizeof part - 1));
        part[std::min(n, sizeof part - 1)] = 0;
        c.drawString(part, x, y);
        x += c.textWidth(part);
        if (!q) break;
        c.drawCircle(x + size + 1, y + size + 1, size, colour);
        x += 2 * size + 4;
        p = q + 1;
    }
}

bool drawBanner(M5Canvas &c) {
    if (!g_bannerUp) return false;
    const uint16_t accent = g_bannerRise ? theme::ON : theme::AMBER;
    c.setClipRect(BANNER_X, BANNER_Y, BANNER_W, BANNER_H);
    c.fillRoundRect(BANNER_X, BANNER_Y, BANNER_W, BANNER_H, 10, BANNER_BG);
    c.drawRoundRect(BANNER_X, BANNER_Y, BANNER_W, BANNER_H, 10, accent);
    c.fillRoundRect(BANNER_X + 10, BANNER_Y + 9, 8, BANNER_H - 18, 4, accent);
    c.setFont(&fonts::Font0);
    c.setTextDatum(TL_DATUM);
    c.setTextSize(3);
    c.setTextColor(theme::WHITE);
    c.drawString(g_line1, BANNER_X + 30, BANNER_Y + 6);
    c.setTextSize(2);
    c.setTextColor(theme::GREY);
    drawDegText(c, g_line2, BANNER_X + 30, BANNER_Y + 36, 2, theme::GREY);
    // What a tap does, on the right where line 1 leaves room.
    const char *hint = "Tap: its sky";
    c.setTextColor(theme::DIM);
    const int hw = c.textWidth(hint);
    c.setTextSize(3);
    const int l1 = c.textWidth(g_line1);
    c.setTextSize(2);
    if (BANNER_X + 30 + l1 + 24 + hw < BANNER_X + BANNER_W - 16) {
        c.setTextDatum(TR_DATUM);
        c.drawString(hint, BANNER_X + BANNER_W - 16, BANNER_Y + 10);
    }
    c.clearClipRect();
    return true;
}

void bannerShow(bool globeUp) {
    g_bannerUp = true;
    g_bannerMs = millis();
    screen::setOverlay(drawBanner, BANNER_X, BANNER_Y, BANNER_W, BANNER_H);
    // The globe draws it into its next frame (screen::paintOverlay()); every other screen's
    // canvas is pushed with it painted over.
    if (!globeUp) {
        screen::markDirty(BANNER_X, BANNER_Y, BANNER_W, BANNER_H);
        screen::flush();
    }
}

// The banner's two lines for an alert.
void compose(const alerts::Entry &e, const PassRow *row, double nowJd) {
    const char *name = row ? row->name : "A satellite";
    if (e.lead == alerts::kLeadRise) {
        snprintf(g_line1, sizeof g_line1, "%s - up now", name);
    } else {
        const int mins = std::max(1, (int)lround((e.visStartJd - nowJd) * 1440.0));
        snprintf(g_line1, sizeof g_line1, "%s in %d min", name, mins);
    }
    if (!row) {
        g_line2[0] = 0;
        return;
    }
    // Rising, or coming out of the Earth's shadow already up.
    const bool rising = fabs(row->visStartJd - row->aosJd) * 86400.0 < 60.0;
    char mag[24] = "";
    if (!std::isnan(row->peakMag)) snprintf(mag, sizeof mag, ", mag %s%.1f", row->magApprox ? "~" : "", row->peakMag);
    const char *verb = e.lead == alerts::kLeadRise ? (rising ? "rising in the" : "appearing in the")
                                                   : (rising ? "rising in the" : "appears in the");
    snprintf(g_line2, sizeof g_line2, "%s %s, max %.0f^%s", verb, compass(row->visStartAz), row->maxEl, mag);
}

bool quietNow(const AlertPrefs &p, time_t now) {
    struct tm tm;
    const char *zoneName;
    timeZoneLocal(now, zoneNow(), tm, zoneName);
    return alerts::quietAt(tm.tm_hour * 60 + tm.tm_min, p.quiet, p.quietFrom * 60, p.quietUntil * 60);
}

void play(alerts::Sound s, uint8_t volumePct) {
    const int i = (int)s;
    if (!g_speakerOk || !g_sound[i]) return;
    M5.Speaker.setVolume((uint8_t)(volumePct * 255 / 100));
    // Channel 0, any sound playing there cut: queued, played by the speaker's task.
    M5.Speaker.playRaw(g_sound[i], g_soundLen[i], alerts::kSoundRate, false, 1, 0, true);
}

const char *whereName(alerts::Where w) {
    switch (w) {
    case alerts::Where::Home: return "home";
    case alerts::Where::Globe: return "a globe";
    case alerts::Where::Dome: return "the sky dome";
    default: return "a busy screen";
    }
}

}  // namespace

void begin() {
    // The Tab5's speaker: M5Unified sets it up for the ES8388 codec and the amplifier's enable
    // (through the IO expander) in M5.begin(), but starts it only here. Its task on core 1, the
    // UI's: it waits on the I2S DMA, never spins, and core 0 keeps the net and predictor tasks.
    auto cfg = M5.Speaker.config();
    cfg.task_pinned_core = 1;
    M5.Speaker.config(cfg);
    g_speakerOk = M5.Speaker.begin();
    const uint32_t t0 = millis();
    for (int i = 0; i < kSounds; ++i) {
        const alerts::Sound s = (alerts::Sound)i;
        const size_t n = alerts::soundSamples(s, alerts::kSoundRate);
        g_sound[i] = (int16_t *)heap_caps_malloc(n * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!g_sound[i]) continue;
        alerts::synthSound(s, g_sound[i], n, alerts::kSoundRate);
        g_soundLen[i] = n;
    }
    Serial.printf("[alerts] speaker %s; sounds made in %u ms (chime %u, rise %u, sputnik %u samples at %d Hz)\n",
                  g_speakerOk ? "started" : "FAILED to start", (unsigned)(millis() - t0), (unsigned)g_soundLen[0],
                  (unsigned)g_soundLen[1], (unsigned)g_soundLen[2], alerts::kSoundRate);
}

bool playStartup() {
    // The alerts' own rules: muted, or in quiet hours, no sound. Before the clock is set (most
    // boots: NTP comes after the splash) quiet hours can't be told and the sound plays.
    const AlertPrefs prefs = AppState::alertPrefs();
    const time_t now = time(nullptr);
    const char *why = prefs.mute ? "the alerts are muted"
                      : now > 1700000000 && quietNow(prefs, now) ? "quiet hours"
                      : !g_speakerOk ? "no speaker"
                      : !g_sound[(int)alerts::Sound::Sputnik] ? "no room for it"
                                                               : nullptr;
    Serial.printf("[alerts] boot sound: %s\n", why ? why : "played");
    if (why) return false;
    play(alerts::Sound::Sputnik, prefs.volumePct);
    return true;
}

bool speakerOk() { return g_speakerOk; }

Want tick(const Context &ctx) {
    if (g_bannerUp && millis() - g_bannerMs >= BANNER_MS) bannerDown(ctx.globeUp);
    if (millis() - g_lastCheckMs < CHECK_MS) return Want::NONE;
    g_lastCheckMs = millis();
    const time_t now = time(nullptr);
    if (now < 1700000000) return Want::NONE;  // no clock yet
    const double jd = astro::jdFromUnix((double)now);

    // A new table, or the settings changed: the schedule made again (what has fired stays fired).
    const uint32_t version = AppState::passesVersion();
    const AlertPrefs prefs = AppState::alertPrefs();
    const float maxMag = AppState::maxMagnitude();
    const auto table = AppState::passes();
    if (version != g_builtVersion || prefs.leads != g_builtLeads || maxMag != g_builtMaxMag) {
        g_builtVersion = version;
        g_builtLeads = prefs.leads;
        g_builtMaxMag = maxMag;
        rebuild(table.get(), prefs.leads, maxMag, jd);
    }

    alerts::Entry e;
    if (!g_schedule.due(jd, e)) return Want::NONE;
    const PassRow *row = table ? findRow(*table, e.norad, e.aosJd, 2.0 / 86400) : nullptr;
    g_norad = e.norad;
    g_aosJd = e.aosJd;
    compose(e, row, jd);
    g_bannerRise = e.lead == alerts::kLeadRise;

    const bool quiet = quietNow(prefs, now);
    const char *sound = prefs.mute ? "muted" : quiet ? "quiet hours" : !g_speakerOk ? "no speaker" : "sound played";
    if (!prefs.mute && !quiet) play(g_bannerRise ? alerts::Sound::Rise : alerts::Sound::Chime, prefs.volumePct);
    bannerShow(ctx.globeUp);

    alerts::Idle idle;
    idle.where = ctx.where;
    idle.touching = ctx.touching;
    idle.msSinceTouch = ctx.msSinceTouch;
    idle.domeIsThisPass = ctx.domeNorad == e.norad && fabs(ctx.domeAosJd - e.aosJd) < 2.0 / 86400;
    const alerts::Auto a = alerts::autoSkyView(prefs.skyView, g_bannerRise, idle);
    const char *view = !prefs.skyView               ? "sky view off"
                       : a == alerts::Auto::OpenDome ? "opening its sky dome"
                       : a == alerts::Auto::GoLive   ? "its dome to Live"
                                                     : "the Tab5 busy: banner only";
    Serial.printf("[alerts] %s%s: \"%s\" / \"%s\" (lead %d min); %s; on %s, touched %u s ago: %s\n",
                  e.synthetic ? "(##J) " : "", g_bannerRise ? "rise" : "lead", g_line1, g_line2,
                  alerts::leadMinutes(e.lead), sound, whereName(ctx.where), (unsigned)(ctx.msSinceTouch / 1000), view);
    if (a == alerts::Auto::OpenDome) return Want::OPEN_DOME;
    if (a == alerts::Auto::GoLive) return Want::GO_LIVE;
    return Want::NONE;
}

uint32_t passNorad() { return g_norad; }

double passAos() {
    // The table may have been made again since: the same pass in it now (moved a second or two).
    const auto table = AppState::passes();
    const PassRow *row = table ? findRow(*table, g_norad, g_aosJd, 5.0 / 1440) : nullptr;
    return row ? row->aosJd : g_aosJd;
}

bool bannerUp() { return g_bannerUp; }

bool bannerHit(int x, int y) {
    return g_bannerUp && x >= BANNER_X && x < BANNER_X + BANNER_W && y >= BANNER_Y && y < BANNER_Y + BANNER_H;
}

void bannerDown(bool globeUp) {
    if (!g_bannerUp) return;
    g_bannerUp = false;
    screen::setOverlay(nullptr, 0, 0, 0, 0);
    // The canvas holds the screen alone (screen.h): pushing the banner's region puts it back.
    // The globe's next frame draws over it (its page memory was told).
    if (!globeUp) {
        screen::markDirty(BANNER_X, BANNER_Y, BANNER_W, BANNER_H);
        screen::flush();
    }
}

void withBannerInCanvas(void (*fn)()) {
    auto &c = screen::canvas();
    uint16_t *px = (uint16_t *)c.getBuffer();
    std::vector<uint16_t> keep;
    if (g_bannerUp && px) {
        keep.resize((size_t)BANNER_W * BANNER_H);
        for (int r = 0; r < BANNER_H; ++r)
            memcpy(&keep[(size_t)r * BANNER_W], px + (size_t)(BANNER_Y + r) * c.width() + BANNER_X, BANNER_W * 2);
        const lgfx::IFont *font = c.getFont();
        lgfx::TextStyle style = c.getTextStyle();
        drawBanner(c);
        c.setFont(font);
        c.setTextStyle(style);
    }
    fn();
    if (!keep.empty())
        for (int r = 0; r < BANNER_H; ++r)
            memcpy(px + (size_t)(BANNER_Y + r) * c.width() + BANNER_X, &keep[(size_t)r * BANNER_W], BANNER_W * 2);
}

void playTest(alerts::Sound s) { play(s, AppState::alertPrefs().volumePct); }

String status() {
    const alerts::Entry *e = g_schedule.next();
    const size_t n = g_schedule.waiting();
    if (!e) return n == 0 && g_builtVersion == UINT32_MAX ? String("Waiting for the clock and the passes")
                                                          : String("No alerts in the next 48 hours");
    const auto table = AppState::passes();
    const PassRow *row = table ? findRow(*table, e->norad, e->aosJd, 2.0 / 86400) : nullptr;
    const String at = timetext::clock((time_t)llround(astro::unixFromJd(e->fireJd)), zoneNow(), false);
    char t[128];
    const int lead = alerts::leadMinutes(e->lead);
    snprintf(t, sizeof t, "%u waiting. Next: %s at %s, %s", (unsigned)n, row ? row->name : "a satellite", at.c_str(),
             lead ? (String(lead) + " min before").c_str() : "as it rises");
    return String(t);
}

#ifndef RELEASE_BUILD
void devSynthetic() {
    const auto table = AppState::passes();
    const time_t now = time(nullptr);
    if (!table || now < 1700000000) {
        Serial.println("[alerts] ##J: no pass table or no clock yet");
        return;
    }
    const double jd = astro::jdFromUnix((double)now);
    const PassRow *pick = nullptr;
    for (const auto &r : table->rows)
        if (r.visible && r.visStartJd > jd) {
            pick = &r;
            break;
        }
    if (!pick) {
        Serial.println("[alerts] ##J: no visible pass to come in the table");
        return;
    }
    alerts::Candidate c;
    c.norad = pick->norad;
    c.aosJd = pick->aosJd;
    c.visStartJd = pick->visStartJd;
    c.visEndJd = pick->visEndJd;
    c.peakMag = pick->peakMag;
    c.visible = true;
    g_schedule.addSynthetic(c, jd + 70.0 / 86400, alerts::kLead1 | alerts::kLeadRise, jd);
    Serial.printf("[alerts] ##J: a synthetic pass of %s (its real one at %s): the 1-minute alert in 10 s, the rise in "
                  "70 s\n",
                  pick->name, timetext::clock(now + (time_t)llround((pick->visStartJd - jd) * 86400), zoneNow(), false).c_str());
}

void devList() {
    const auto table = AppState::passes();
    const int zone = zoneNow();
    Serial.printf("[alerts] %u waiting:\n", (unsigned)g_schedule.waiting());
    int shown = 0;
    for (const auto &e : g_schedule.entries()) {
        if (g_schedule.fired(e.key)) continue;
        const PassRow *row = table ? findRow(*table, e.norad, e.aosJd, 2.0 / 86400) : nullptr;
        Serial.printf("[alerts]   %s  %-24s %s%s\n",
                      timetext::clock((time_t)llround(astro::unixFromJd(e.fireJd)), zone).c_str(), row ? row->name : "?",
                      e.lead == alerts::kLeadRise ? "rise" : (String(alerts::leadMinutes(e.lead)) + " min").c_str(),
                      e.synthetic ? " (##J)" : "");
        if (++shown == 30) break;
    }
}
#endif

}  // namespace passalerts
