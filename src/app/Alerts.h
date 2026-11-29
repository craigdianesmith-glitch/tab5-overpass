// Pass alerts on the Tab5 (DESIGN.md 8, milestone M5): the schedule (lib/alerts) rebuilt from
// each new pass table, checked once a second on the UI loop; at each lead time the chime (at
// the rise, the brighter "now" sound) through M5Unified's speaker, unless muted or in quiet
// hours, and a banner over whichever screen is up ("ISS in 5 min - rising in the WSW, max 62°,
// mag -1.9") for 20 s or until tapped - a tap opens the pass's sky dome. With "Sky view on
// alerts" on and the Tab5 idle, the alert opens the dome itself (or sends the pass's own dome
// to Live as it rises): see alerts::autoSkyView(). Nothing here blocks: the sounds play from a
// buffer made at boot, the speaker's task on core 1.
#pragma once

#include <Arduino.h>
#include <stdint.h>

#include "alert_logic.h"
#include "alert_sound.h"

namespace passalerts {

// Once, in setup(), after M5.begin() and AppState::begin(): the speaker started, the sounds made.
void begin();

// What the UI loop tells the alerts each pass.
struct Context {
    alerts::Where where = alerts::Where::Busy;
    bool touching = false;
    uint32_t msSinceTouch = 0;
    bool globeUp = false;      // the globe draws its own frames (and the banner into them)
    uint32_t domeNorad = 0;    // the sky dome up: its pass (0: none)
    double domeAosJd = 0;
};
enum class Want : uint8_t { NONE, OPEN_DOME, GO_LIVE };
// Every loop: the banner's 20 s, and once a second the schedule. When an alert has just gone
// off and the automatic sky view wants the screens changed, says how; the pass is passNorad()
// and passAos().
Want tick(const Context &ctx);
// The latest alert's pass: its satellite, and its rise as the pass table has it now.
uint32_t passNorad();
double passAos();

// The banner: up, a touch on it, taken down (globeUp: the globe's frames carry it, so no flush).
bool bannerUp();
bool bannerHit(int x, int y);
void bannerDown(bool globeUp);
// For the screenshot (##S): the banner drawn into the canvas while `fn` runs (the canvas holds
// the screen alone otherwise: screen::setOverlay).
void withBannerInCanvas(void (*fn)());

// The Alerts page's test buttons: the sound at the set volume, muted or not.
void playTest(alerts::Sound s);
// The boot's Sputnik beeps (the splash), unless the alerts are muted or it is quiet hours (when
// the clock is known); false when nothing played.
bool playStartup();
// For the Alerts page: how many alerts wait, and the next ("Next: ISS (ZARYA) 18:21, 5 min before").
String status();
// The speaker started (M5.Speaker.begin() worked).
bool speakerOk();

#ifndef RELEASE_BUILD
// ##J: a synthetic pass of the next visible pass's satellite, seen from 70 s from now: its
// 1-minute alert in 10 s, its rise in 70 s (filters and lead settings not asked).
void devSynthetic();
// ##U: the schedule to the serial log.
void devList();
#endif

}  // namespace passalerts
