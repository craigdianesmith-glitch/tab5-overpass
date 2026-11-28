#include "net/NetTask.h"

#include <WiFi.h>
#include <esp_sntp.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <time.h>

#include "app/AppState.h"
#include "data/Catalogue.h"
#include "data/CloudData.h"
#include "overpass_config.h"
#include "wifi_watch.h"

namespace net {
namespace {

// Set from lwIP's task as SNTP sets the clock. An NTP answer is the internet reached, so the
// WiFi watchdog counts it as a fetch answered (wifi_watch.h noteFetch()).
void onTimeSync(struct timeval *tv) {
    AppState::noteTimeSync(tv != nullptr ? tv->tv_sec : time(nullptr));
    wifiwatch::noteFetch(200, "NTP");
}

void startSntp() {
    // UTC: the local time is the display's business (TimeText), and the
    // astronomy wants UTC throughout.
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    sntp_set_time_sync_notification_cb(onTimeSync);
    sntp_set_sync_interval(NTP_RESYNC_MS);
    // Applied at once rather than after the first sync at the old interval.
    sntp_restart();
}

// Rejoins a link that has dropped, with a backoff so that a network that is
// simply gone is not hammered. Each request to the C6 is made holding the
// radio turn, and none while the WiFi screen has the radio. One owner of
// rejoining at a time: this is for a link the Tab5 knows is down; one it
// believes is up but isn't working is the WiFi watchdog's (wifi_watch.h), and
// while the watchdog has an episode under way this waits - its backoff not
// started - until the watchdog hands the link back.
uint32_t g_retryMs = WIFI_RETRY_MIN_MS;
uint32_t g_downSince = 0;

void keepWifi() {
    if (WiFi.status() == WL_CONNECTED) {
        g_retryMs = WIFI_RETRY_MIN_MS;
        g_downSince = 0;
        return;
    }
    if (wifiwatch::mending()) {
        g_downSince = 0;
        return;
    }
    uint32_t now = millis();
    if (g_downSince == 0) {
        g_downSince = now;
        return;
    }
    if (now - g_downSince < g_retryMs) {
        return;
    }
    String ssid, pass;
    AppState::credentials(ssid, pass);
    if (ssid.length() == 0) {
        return;
    }
    {
        wifiwatch::RadioTurn turn;
        if (AppState::uiOwnsWifi()) {
            return;
        }
        Serial.println("[wifi] link down - rejoining");
        WiFi.disconnect();
        WiFi.begin(ssid.c_str(), pass.c_str());
    }
    g_downSince = now;
    g_retryMs = std::min(g_retryMs * 2, WIFI_RETRY_MAX_MS);
}

void netTask(void *) {
    startSntp();
    uint32_t lastForcedSync = millis();
    for (;;) {
        keepWifi();

        // A sync the callback missed (it is set once SNTP has run), or one
        // overdue: SNTP keeps its own 6-hour schedule, this is the backstop.
        time_t now = time(nullptr);
        if (!AppState::timeSynced() && sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED && now > 1700000000) {
            AppState::noteTimeSync(now);
        }
        bool overdue = AppState::timeSynced() && now - AppState::lastSync() > (time_t)(NTP_RESYNC_MS / 1000) + 900;
        if (overdue && WiFi.status() == WL_CONNECTED && millis() - lastForcedSync > 600000) {
            Serial.println("[time] NTP sync overdue - asking again");
            sntp_restart();
            lastForcedSync = millis();
        }

        // The orbital elements, once a day (data/Catalogue.cpp keeps CelesTrak's limits).
        if (AppState::timeSynced() && !AppState::uiOwnsWifi()) {
            catalogue::fetchIfDue();
            // Live clouds, hourly while the globe is in use, and their flash cache
            // (data/CloudData.cpp: the decode and build run here too, in the PSRAM).
            clouddata::service();
        }

        // The WiFi watchdog (wifi_watch.h): the link asked of the C6 every 10s, the fetches'
        // outcomes judged, its ladder's steps taken. Here, on this task, so its requests to the
        // C6 and the fetches' never overlap; its waits all block, never spin.
        wifiwatch::tick();

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

}  // namespace

void start() {
    // mbedTLS (the HTTPS fetches from M1) needs far more stack than a typical
    // task: 16 KB, as overhead's poll task.
    xTaskCreatePinnedToCore(netTask, "net", 16384, nullptr, 1, nullptr, 0);
}

}  // namespace net
