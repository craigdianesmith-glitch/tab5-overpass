// The background network task, on core 0 (as overhead's poll task): keeps the
// WiFi joined and the clock synced - NTP at boot and every 6 hours - and, from
// M1, fetches the orbital elements; live clouds' fetch, build and cache too
// (data/CloudData.h). Nothing here touches the screen.
#pragma once

namespace net {

// Once, in setup(), after WiFi.mode(WIFI_STA) and AppState::begin().
void start();

}  // namespace net
