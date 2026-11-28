// Settings: brightness, the time zone (from the location), the globe's live
// clouds, and the way to the WiFi, location and pass alerts screens. Laid out in overhead's two columns, its widgets.
// More of DESIGN.md 7.5 joins it as the milestones need it.
#pragma once

#include <stdint.h>

enum class SettingsAction { NONE, BACK, OPEN_WIFI, OPEN_LOCATION, OPEN_CREDITS, OPEN_ALERTS };

void settingsEnter();  // reads the current settings from AppState and draws
void settingsDraw();
// Every pass, touching or not: the slider has to hear the finger lift. (x, y)
// is the touch, or -1 for none.
SettingsAction settingsHandleTouch(int x, int y, bool pressed, bool clicked);
// Once a minute or so, for the "now" in the time zone box.
void settingsTick();
