// Home. From M4 the list of visible passes; for now a placeholder with the
// location, the local time and whether the clock has been synced - the pass
// search refuses to run until it has (DESIGN.md 6.1).
#pragma once

enum class PassListAction { NONE, OPEN_SETTINGS, OPEN_SEARCH };

void passListEnter();  // full redraw
// Every loop while the screen is up: redraws the clock and the status lines
// as they change.
void passListTick();
PassListAction passListHandleTouch(int x, int y);
