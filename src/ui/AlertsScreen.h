// Settings, Alerts (DESIGN.md 7.5, 8): the lead times (any of 15, 5, 1 minutes before, and at
// rise), the volume with the two sounds to try, mute, quiet hours (from and until, whole hours
// in the location's time), the brightness an alerted pass must reach (favourites always), the
// "Sky view on alerts" switch, and what the schedule holds next. Reached from Settings as the
// credits are; Back returns there. Saved in NVS as each is changed (app/Settings).
#pragma once

#include <stdint.h>

enum class AlertsAction { NONE, BACK };

void alertsScreenEnter();  // full redraw
void alertsScreenDraw();
// Every pass, touching or not, as Settings: the volume slider has to hear the finger lift.
AlertsAction alertsScreenHandleTouch(int x, int y, bool pressed, bool clicked);
// Every loop while it's up: the schedule's line, as it changes.
void alertsScreenTick();
