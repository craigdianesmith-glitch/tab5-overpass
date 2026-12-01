// Finding a satellite by name or catalogue number (the user's request, 27 Nov 2026): type with
// the on-screen keyboard, the matches list above it, a tap opens its details (and from there
// the satellite's view). With nothing typed it offers the best known: the ISS, Tiangong and
// Hubble.
#pragma once

#include <stdint.h>

enum class SearchAction { NONE, BACK, OPEN };

#ifndef RELEASE_BUILD
void searchDevQuery(const char *q);  // ##R (development builds)
#endif
void searchEnter();  // full redraw, the query kept from last time
SearchAction searchHandleTouch(int x, int y);
// The satellite chosen when searchHandleTouch returned OPEN.
uint32_t searchChosen();
