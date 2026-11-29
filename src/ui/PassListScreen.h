// Home (DESIGN.md 7.1): the next visible pass with its countdown, the highlights of the next
// 48 hours (favourites, and anything else climbing 30 degrees or more until brightnesses
// are known) or every visible pass, paged, and a status line. A pass opens the sky dome at its time.
#pragma once

#include <stdint.h>

enum class PassListAction { NONE, OPEN_SETTINGS, OPEN_SEARCH, OPEN_DETAIL };

void passListEnter();  // full redraw
// Every loop while the screen is up: redraws the clock and the status lines
// as they change.
void passListTick();
PassListAction passListHandleTouch(int x, int y);
// The satellite chosen when passListHandleTouch returned OPEN_DETAIL.
uint32_t passListChosen();
// Its pass's rise (Julian date), for the sky dome.
double passListChosenAos();
// The filter driven from the serial port (##G, development builds), a step a time: the panel
// opened with "Max mag" 3.0; "ISS" typed as the name; the panel closed, the list filtered; the
// filter cleared. Each step logs "[filter] ..." with how many passes get through.
void passListDevFilter();
