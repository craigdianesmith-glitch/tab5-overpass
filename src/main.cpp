// Overpass: visible satellite passes on the M5Stack Tab5 (docs/DESIGN.md).
//
// Boot and the screen router. The boot order is overhead's setup() (TLS in
// PSRAM, the C6's SDIO pins, M5.begin, the canvas, settings, WiFi begun
// without blocking and waited on behind the splash, the net task on core 0);
// the routing is overhead's pattern - one enum, each screen's free functions
// returning an action - written small.
#include <LittleFS.h>
#include <M5Unified.h>
#include <WiFi.h>
#include <esp32-hal-hosted.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>

#include "app/Alerts.h"
#include "app/AppState.h"
#include "passes.h"
#include "fast_orbit.h"
#include "data/Catalogue.h"
#include "data/CloudData.h"
#include "data/EarthData.h"
#include "app/Settings.h"
#include "bortle_map.h"
#include "clock_zone.h"
#include "geocode.h"
#include "location_screen.h"
#include "data/Predictor.h"
#include "net/NetTask.h"
#include "overhead_shared_config.h"
#include "overpass_config.h"
#include "screen.h"
#include "ui/AlertsScreen.h"
#include "ui/CreditsScreen.h"
#include "ui/DetailScreen.h"
#include "ui/GlobeScreen.h"
#include "ui/SkyDomeScreen.h"
#include "ui/PassListScreen.h"
#include "ui/SearchScreen.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/SettingsScreen.h"
#include "ui/Splash.h"
#include "wifi_watch.h"
#include "wifi_screen.h"

// A development build may join a network of the developer's own from an
// untracked include/secrets.h (see include/secrets.h.example). A released
// image never reads it, and a build without it opens the WiFi screen.
#if !defined(RELEASE_BUILD) && __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
#endif

