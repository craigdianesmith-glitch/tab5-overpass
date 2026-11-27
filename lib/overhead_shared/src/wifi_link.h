// The two calls of overhead's wifi_watch.h (desktop @ 0af7c1b) that the WiFi
// screen makes, without overhead's watchdog (1815 lines, tied to its ADS-B
// feed's health): written for Overpass, not copied.
#pragma once

#include <Arduino.h>

namespace wifiwatch {

// Registers the event handler that keeps joinedNetwork(). Call once, straight
// after WiFi.mode(WIFI_STA).
void begin();

// Whether no request of the net task's is in flight to the C6. In ESP-Hosted
// 2.12.13 two requests from two tasks at once can take each other's answers,
// so the WiFi screen waits for this before its first. The net task marks its
// own requests with RadioTurn.
bool radioFree();

// Held by the net task around each request it makes of the C6 (WiFi.begin,
// WiFi.disconnect).
class RadioTurn {
  public:
    RadioTurn();
    ~RadioTurn();
    RadioTurn(const RadioTurn &) = delete;
    RadioTurn &operator=(const RadioTurn &) = delete;
};

// The network the C6 last said it had joined, from its own "connected" event
// rather than asked of it (WiFi.SSID() is a request, which can hang or take
// another's answer), or "" once it has left; and, if given somewhere to put
// it, how many joinings there have been since boot.
String joinedNetwork(uint32_t *joinings = nullptr);

}  // namespace wifiwatch
