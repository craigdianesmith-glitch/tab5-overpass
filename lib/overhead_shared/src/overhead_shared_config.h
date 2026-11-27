// The two constants of overhead's include/config.h that screen.cpp uses
// (overhead desktop @ 0af7c1b), so the shared modules need nothing of the app.
#pragma once

#include <stdint.h>

// How long a Serial write may wait for a host to read, in FreeRTOS ticks: short,
// so a log line never stalls the UI with no host on the port. The screenshot
// dump puts a longer one back while it runs.
constexpr uint32_t SERIAL_TX_TIMEOUT_MS = 2;
constexpr uint32_t SERIAL_TX_TIMEOUT_DUMP_MS = 100;
