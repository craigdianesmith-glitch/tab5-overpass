#include "app/AppState.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {

SemaphoreHandle_t g_mutex = nullptr;
Settings g_settings;
uint32_t g_locationVersion = 0;
uint32_t g_filtersVersion = 0;
bool g_uiOwnsWifi = false;
bool g_timeSynced = false;
time_t g_lastSync = 0;
std::shared_ptr<const PassTable> g_passes;
uint32_t g_passesVersion = 0;

struct Lock {
    Lock() { xSemaphoreTake(g_mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(g_mutex); }
};

}  // namespace

namespace AppState {

void begin(const Settings &settings) {
    g_mutex = xSemaphoreCreateMutex();
    g_settings = settings;
}

Settings settings() {
    Lock l;
    return g_settings;
}

Location location() {
    Lock l;
    return {g_settings.lat, g_settings.lon, g_settings.altM, g_settings.label};
}

uint32_t locationVersion() {
    Lock l;
    return g_locationVersion;
}

void setLocation(const Location &loc) {
    Lock l;
    g_settings.lat = loc.lat;
    g_settings.lon = loc.lon;
    g_settings.altM = loc.altM;
    g_settings.label = loc.label;
    g_locationVersion++;
}

std::shared_ptr<const PassTable> passes() {
    Lock l;
    return g_passes;
}

uint32_t passesVersion() {
    Lock l;
    return g_passesVersion;
}

void setPasses(std::shared_ptr<const PassTable> table) {
    Lock l;
    g_passes = std::move(table);
    g_passesVersion++;
}

void setBortle(uint8_t bortle, bool fromMap) {
    Lock l;
    g_settings.bortle = bortle;
    g_settings.bortleFromMap = fromMap;
    g_filtersVersion++;
}

bool cloudsOn() {
    Lock l;
    return g_settings.clouds;
}

void setClouds(bool on) {
    Lock l;
    g_settings.clouds = on;
}

bool namesOn() {
    Lock l;
    return g_settings.names;
}

void setNames(bool on) {
    Lock l;
    g_settings.names = on;
}

AlertPrefs alertPrefs() {
    Lock l;
    return g_settings.alerts;
}

void setAlertPrefs(const AlertPrefs &a) {
    Lock l;
    g_settings.alerts = a;
}

float maxMagnitude() {
    Lock l;
    return g_settings.maxMagnitude;
}

void setMaxMagnitude(float mag) {
    Lock l;
    g_settings.maxMagnitude = mag;
}

uint32_t filtersVersion() {
    Lock l;
    return g_filtersVersion;
}

void setBrightness(uint8_t pct) {
    Lock l;
    g_settings.brightnessPct = pct;
}

void credentials(String &ssid, String &pass) {
    Lock l;
    ssid = g_settings.wifiSsid;
    pass = g_settings.wifiPass;
}

void setCredentials(const String &ssid, const String &pass) {
    Lock l;
    g_settings.wifiSsid = ssid;
    g_settings.wifiPass = pass;
}

bool uiOwnsWifi() {
    Lock l;
    return g_uiOwnsWifi;
}

void setUiOwnsWifi(bool owns) {
    Lock l;
    g_uiOwnsWifi = owns;
}

bool timeSynced() {
    Lock l;
    return g_timeSynced;
}

time_t lastSync() {
    Lock l;
    return g_lastSync;
}

void noteTimeSync(time_t now) {
    Lock l;
    g_timeSynced = true;
    g_lastSync = now;
}

}  // namespace AppState
