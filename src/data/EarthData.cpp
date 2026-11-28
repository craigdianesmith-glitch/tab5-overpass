#include "data/EarthData.h"

#include <Arduino.h>
#include <esp_partition.h>

#include <cstring>

namespace earthdata {
namespace {

// The header (tools/gen_earth.py, EARTH_TEXTURE.md 10): "OVPE" at 0, the version (u16) at 4,
// the file's total bytes (u32) at 28.
constexpr uint32_t kMagic = 0x4550564fu;
constexpr uint16_t kVersion = 1;

const uint8_t *g_bytes = nullptr;
size_t g_size = 0;
const char *g_problem = "not looked for yet";
bool g_tried = false;

}  // namespace

bool begin() {
    if (g_tried) return g_bytes != nullptr;
    g_tried = true;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "earth");
    if (!p) {
        g_problem = "no earth partition (an old partition table)";
        return false;
    }
    const void *map = nullptr;
    esp_partition_mmap_handle_t handle;
    if (esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &map, &handle) != ESP_OK) {
        g_problem = "the earth partition could not be mapped";
        return false;
    }
    const uint8_t *b = (const uint8_t *)map;
    uint32_t magic, total;
    uint16_t version;
    memcpy(&magic, b, 4);
    memcpy(&version, b + 4, 2);
    memcpy(&total, b + 28, 4);
    if (magic != kMagic) {
        g_problem = "the earth partition is empty (tools/flash_earth.sh writes it)";
    } else if (version != kVersion) {
        g_problem = "the earth texture is a different version";
    } else if (total > p->size) {
        g_problem = "the earth texture is bigger than its partition";
    } else {
        g_bytes = b;
        g_size = total;
        g_problem = "";
        Serial.printf("[earth] texture mapped: %u bytes at %p\n", (unsigned)total, map);
        return true;
    }
    esp_partition_munmap(handle);
    Serial.printf("[earth] no texture: %s\n", g_problem);
    return false;
}

const uint8_t *bytes() { return g_bytes; }
size_t size() { return g_size; }
const char *problem() { return g_problem; }

}  // namespace earthdata
