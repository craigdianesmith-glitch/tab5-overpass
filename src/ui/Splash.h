// The boot title: a night sky over the curve of the Earth, a satellite
// crossing it along its orbit, and "Overpass" fading in. Overpass's own art;
// the pattern - played while the WiFi joins, then a status line for whatever
// boot is still waiting on - is overhead's splash.h.
#pragma once

#include <Arduino.h>

// Starts the splash's Earth drawing from the texture on a task on the caller's core (about 70 ms),
// so it runs while the rest of the boot goes on; after screen::init() and earthdata::begin(). Optional: splashPlay()
// draws the flat Earth without it.
void splashPrepare();
// Plays the splash, blocking: about 2.5 s, or less if `stopEarly` returns true
// first (polled every frame; nullptr for never). Needs screen::init() done.
void splashPlay(bool (*stopEarly)() = nullptr, uint32_t maxMs = 2500);

// A line under the title, over the splash's last frame: "Connecting to ...".
void splashStatus(const String &text);

// The splash's kept copy of its background (1.8 MB of PSRAM) given back, once
// the first screen has been drawn over it.
void splashDone();