namespace {

enum class Screen { HOME, SETTINGS, WIFI, LOCATION, SEARCH, DETAIL, VIEW, DOME, CREDITS, ALERTS };
Screen g_screen = Screen::HOME;
// Where the WiFi screen's Back goes: Settings, or home when it was put up at
// boot for want of a network.
Screen g_wifiReturnTo = Screen::SETTINGS;

int g_rotation = 3;  // 3 normal, 1 the Tab5 turned end for end
constexpr float ROTATION_THRESHOLD = 0.5f;

// The example's placeholder is no more usable than an empty string.
bool credentialsUnset(const String &ssid) { return ssid.length() == 0 || ssid == "your-ssid"; }

// mbedTLS's buffers in PSRAM, falling back to internal RAM: internal RAM is
// what the WiFi needs. As overhead.
void *tlsCalloc(size_t n, size_t size) {
    void *p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p != nullptr ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
void tlsFree(void *p) { heap_caps_free(p); }

// The WiFi screen's join worked: kept in NVS and given to the net task.
void onWifiSaved(const String &ssid, const String &pass) {
    saveWifi(ssid, pass);
    AppState::setCredentials(ssid, pass);
}

bool wifiUp() { return WiFi.status() == WL_CONNECTED; }

void goHome() {
    g_screen = Screen::HOME;
    passListEnter();
}

void goSettings() {
    g_screen = Screen::SETTINGS;
    settingsEnter();
}

// A new location (the Location screen, or the soak's ##W walk): its sky's class from the light
// map, replacing any set by hand; both saved; the predictor sees the new location's version and
// works the passes out again.
void applyLocation(double lat, double lon, double altM, const String &label) {
    const uint8_t bortle = (uint8_t)lightmap::bortleAt(lat, lon);
    saveBortle(bortle, true);
    AppState::setBortle(bortle, true);
    saveLocation(lat, lon, altM, label);
    AppState::setLocation({lat, lon, altM, label});
    Serial.printf("[settings] location set, near %.1f, %.1f, Bortle %u\n", lat, lon, bortle);
}

// When the screen was last touched, for the WiFi watchdog's restart: see
// checkWatchdogRestart().
uint32_t g_lastTouchMs = 0;

// The watchdog's restart shown for what it is (overhead's showRestarting()): a
// word saying why, held long enough to read, then the screen dark before the
// C6's power is cut - not the panel losing its picture part way through a
// frame. The page-flipping screens closed first, so the canvas is the
// screen's again.
void showRestarting() {
    if (g_screen == Screen::VIEW) globeLeave();
    if (g_screen == Screen::DOME) skyDomeLeave();
    auto &canvas = screen::canvas();
    const char *text = "Restarting to bring the WiFi back";
    canvas.setFont(&fonts::Font0);
    canvas.setTextSize(3);
    int w = canvas.textWidth(text) + 56, h = 64;
    int x = (canvas.width() - w) / 2, y = (canvas.height() - h) / 2;
    canvas.fillRoundRect(x, y, w, h, 10, M5.Display.color565(10, 10, 16));
    canvas.setTextColor(M5.Display.color565(210, 206, 220));
    canvas.setTextDatum(MC_DATUM);
    canvas.drawString(text, canvas.width() / 2, canvas.height() / 2);
    canvas.setTextDatum(TL_DATUM);
    canvas.setTextSize(1);
    screen::markDirty(x, y, w, h);
    screen::flush();
    delay(1500);
    M5.Display.setBrightness(0);
}

// The WiFi watchdog's restart (wifi_watch.h), once it has asked for one, at
// the time it costs least: overhead's checkWatchdogRestart(), with Overpass's
// waits. Asked again every pass until then (a volatile read), and said once
// for each reason it waits.
//
// Wanted now - the WiFi down and nothing else having mended it - it waits
// only while the WiFi screen is open, where the user is mending it, and for a
// minute after any touch, for whatever was being typed or tapped through.
// Wanted at a quiet moment instead - the WiFi working, a request to the C6
// unanswered earlier - it waits for the device to be left alone: ten minutes
// untouched, and not while a pass is being watched (the globe or the sky
// dome on the screen).
void checkWatchdogRestart() {
    static const char *saidHeld = nullptr;
    const wifiwatch::Restart kind = wifiwatch::restartWanted();
    if (kind == wifiwatch::Restart::NONE) {
        saidHeld = nullptr;
        return;
    }
    const bool now = kind == wifiwatch::Restart::NOW;
    const uint32_t untouchedMs = millis() - g_lastTouchMs;
    const char *held = nullptr;
    if (g_screen == Screen::WIFI) {
        held = "the WiFi screen is open";
    } else if (untouchedMs < (now ? 60000u : 10u * 60000u)) {
        held = "the screen was touched lately";
    } else if (!now && (g_screen == Screen::VIEW || g_screen == Screen::DOME)) {
        held = "a pass is being watched";
    }
    if (held != nullptr) {
        if (held != saidHeld) {
            saidHeld = held;
            Serial.printf("[wifi] watchdog: the restart waits - %s\n", held);
        }
        return;
    }
    showRestarting();
    wifiwatch::restartNow();
}

void openWifi(Screen returnTo, const String &notice = "") {
    if (returnTo == Screen::SETTINGS && wifiwatch::restartBeforeWifiScreen()) {
        // A request to the C6 went unanswered earlier, and the watchdog wants
        // a restart for it: its late answer, or any since, could be taken by
        // the screen's own requests - its scan's records are copied through a
        // pointer, which in the wrong answer is nothing. So the restart comes
        // first, and the boot after it opens the screen: see setup().
        Serial.println("[wifi] watchdog: restarting before the WiFi screen opens, its answers from the C6 "
                       "perhaps out of step; the screen opens after");
        showRestarting();
        wifiwatch::restartNow(true);
    }
    // Claimed before the screen's first request: the net task, holding its
    // turn at the radio, looks at this and stands down (wifi_watch.h).
    AppState::setUiOwnsWifi(true);
    g_wifiReturnTo = returnTo;
    g_screen = Screen::WIFI;
    wifiScreenEnter(notice);
}

void leaveWifi() {
    AppState::setUiOwnsWifi(false);
    if (g_wifiReturnTo == Screen::HOME) {
        goHome();
    } else {
        goSettings();
    }
}

void openSearch() {
    g_screen = Screen::SEARCH;
    searchEnter();
}

// Where Back on a satellite's details goes: home or the search, whichever opened it.
Screen g_detailFrom = Screen::HOME;

void openDetail(uint32_t norad) {
    if (detailEnter(norad)) {
        g_screen = Screen::DETAIL;
    } else if (g_detailFrom == Screen::SEARCH) {
        openSearch();
    } else {
        goHome();
    }
}

// The sky dome at a pass's time (DESIGN.md 7.2, 7.7); its satellite's details come back to it.
uint32_t g_domeNorad = 0;
double g_domeAos = 0;
void openDome(uint32_t norad, double aosJd) {
    g_domeNorad = norad;
    g_domeAos = aosJd;
    if (skyDomeEnter(norad, aosJd)) {
        g_screen = Screen::DOME;
    } else {
        g_detailFrom = Screen::HOME;
        openDetail(norad);
    }
}

// The satellite's view and the view from outside (the globe, DESIGN.md 7.4).
void openView() {
    if (globeEnter(detailNorad())) {
        g_screen = Screen::VIEW;
    }
}

void openLocation() {
    g_screen = Screen::LOCATION;
    locationScreenReset();
    locationScreenDraw();
}

// For a pass alert taking the Tab5 to the sky dome (its banner tapped, or the automatic sky
// view): the screen up left as its own way out would leave it.
void leaveForDome() {
    if (g_screen == Screen::VIEW) globeLeave();
    if (g_screen == Screen::DOME) skyDomeLeave();
    if (g_screen == Screen::WIFI) AppState::setUiOwnsWifi(false);
}

bool domeShows(uint32_t norad, double aosJd) {
    return g_screen == Screen::DOME && g_domeNorad == norad && fabs(g_domeAos - aosJd) < 2.0 / 86400;
}

// The pass alerts (app/Alerts.h), once a loop after the screen's own work: the schedule once a
// second, and what an alert going off asks of the screens.
void checkAlerts(bool touching) {
    passalerts::Context ctx;
    ctx.where = g_screen == Screen::HOME   ? alerts::Where::Home
                : g_screen == Screen::VIEW ? alerts::Where::Globe
                : g_screen == Screen::DOME ? alerts::Where::Dome
                                           : alerts::Where::Busy;
    ctx.touching = touching;
    ctx.msSinceTouch = millis() - g_lastTouchMs;
    ctx.globeUp = g_screen == Screen::VIEW;
    if (g_screen == Screen::DOME) {
        ctx.domeNorad = g_domeNorad;
        ctx.domeAosJd = g_domeAos;
    }
    switch (passalerts::tick(ctx)) {
    case passalerts::Want::OPEN_DOME: {
        const uint32_t norad = passalerts::passNorad();
        const double aos = passalerts::passAos();
        leaveForDome();
        openDome(norad, aos);
        break;
    }
    case passalerts::Want::GO_LIVE:
        skyDomeGoLive();
        break;
    case passalerts::Want::NONE:
        break;
    }
}

// The banner tapped: the pass's sky dome (to Live, if it is already up and the pass is on).
void bannerTapped() {
    const uint32_t norad = passalerts::passNorad();
    const double aos = passalerts::passAos();
    passalerts::bannerDown(g_screen == Screen::VIEW);
    Serial.println("[alerts] banner tapped: the pass's sky dome");
    if (domeShows(norad, aos)) {
        skyDomeGoLive();
        return;
    }
    leaveForDome();
    openDome(norad, aos);
}

// The canvas is drawn landscape either way up; only the angle the PPA turns
// it through changes. Overhead's checkRotation().
void checkRotation() {
    M5.Imu.update();
    float ax, ay, az;
    if (!M5.Imu.getAccel(&ax, &ay, &az)) {
        return;
    }
    if (ax > ROTATION_THRESHOLD && g_rotation != 3) {
        g_rotation = 3;
    } else if (ax < -ROTATION_THRESHOLD && g_rotation != 1) {
        g_rotation = 1;
    } else {
        return;
    }
    M5.Display.setRotation(g_rotation);  // keeps touch coordinates in step
    screen::setRotation(g_rotation);
    screen::markAllDirty();
    screen::flush();
}

#ifndef RELEASE_BUILD
// The soak's walk round the world (tools/soak.py): each ##W makes the next of these places the
// location, as the Location screen does (applyLocation: the map's class, saved, the passes again),
// and goes home; the step after the last goes back to where the walk began - its location and its
// class, by map or by hand - remembered at the first step, in RAM only. ##w goes back at once.
// Each step logs its place, class and clock for the soak's summary to check (tools/soak.py WALK).
void devWalk(bool backNow) {
    struct Place {
        const char *label;
        double lat, lon, altM;
    };
    static const Place kPlaces[] = {
        {"Galloway Forest", 55.10, -4.40, 200}, {"New York", 40.7128, -74.0060, 10},
        {"Mumbai", 19.0760, 72.8777, 10},       {"Auckland", -36.8485, 174.7633, 20},
        {"NamibRand", -24.95, 16.0, 1000},
    };
    constexpr int N = (int)(sizeof kPlaces / sizeof kPlaces[0]);
    static int next = 0;  // the step to take: 0, not walking
    static Location home;
    static uint8_t homeBortle = DEFAULT_BORTLE;
    static bool homeFromMap = true;
    if (next == 0) {
        if (backNow) {
            Serial.println("[walk] not walking");
            return;
        }
        home = AppState::location();
        homeBortle = AppState::settings().bortle;
        homeFromMap = AppState::settings().bortleFromMap;
        next = 1;
    }
    const bool goingHome = backNow || next > N;
    const Location to = goingHome ? home
                                  : Location{kPlaces[next - 1].lat, kPlaces[next - 1].lon, kPlaces[next - 1].altM,
                                             String(kPlaces[next - 1].label)};
    const int step = goingHome ? N + 1 : next;
    next = goingHome ? 0 : next + 1;
    if (g_screen == Screen::VIEW) globeLeave();
    if (g_screen == Screen::DOME) skyDomeLeave();
    applyLocation(to.lat, to.lon, to.altM, to.label);
    if (goingHome && !homeFromMap) {  // a class set by hand there: kept
        saveBortle(homeBortle, false);
        AppState::setBortle(homeBortle, false);
    }
    const Settings s = AppState::settings();
    const time_t now = time(nullptr);
    const int zone = timeZoneAt(to.lat, to.lon);
    char clock[16];
    timeZoneFormat(now, zone, clock, sizeof clock);
    struct tm utc;
    gmtime_r(&now, &utc);
    Serial.printf("[walk] %d/%d %s%s near %.1f, %.1f: Bortle %u (%s), utc %02d:%02d, clock %s, zone %d\n", step, N + 1,
                  goingHome ? "home: " : "", to.label.c_str(), to.lat, to.lon, s.bortle, s.bortleFromMap ? "map" : "hand",
                  utc.tm_hour, utc.tm_min, clock, zone);
    goHome();
}

void asmSearchCheck() {
    std::vector<catalogue::Entry> list;
    if (!catalogue::entries(list) || time(nullptr) < 1700000000) {
        Serial.println("[asm] no satellites or no clock yet");
        return;
    }
    std::vector<std::unique_ptr<astro::Satellite>> sats;
    for (const auto &e : list) {
        auto s = catalogue::satellite(e.norad);
        if (s) sats.push_back(std::move(s));
    }
    const Location loc = AppState::location();
    const astro::Observer o{loc.lat, loc.lon, loc.altM};
    const double j0 = astro::jdFromUnix((double)time(nullptr));
    astro::PassSettings set;
    set.keepTrack = false;
    set.bortle = AppState::settings().bortle;
    std::vector<astro::Pass> runs[2];
    uint32_t ms[2];
    for (int k = 0; k < 2; ++k) {
        astro::useAsm = k == 1;
        const uint32_t t0 = millis();
        for (const auto &s : sats) {
            // As the predictor does, so the brightness and naked-eye path is timed and compared too.
            set.stdMag = s->norad() == 25544 ? -1.8 : TYPICAL_STD_MAG;
            auto ps = astro::findPasses(*s, o, j0, j0 + 2.0, set);
            runs[k].insert(runs[k].end(), ps.begin(), ps.end());
        }
        ms[k] = millis() - t0;
    }
    // The 50 naked-eye passes' tracks, as the predictor caches them.
    uint32_t trackMs[2] = {0, 0};
    size_t trackPts[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        astro::useAsm = k == 1;
        const uint32_t t0 = millis();
        int done = 0;
        for (const auto &p : runs[1]) {
            if (!p.nakedEye) continue;
            for (const auto &s : sats) {
                if (s->norad() != p.norad) continue;
                astro::PassSettings ts = set;
                ts.stdMag = p.norad == 25544 ? -1.8 : TYPICAL_STD_MAG;
                trackPts[k] += astro::passTrack(*s, o, p.aosJd, p.losJd, ts).size();
                break;
            }
            if (++done == 50) break;
        }
        trackMs[k] = millis() - t0;
    }
    astro::useAsm = true;
    Serial.printf("[asm] 50 tracks: C %u points in %u ms, assembly %u points in %u ms\n", (unsigned)trackPts[0],
                  (unsigned)trackMs[0], (unsigned)trackPts[1], (unsigned)trackMs[1]);
    auto same = [](const void *a, const void *b, size_t n) { return memcmp(a, b, n) == 0; };
    int differ = 0;
    const size_t n = std::min(runs[0].size(), runs[1].size());
    for (size_t i = 0; i < n; ++i) {
        const astro::Pass &a = runs[0][i], &b = runs[1][i];
        const bool ok = a.norad == b.norad && same(&a.aosJd, &b.aosJd, 8) && same(&a.losJd, &b.losJd, 8) &&
                        same(&a.maxJd, &b.maxJd, 8) && same(&a.visStartJd, &b.visStartJd, 8) &&
                        same(&a.visEndJd, &b.visEndJd, 8) && same(&a.maxEl, &b.maxEl, 4) && same(&a.aosAz, &b.aosAz, 4) &&
                        same(&a.losAz, &b.losAz, 4) && same(&a.maxAz, &b.maxAz, 4) && same(&a.peakMag, &b.peakMag, 4) &&
                        same(&a.bestMargin, &b.bestMargin, 4) && a.visible == b.visible && a.nakedEye == b.nakedEye &&
                        same(&a.shadowInJd, &b.shadowInJd, 8) && same(&a.shadowOutJd, &b.shadowOutJd, 8) &&
                        a.visibleEnds == b.visibleEnds;
        if (!ok) ++differ;
    }
    Serial.printf("[asm] %u satellites, 48 h: C %u passes in %u ms, assembly %u passes in %u ms; %d of %u differ\n",
                  (unsigned)sats.size(), (unsigned)runs[0].size(), (unsigned)ms[0], (unsigned)runs[1].size(), (unsigned)ms[1],
                  differ + (int)(runs[0].size() != runs[1].size()), (unsigned)n);
}
#endif

// "##" then a letter, as overhead: a bare letter would be set off by a host
// echoing log lines back as the port opens.
//   ##S  screenshot for tools/screenshot.py (refused with a password shown)
//   ##P  run the pass prediction again (development builds only: soak tests)
//   ##V  the ISS's view from the satellite, ##O from outside at 60x, ##M from the satellite at 60x (development builds only)
//   ##D  the next naked-eye pass's sky dome, ##E the next that vanishes, ##F the next that comes
//        out of the Earth's shadow, ##I the ISS's details
//   ##C  the credits (again: the next page), ##T Settings, ##H home
//   ##G  the home screen's pass filter, a step a time (development builds; ui/PassListScreen.h)
//   ##Z  on the sky dome: 2x, then 4x, then the whole sky again, following (development builds)
//   ##K  the globe drawn with the assembly and with the C, compared and timed (the Earth texture
//        on when it is in use); ##X where the globe reads the Earth texture from, in turn: the
//        PSRAM copy, the flash in place, none; ##Y the texture's switches, in turn: everything,
//        no glint, no glint or lights, the colour alone; ##L the live clouds, in turn: on, on with
//        their shadows, off (development builds only)
//   ##A  the pass search with the assembly and with the C, compared and timed (development builds)
//   ##J  a pass alert to try (development builds; app/Alerts.h): a synthetic pass of the next visible
//        pass's satellite, seen from 70 s from now - its 1-minute alert (the chime and the banner) in
//        10 s, its rise (the "now" sound) in 70 s, whatever the lead times and filters; the auto sky
//        view as for a real one (leave the Tab5 untouched a minute, on home or a globe, to see it)
//   ##U  the alert schedule to the log (development builds)
//   ##W  the next place of the soak's walk round the world as the location (the light map's
//        Bortle, the passes again), then home; after the last, back where the walk began; ##w
//        back at once (development builds; devWalk)
//   ##R  Find a satellite with COSMOS typed, ##N the Alerts page (development builds; the manual's
//        screenshots)
//   ##Q  the clouds fetched and built with the PSRAM squeezed as the 30 Nov soak found it
//        (development builds; clouddata::devSqueezeFetch)
//   ##!  and one more character: the WiFi watchdog's bench (wifi_watch.h; development builds only),
//        overhead's "##!" commands, carried out on the net task within its pass (about a second;
//        longer while a fetch runs), except z/Z, at once from here:
//        s  the link's state: what the Tab5 believes, what the C6 says (its signal and channel),
//           whether the router answers, both ends' ESP-Hosted versions, the fetches' count and
//           the watchdog's own
//        x  the stuck state made: the C6 told to leave the network with the Tab5 not told, so it
//           goes on believing it is connected (the link check finds it in 10-20s); X the same
//           with the link check paused, for the fetches' watch to find it instead
//        d  name lookups broken (every DNS server 192.0.2.1), D put back; f one test fetch for the
//           watch to count (a name lookup and a TCP connection to the clouds' server, no
//           request); r the router taken as silent, or asked again - with lookups broken, the
//           ladder runs rather than the router answering and the WiFi being left alone
//        z  the #243 stall made, crudely: ESP-Hosted's reads from the C6 stopped (no answers, no
//           events, no data), for the ladder to reach the restart; Z lets them go again
//        m  the stall tried for real: internal DMA memory held to small pieces for 20s, for a
//           burst from the C6 (a flood ping from the PC) to need a bigger read buffer -
//           hosted_rx_rescue.c should give it PSRAM, a "[mem] ... given PSRAM instead" line;
//           M gives the memory back early
//        1, 2, 3  that step of the ladder now: the network rejoined, the C6's WiFi stopped and
//           started, the Tab5 restarted (the C6's power cut first) when checkWatchdogRestart()
//           allows; 4 the restart at the next quiet moment instead
//        0  all of the bench's changes undone, any trouble forgotten
void serialCommands() {
    static int hashes = 0;
    static bool bench = false;  // "##!" seen: the next character is the WiFi watchdog's
    while (Serial.available()) {
        int c = Serial.read();
        if (bench) {
            bench = false;
            if (c != '#') {
                wifiwatch::benchCommand((char)c);
                continue;
            }
        }
        if (c == '#') {
            hashes++;
            continue;
        }
        bool armed = hashes >= 2;
        hashes = 0;
        if (!armed) {
            continue;
        }
#ifndef RELEASE_BUILD
        // ##! and a character: the WiFi watchdog's bench, above.
        if (c == '!') {
            bench = true;
            continue;
        }
        // ##V the ISS from the satellite's view, ##O from outside at 60x, ##M from the satellite at
        // 60x: testing the globe with no finger on the screen.
        if (c == 'V' || c == 'O' || c == 'M') {
            g_detailFrom = Screen::HOME;
            if (g_screen == Screen::VIEW) globeLeave();
            if (g_screen == Screen::DOME) skyDomeLeave();
            openDetail(25544);
            if (g_screen == Screen::DETAIL) {
                openView();
                if (g_screen == Screen::VIEW) globeSet(c == 'O' ? 1 : 0, c == 'V' ? 0 : 2);
            }
        }
        if (c == 'K' && g_screen == Screen::VIEW) globePieCheck();
        if (c == 'X') globeEarthSource();
        if (c == 'Y') globeEarthSwitches();
        if (c == 'L') globeClouds();
        // ##A the pass search with the assembly and with the C, every satellite, 48 hours:
        // compared field for field (bit for bit) and timed.
        if (c == 'A') asmSearchCheck();
        // ##D the sky dome of the next naked-eye pass, ##E of the next one that vanishes into
        // shadow, ##I the ISS's details.
        if (c == 'D' || c == 'E' || c == 'F') {
            if (g_screen == Screen::VIEW) globeLeave();
            if (g_screen == Screen::DOME) skyDomeLeave();
            const auto table = AppState::passes();
            const double now = astro::jdFromUnix((double)time(nullptr));
            bool opened = false;
            if (table) {
                for (const auto &r : table->rows) {
                    if (!r.nakedEye || r.losJd < now) continue;
                    if (c == 'E' && r.visibleEnds != (uint8_t)astro::Pass::End::Shadow) continue;
                    if (c == 'F' && !(r.shadowOutJd > 0 && fabs(r.visStartJd - r.shadowOutJd) * 86400.0 < 2.0)) continue;
                    openDome(r.norad, r.aosJd);
                    opened = true;
                    break;
                }
            }
            // None to show: home, rather than a screen left after its leave() (a frozen globe).
            if (!opened) {
                Serial.println("[dev] no such pass in the table");
                goHome();
            }
        }
        if (c == 'Z' && g_screen == Screen::DOME) skyDomeDevZoom();
        if (c == 'I') {
            if (g_screen == Screen::VIEW) globeLeave();
            if (g_screen == Screen::DOME) skyDomeLeave();
            g_detailFrom = Screen::HOME;
            openDetail(25544);
        }
        if (c == 'C') {  // the credits, for a screenshot (##C again: the next page)
            if (g_screen == Screen::VIEW) globeLeave();
            if (g_screen == Screen::DOME) skyDomeLeave();
            if (g_screen == Screen::CREDITS) {
                creditsHandleTouch(60, 670);  // the page button
            } else {
                g_screen = Screen::CREDITS;
                creditsEnter();
            }
        }
        if (c == 'T') {  // Settings, for a screenshot
            if (g_screen == Screen::VIEW) globeLeave();
            if (g_screen == Screen::DOME) skyDomeLeave();
            goSettings();
        }
        if (c == 'H') {  // home
            if (g_screen == Screen::VIEW) globeLeave();
            if (g_screen == Screen::DOME) skyDomeLeave();
            goHome();
        }
        if (c == 'G') {  // the pass filter, a step a time, on home
            if (g_screen != Screen::HOME) {
                if (g_screen == Screen::VIEW) globeLeave();
                if (g_screen == Screen::DOME) skyDomeLeave();
                goHome();
            }
            passListDevFilter();
        }
        if (c == 'P') {
            Serial.println("[predict] run asked for (##P)");
            predictor::requestRun();
        }
        if (c == 'J') passalerts::devSynthetic();
        if (c == 'W' || c == 'w') devWalk(c == 'w');
        if (c == 'Q') clouddata::devSqueezeFetch();
        if (c == 'R' || c == 'N') {  // Find a satellite with "COSMOS" typed, or the Alerts page: for the manual's screenshots
            if (g_screen == Screen::VIEW) globeLeave();
            if (g_screen == Screen::DOME) skyDomeLeave();
            if (c == 'R') {
                searchDevQuery("COSMOS");
                openSearch();
            } else {
                g_screen = Screen::ALERTS;
                alertsScreenEnter();
            }
        }
        if (c == 'U') passalerts::devList();
#endif
        if (c == 'S') {
            if (wifiScreenShowsPassword()) {
                Serial.println("[screenshot] refused: a WiFi password is on the screen");
            } else {
                if (g_screen == Screen::VIEW) globeCopyToCanvas();
                // The alert banner is in the canvas only for its pushes (screen.h): drawn in for this.
                passalerts::withBannerInCanvas([] { screen::dumpToSerial(); });
            }
        }
    }
}

void mountStorage() {
    // The "storage" partition (partitions.csv): the element cache and the
    // facts file, from M1. Formatted on the first boot.
    if (LittleFS.begin(true, "/littlefs", 10, "storage")) {
        Serial.printf("[storage] LittleFS %u KB, %u KB used\n", (unsigned)(LittleFS.totalBytes() / 1024),
                      (unsigned)(LittleFS.usedBytes() / 1024));
    } else {
        Serial.println("[storage] LittleFS mount failed");
    }
}

}  // namespace

void setup() {
    mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree);
    heap_caps_malloc_extmem_enable(1024);
    Serial.begin(115200);
    Serial.setTxTimeoutMs(SERIAL_TX_TIMEOUT_MS);
    delay(300);
    Serial.printf("[boot] Overpass v%s\n", FIRMWARE_VERSION);
    // What started the Tab5, and whether it was the WiFi watchdog's restart (wifi_watch.h).
    wifiwatch::noteBoot();

