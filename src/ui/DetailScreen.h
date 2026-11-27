// One satellite's details (DESIGN.md 7.3): where it is now (once a second), its orbit, its next
// pass and next visible pass, and the way into its view from space.
#pragma once

#include <stdint.h>

enum class DetailAction { NONE, BACK, OPEN_VIEW };

// False (and nothing drawn) if the satellite isn't in the cached elements.
bool detailEnter(uint32_t norad);
void detailTick();  // the live block, once a second
DetailAction detailHandleTouch(int x, int y);
uint32_t detailNorad();
