// Copied from overhead (github.com/craigdianesmith-glitch/overhead-desktop, desktop @ 0af7c1b) include/wifi_screen.h; changes: wifiScreenSetSaver() added, for the app to store the credentials (overhead called its settings.h saveWifi()).
#pragma once

#include <Arduino.h>

enum class WifiAction {
    NONE,
    BACK,
    CONNECTED,  // a connection started from this screen has just come up
};

// Kicks off a scan and paints the network list. The notice, if given, sits on
// the status line until something connects - it says why the screen is up.
// Called with the credentials once a join with them has been seen to work
// (overhead: saveWifi() from its settings.h, which is app code here).
using WifiSaveFn = void (*)(const String &ssid, const String &pass);
void wifiScreenSetSaver(WifiSaveFn save);

void wifiScreenEnter(const String &notice = "");
void wifiScreenDraw();

// Called every loop while this screen is up: picks up scan results and
// connection state changes, both of which arrive asynchronously.
WifiAction wifiScreenTick();

WifiAction wifiScreenHandleTouch(int x, int y);

// Whether a passphrase, shown as it was typed, may be in the canvas - on this
// screen, or left there as it gave way to another not yet drawn - for the
// screenshot dump, which is refused while one may be.
bool wifiScreenShowsPassword();
