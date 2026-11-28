// The sky dome (DESIGN.md 7.2, 7.7): the whole sky at the pass's time as seen looking up
// (zenith in the middle, north at the top, east on the left), with constellation lines, the
// planets, the Moon and its phase (and the stars once a catalogue is cleared: lib/sky), and
// the pass drawn across it from its cached track: bright where it can be seen, dashed where
// it's in the Earth's shadow. The panel beside it says what the pass threads ("crosses
// Pegasus and Andromeda; passes 2 degrees from Saturn"), counts down to it vanishing, and
// plays it: live, 10x or 60x, or scrubbed by a finger. Pinched, the dome zooms in up to 4x and
// a finger looks around; zoomed in, it keeps the satellite at its centre as the pass plays
// (until a drag; a Follow button brings that back), the stars go deeper, and a double tap is the
// whole sky again (DESIGN.md 7.2, "Zoom"; lib/sky/src/dome_view.h).
#pragma once

#include <stdint.h>

enum class SkyDomeAction { NONE, BACK, OPEN_DETAILS };

// The pass of `norad` rising at `aosJd` (a row of the pass table). False if it can't be shown.
bool skyDomeEnter(uint32_t norad, double aosJd);
// Every loop while it's up: plays the pass and reads the touch.
SkyDomeAction skyDomeLoop();
uint32_t skyDomeNorad();
// ##Z (development builds): the dome at 2x, then 4x, then 1x again, following - its zoom without
// a finger, for the timing log and screenshots.
void skyDomeDevZoom();
// Leaving it: out of page mode (screen.h).
void skyDomeLeave();
// The pass alerts' (src/app/Alerts.cpp): to Live, as the Live button does, if its pass is in
// progress - and following the satellite again if a zoomed view had stopped (the Follow button's
// way); false (nothing changed) if it isn't, or no dome is up.
bool skyDomeGoLive();
