// The controls every screen shares, adapted from overhead's settings_screen.cpp
// (drawToggle, drawNavButton, drawTrack, sectionLabel) and display.cpp
// (drawGear, the header icons' geometry), desktop @ 0af7c1b, MIT.
#pragma once

#include <Arduino.h>

namespace ui {

// The title bar: a title top-left at size 3, Back top-right, as overhead's.
constexpr int BACK_X = 1140, BACK_Y = 8, BACK_W = 124, BACK_H = 44;
// The settings cog, top-right on the home screen, where overhead has it.
constexpr int ICON_Y = 6, ICON_SIZE = 52;
constexpr int COG_X = 8 + 1264 - ICON_SIZE;

// Overhead's two columns.
constexpr int COL_W = 560, COL1_X = 40, COL2_X = 680;
constexpr int SLIDER_INSET = 24, SLIDER_W = COL_W - 2 * SLIDER_INSET, SLIDER_TRACK_H = 10, KNOB_R = 24;
// A slider takes a finger anywhere in this band round its track.
constexpr int SLIDER_BAND_ABOVE = 44, SLIDER_BAND_H = 88;

inline bool inside(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

void drawTitle(const char *title, const char *subtitle = nullptr);
void drawBackButton();
inline bool hitBack(int x, int y) { return inside(x, y, BACK_X, BACK_Y, BACK_W, BACK_H); }

void sectionLabel(const char *text, int x, int y);
// A switch row: title, a line of detail, ON/OFF.
void drawToggle(int x, int y, int w, int h, const char *title, const char *detail, bool on);
// A row that leads to another screen: title, a line of state, a chevron.
void drawNavButton(int x, int y, int w, int h, const char *title, const String &detail);
// A slider's track, its filled part and the knob at knobX.
void drawSliderTrack(int x, int y, int knobX);
void drawGear(int cx, int cy, int r, uint16_t color, uint16_t bg);

}  // namespace ui
