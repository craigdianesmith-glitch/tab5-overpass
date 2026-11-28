// The satellite's view and the view from outside (DESIGN.md 7.4, 7.4a; lib/globe): the Earth
// as the satellite sees it, pannable by a drag and pulled back by a pinch, or the satellite
// seen from just behind it with the Earth turning beneath; time live, 10x or 60x (a 90-minute
// orbit in 90 s). The Earth is shaded on both cores (core 0 the lower half).
#pragma once

#include <stdint.h>

enum class GlobeAction { NONE, BACK };

// False if the satellite isn't in the cached elements.
bool globeEnter(uint32_t norad);
// Every loop while the screen is up: reads the touch itself (drag, pinch, buttons) and draws.
GlobeAction globeLoop();
void globeLeave();
// Development builds' serial commands: 0 the satellite's view, 1 from outside; speed 0 live, 1 10x, 2 60x.
void globeSet(int mode, int speed);
// The frame on the panel into the screen's canvas, for a screenshot (##S): the globe draws
// into buffers of its own.
void globeCopyToCanvas();
// Development: the same frame (Earth and overlay, as drawn on the screen, in the canvas's layout
// and a page's) drawn with the PIE kernels and with the C, compared pixel for pixel and timed
// (##K).
void globePieCheck();
// Development: where the Earth texture is read from, round the three (##X): the PSRAM copy, the
// flash in place, none (the flat colours); logged, and the timing averages started afresh.
void globeEarthSource();
// Development: the Earth texture's switches, round four (##Y): everything, no glint, no glint or
// lights, the colour alone; logged, and the timing averages started afresh.
void globeEarthSwitches();
// Development: the live clouds, round three (##L): on, on with their shadows and relief, off; logged,
// and the timing averages started afresh. (Settings' switch off: none whatever this says.)
void globeClouds();