    // The Tab5's WiFi is an ESP32-C6 over SDIO, and the P4 eval board's pin
    // defaults don't reach it. M5Unified should set these, but be certain.
    hostedSetPins(12, 13, 11, 10, 9, 8, 15);

    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setRotation(g_rotation);
    if (!screen::init()) {
        Serial.println("[setup] display canvas unavailable");
    }
    screen::setRotation(g_rotation);
    // The globe's Earth texture, if written; the splash's Earth drawn from it on a task beside setup() while the
    // rest of the boot goes on (Splash.h).
    earthdata::begin();
    splashPrepare();

    Settings s = loadSettings();
    // Credentials set on the device win; secrets.h is a dev build's fallback.
    if (credentialsUnset(s.wifiSsid)) {
        s.wifiSsid = WIFI_SSID;
        s.wifiPass = WIFI_PASSWORD;
    }
    bool haveCredentials = !credentialsUnset(s.wifiSsid);
    if (!haveCredentials) {
        s.wifiSsid = "";
        s.wifiPass = "";
    }
    AppState::begin(s);
    M5.Display.setBrightness((uint8_t)(s.brightnessPct * 255 / 100));
    passalerts::begin();  // the speaker started and the alert sounds made (app/Alerts.h)
    // To a tenth of a degree: the log can end up anywhere, home should not.
    Serial.printf("[settings] near %.1f, %.1f; brightness %u%%\n", s.lat, s.lon, (unsigned)s.brightnessPct);

