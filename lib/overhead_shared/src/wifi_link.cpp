// See wifi_link.h. The event handling follows overhead's wifi_watch.cpp
// onLinkEvent() (desktop @ 0af7c1b, MIT).
#include "wifi_link.h"

#include <WiFi.h>
#include <esp_event.h>
#include <esp_wifi_types.h>
#include <freertos/FreeRTOS.h>

namespace wifiwatch {
namespace {

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
char g_joinedSsid[33] = "";
volatile uint32_t g_assocs = 0;
volatile int g_turns = 0;

void onLinkEvent(void *, esp_event_base_t base, int32_t id, void *data) {
    if (base != WIFI_EVENT) {
        return;
    }
    if (id == WIFI_EVENT_STA_CONNECTED) {
        const wifi_event_sta_connected_t *c = (const wifi_event_sta_connected_t *)data;
        size_t n = 0;
        portENTER_CRITICAL(&g_mux);
        if (c != nullptr) {
            n = c->ssid_len > 0 && c->ssid_len <= sizeof c->ssid ? c->ssid_len
                                                                  : strnlen((const char *)c->ssid, sizeof c->ssid);
            memcpy(g_joinedSsid, c->ssid, n);
        }
        g_joinedSsid[n] = 0;
        g_assocs = g_assocs + 1;
        portEXIT_CRITICAL(&g_mux);
    } else if (id == WIFI_EVENT_STA_DISCONNECTED || id == WIFI_EVENT_STA_STOP) {
        portENTER_CRITICAL(&g_mux);
        g_joinedSsid[0] = 0;
        portEXIT_CRITICAL(&g_mux);
    }
}

}  // namespace

void begin() {
    esp_event_handler_instance_t instance;
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, onLinkEvent, nullptr, &instance);
}

bool radioFree() { return g_turns == 0; }

RadioTurn::RadioTurn() {
    portENTER_CRITICAL(&g_mux);
    g_turns = g_turns + 1;
    portEXIT_CRITICAL(&g_mux);
}

RadioTurn::~RadioTurn() {
    portENTER_CRITICAL(&g_mux);
    g_turns = g_turns - 1;
    portEXIT_CRITICAL(&g_mux);
}

String joinedNetwork(uint32_t *joinings) {
    char name[sizeof g_joinedSsid];
    portENTER_CRITICAL(&g_mux);
    memcpy(name, g_joinedSsid, sizeof name);
    uint32_t n = g_assocs;
    portEXIT_CRITICAL(&g_mux);
    if (joinings != nullptr) {
        *joinings = n;
    }
    return String(name);
}

}  // namespace wifiwatch
