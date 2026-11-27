// The pass predictor (DESIGN.md 4, 6.6): a low-priority task on core 0 that works out the
// next 48 hours of passes for every satellite in the catalogue, whenever the elements or the
// location change and every 6 hours, off the UI's core. M1: it logs them to serial and times
// itself; the pass list (M4) will take its result from here.
#pragma once

namespace predictor {

// Once, in setup(), after AppState::begin() and LittleFS.
void start();

// Runs the prediction again at the next chance (development builds' ##P, for soak tests).
void requestRun();

}  // namespace predictor