    mountStorage();
    geocodeSetUserAgent(OVERPASS_USER_AGENT);
    wifiScreenSetSaver(onWifiSaved);

    // The network is joined while the splash plays, and waited on after it
    // for what is left of the timeout, the splash saying so. No log line names
    // the network.
    WiFi.mode(WIFI_STA);
    wifiwatch::begin(wifiwatch::Hooks{
        AppState::uiOwnsWifi,
        [](String &ssid, String &pass) {
            AppState::credentials(ssid, pass);
            return ssid.length() > 0;
        },
    });
    uint32_t wifiStart = millis();
    if (haveCredentials) {
        WiFi.begin(s.wifiSsid.c_str(), s.wifiPass.c_str());
    }
    splashPlay(haveCredentials ? wifiUp : nullptr);
    if (haveCredentials) {
        if (!wifiUp()) {
            splashStatus("Connecting to " + s.wifiSsid + "...");
        }
        while (!wifiUp() && millis() - wifiStart < WIFI_BOOT_TIMEOUT_MS) {
            delay(100);
        }
        Serial.printf("[wifi] %s\n", wifiUp() ? "connected" : "FAILED to connect (the net task keeps trying)");
    } else {
        Serial.println("[wifi] no credentials set - opening the WiFi screen");
    }

    // The WiFi watchdog restarted the Tab5 just as the WiFi screen was being
    // opened (see openWifi()): the screen is put up now instead.
    const bool reopenWifi = haveCredentials && wifiwatch::bootOpensWifiScreen();
    if (reopenWifi) {
        Serial.println("[wifi] opening the WiFi screen, as it was being opened when the watchdog restarted");
    }
    // Set before the net task exists, or its first pass could race the scan
    // the WiFi screen is about to start.
    AppState::setUiOwnsWifi(!haveCredentials || reopenWifi);
    clouddata::begin();  // live clouds: the cached map, if one was written (before the net task uses it)
    net::start();
    predictor::start();

