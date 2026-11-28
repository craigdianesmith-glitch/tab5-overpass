// Credits and licences (Settings, About): what Overpass is built on, and the notices their
// licences ask to ship with the firmware (docs/LICENSES.md) - d3-celestial's BSD notice in full,
// the time zones' ODbL credit, the Earth's and the clouds' sources. Three pages, a button to turn them.
#pragma once

enum class CreditsAction { NONE, BACK };

void creditsEnter();
// A tap at (x, y).
CreditsAction creditsHandleTouch(int x, int y);
