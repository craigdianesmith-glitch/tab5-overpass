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

#include "app/AppState.h"
#include "passes.h"
#include "fast_orbit.h"
#include "data/Catalogue.h"
#include "data/CloudData.h"
#include "data/EarthData.h"
#include "app/Settings.h"
#include "geocode.h"
#include "location_screen.h"
#include "data/Predictor.h"
#include "net/NetTask.h"
#include "overhead_shared_config.h"
#include "overpass_config.h"
#include "screen.h"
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
#include "wifi_link.h"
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

enum class Screen { HOME, SETTINGS, WIFI, LOCATION, SEARCH, DETAIL, VIEW, DOME, CREDITS };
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

void openWifi(Screen returnTo, const String &notice = "") {
    // Claimed before the screen's first request: the net task, holding its
    // turn at the radio, looks at this and stands down (wifi_link.h).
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
//   ##V  the ISS's view from the satellite, ##O from outside at 60x (development builds only)
//   ##D  the next naked-eye pass's sky dome, ##E the next that vanishes, ##F the next that comes
//        out of the Earth's shadow, ##I the ISS's details
//   ##C  the credits (again: the next page), ##T Settings, ##H home
//   ##K  the globe drawn with the assembly and with the C, compared and timed (the Earth texture
//        on when it is in use); ##X where the globe reads the Earth texture from, in turn: the
//        PSRAM copy, the flash in place, none; ##Y the texture's switches, in turn: everything,
//        no glint, no glint or lights, the colour alone; ##L the live clouds, in turn: on, on with
//        their shadows, off (development builds only)
void serialCommands() {
    static int hashes = 0;
    while (Serial.available()) {
        int c = Serial.read();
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
        // ##V the ISS from the satellite's view, ##O from outside at 60x: testing the globe
        // with no finger on the screen.
        if (c == 'V' || c == 'O') {
            g_detailFrom = Screen::HOME;
            if (g_screen == Screen::VIEW) globeLeave();
            if (g_screen == Screen::DOME) skyDomeLeave();
            openDetail(25544);
            if (g_screen == Screen::DETAIL) {
                openView();
                if (g_screen == Screen::VIEW) globeSet(c == 'O' ? 1 : 0, c == 'O' ? 2 : 0);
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
        if (c == 'P') {
            Serial.println("[predict] run asked for (##P)");
            predictor::requestRun();
        }
#endif
        if (c == 'S') {
            if (wifiScreenShowsPassword()) {
                Serial.println("[screenshot] refused: a WiFi password is on the screen");
            } else {
                if (g_screen == Screen::VIEW) globeCopyToCanvas();
                screen::dumpToSerial();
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
    // To a tenth of a degree: the log can end up anywhere, home should not.
    Serial.printf("[settings] near %.1f, %.1f; brightness %u%%\n", s.lat, s.lon, (unsigned)s.brightnessPct);

    mountStorage();
    geocodeSetUserAgent(OVERPASS_USER_AGENT);
    wifiScreenSetSaver(onWifiSaved);

    // The network is joined while the splash plays, and waited on after it
    // for what is left of the timeout, the splash saying so. No log line names
    // the network.
    WiFi.mode(WIFI_STA);
    wifiwatch::begin();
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

    // Set before the net task exists, or its first pass could race the scan
    // the WiFi screen is about to start.
    AppState::setUiOwnsWifi(!haveCredentials);
    clouddata::begin();  // live clouds: the cached map, if one was written (before the net task uses it)
    net::start();
    earthdata::begin();  // the globe's Earth texture, if its partition has been written
    predictor::start();

    if (haveCredentials) {
        goHome();
    } else {
        openWifi(Screen::HOME, "Choose a WiFi network to get started");
    }
    splashDone();
}

void loop() {
    M5.update();
    serialCommands();

    static uint32_t lastRotationCheck = 0;
    if (millis() - lastRotationCheck > 500) {
        lastRotationCheck = millis();
        checkRotation();
    }

    // A tap is a click, which comes as the finger lifts. Settings hears every
    // pass, touch or not: its slider has to hear the finger lift.
    bool touching = M5.Touch.getCount() > 0;
    int tx = -1, ty = -1;
    bool pressed = false, clicked = false;
    if (touching) {
        auto t = M5.Touch.getDetail(0);
        tx = t.x;
        ty = t.y;
        pressed = t.isPressed();
        clicked = t.wasClicked();
    }

    // Live clouds fetch while the globe is in use, and write their flash cache only while it isn't;
    // neither with Settings' switch off.
    clouddata::setGlobeOnScreen(g_screen == Screen::VIEW);
    clouddata::setHoldWrites(g_screen == Screen::VIEW || g_screen == Screen::DOME);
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
        case SettingsAction::NONE:
            settingsTick();
            break;
        }
        break;

    case Screen::CREDITS:
        if (clicked && creditsHandleTouch(tx, ty) == CreditsAction::BACK) goSettings();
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
                saveLocation(lat, lon, altM, label);
                AppState::setLocation({lat, lon, altM, label});
                Serial.printf("[settings] location set, near %.1f, %.1f\n", lat, lon);
                goHome();
            }
        }
        break;
    }

    delay(5);
}