    if (reopenWifi) {
        openWifi(Screen::SETTINGS);
    } else if (haveCredentials) {
        goHome();
    } else {
        openWifi(Screen::HOME, "Choose a WiFi network to get started");
    }
    splashDone();
}

// Every 5 minutes: the memory and the tasks' stacks, for soak tests (tools/soak.py reads it). The
// least-ever figures and the stacks' high-water marks are what a leak or an overflow shows in.
void healthLine() {
    static uint32_t last = 0;
    if (millis() - last < 300000UL) return;
    last = millis();
    auto hwm = [](const char *name) -> int {
        TaskHandle_t t = xTaskGetHandle(name);
        return t ? (int)uxTaskGetStackHighWaterMark(t) : -1;  // bytes left at the worst (-1: no task)
    };
    Serial.printf("[health] up %lu min; internal %u free (least %u, largest %u); PSRAM %u KB free (least %u KB, "
                  "largest %u KB); stack left: loop %d, globe %d, net %d, predict %d\n",
                  (unsigned long)(millis() / 60000UL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
                  (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) / 1024),
                  (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024), hwm("loopTask"),
                  hwm("globe"), hwm("net"), hwm("predict"));
}

void loop() {
    M5.update();
    serialCommands();
    healthLine();

    static uint32_t lastRotationCheck = 0;
    if (millis() - lastRotationCheck > 500) {
        lastRotationCheck = millis();
        checkRotation();
    }

    // A tap is a click, which comes as the finger lifts. Settings hears every
    // pass, touch or not: its slider has to hear the finger lift.
    bool touching = M5.Touch.getCount() > 0;
    if (touching) g_lastTouchMs = millis();
    int tx = -1, ty = -1;
    bool pressed = false, clicked = false;
    if (touching) {
        auto t = M5.Touch.getDetail(0);
        tx = t.x;
        ty = t.y;
        pressed = t.isPressed();
        clicked = t.wasClicked();
    }
    // A pass alert's banner, over whichever screen is up, has its touches before the screen: a tap
    // opens the pass's sky dome. (The dome and the globe read the touch themselves; the banner is
    // clear of every control they have.)
    if (touching && passalerts::bannerHit(tx, ty)) {
        const bool tapped = clicked;
        pressed = clicked = false;
        if (tapped) bannerTapped();
    }

    // Live clouds fetch once at the start and then while the globe is in use; not at all with
    // Settings' switch off.
    clouddata::setGlobeOnScreen(g_screen == Screen::VIEW);
    clouddata::setEnabled(AppState::cloudsOn());

    switch (g_screen) {
    case Screen::HOME:
        if (clicked) {
            const PassListAction a = passListHandleTouch(tx, ty);
            if (a == PassListAction::OPEN_SETTINGS) {
                goSettings();
                break;
            }
            if (a == PassListAction::OPEN_SEARCH) {
                openSearch();
                break;
            }
            if (a == PassListAction::OPEN_DETAIL) {
                openDome(passListChosen(), passListChosenAos());
                break;
            }
        }
        passListTick();
        break;

    case Screen::SEARCH:
        if (clicked) {
            const SearchAction a = searchHandleTouch(tx, ty);
            if (a == SearchAction::BACK) {
                goHome();
            } else if (a == SearchAction::OPEN) {
                g_detailFrom = Screen::SEARCH;
                openDetail(searchChosen());
            }
        }
        break;

    case Screen::DETAIL:
        if (clicked) {
            const DetailAction a = detailHandleTouch(tx, ty);
            if (a == DetailAction::BACK) {
                if (g_detailFrom == Screen::SEARCH) openSearch();
                else if (g_detailFrom == Screen::DOME) openDome(g_domeNorad, g_domeAos);
                else goHome();
                break;
            }
            if (a == DetailAction::OPEN_VIEW) {
                openView();
                break;
            }
        }
        detailTick();
        break;

    case Screen::DOME: {
        const SkyDomeAction a = skyDomeLoop();
        if (a != SkyDomeAction::NONE) skyDomeLeave();
        if (a == SkyDomeAction::BACK) {
            goHome();
        } else if (a == SkyDomeAction::OPEN_DETAILS) {
            g_detailFrom = Screen::DOME;
            openDetail(skyDomeNorad());
        }
        break;
    }

    case Screen::VIEW:
        if (globeLoop() == GlobeAction::BACK) {
            globeLeave();
            openDetail(detailNorad());
        }
        break;

    case Screen::SETTINGS:
        switch (settingsHandleTouch(tx, ty, pressed, clicked)) {
        case SettingsAction::BACK:
            goHome();
            break;
        case SettingsAction::OPEN_WIFI:
            openWifi(Screen::SETTINGS);
            break;
        case SettingsAction::OPEN_LOCATION:
            openLocation();
            break;
        case SettingsAction::OPEN_CREDITS:
            g_screen = Screen::CREDITS;
            creditsEnter();
            break;
        case SettingsAction::OPEN_ALERTS:
            g_screen = Screen::ALERTS;
            alertsScreenEnter();
            break;
        case SettingsAction::NONE:
            settingsTick();
            break;
        }
        break;

    case Screen::CREDITS:
        if (clicked && creditsHandleTouch(tx, ty) == CreditsAction::BACK) goSettings();
        break;

    case Screen::ALERTS:
        if (alertsScreenHandleTouch(tx, ty, pressed, clicked) == AlertsAction::BACK) {
            goSettings();
            break;
        }
        alertsScreenTick();
        break;

    case Screen::WIFI:
        if (clicked && wifiScreenHandleTouch(tx, ty) == WifiAction::BACK) {
            leaveWifi();
            break;
        }
        // Put up at boot for want of a network, the screen gives way to home
        // as soon as a join works; from Settings it stays for Back.
        if (wifiScreenTick() == WifiAction::CONNECTED && g_wifiReturnTo == Screen::HOME) {
            leaveWifi();
        }
        break;

    case Screen::LOCATION:
        if (clicked) {
            double lat, lon, altM;
            String label;
            LocationAction a = locationScreenHandleTouch(tx, ty, lat, lon, altM, label);
            if (a == LocationAction::BACK) {
                goSettings();
            } else if (a == LocationAction::LOCATION_SET) {
                applyLocation(lat, lon, altM, label);
                goHome();
            }
        }
        break;
    }

    checkAlerts(touching);

    // The WiFi watchdog's restart, if it has asked for one and now is a time it may happen.
    checkWatchdogRestart();

    delay(5);
}
