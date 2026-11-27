// Copied from overhead (github.com/craigdianesmith-glitch/overhead-desktop, desktop @ 0af7c1b) include/location_screen.h; changes: LOCATION_SET also gives the altitude (outAltM); desktop-only helpers removed.
#pragma once

#include <Arduino.h>

enum class LocationAction { NONE, BACK, LOCATION_SET };

void locationScreenReset();
void locationScreenDraw();

// Call with a touch point while this screen is active. On LOCATION_SET,
// outLat/outLon/outAltM/outLabel are filled with the newly chosen location.
LocationAction locationScreenHandleTouch(int x, int y, double &outLat, double &outLon, double &outAltM,
                                         String &outLabel);

