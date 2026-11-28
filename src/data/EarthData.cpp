#include "data/EarthData.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <mbedtls/sha256.h>

#include <cstring>

namespace earthdata {
namespace {

// The header (tools/gen_earth.py, EARTH_TEXTURE.md 10): "OVPE" at 0, the version (u16) at 4,
// the file's total bytes (u32) at 28.
constexpr uint32_t kMagic = 0x4550564fu;
constexpr uint16_t kVersion = 1;
constexpr size_t kHeaderBytes = 8192;  // the levels start here

const uint8_t *g_bytes = nullptr;
size_t g_size = 0;
const char *g_problem = "not looked for yet";
bool g_tried = false;
uint8_t *g_copy = nullptr;
bool g_copyTried = false;
Source g_source = Source::Flash;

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

bool makeCopy() {
    if (g_copyTried) return g_copy != nullptr;
    g_copyTried = true;
    if (!g_bytes) return false;
    const uint32_t t0 = micros();
    // 64-byte aligned: a texel row's pair of texels then never straddles more cache lines than in
    // the flash.
    g_copy = (uint8_t *)heap_caps_aligned_alloc(64, g_size, MALLOC_CAP_SPIRAM);
    if (!g_copy) {
        Serial.printf("[earth] no room for a PSRAM copy (%u bytes; largest free block %u)\n", (unsigned)g_size,
                      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
        return false;
    }
    memcpy(g_copy, g_bytes, g_size);
    // The levels' SHA-256 (header byte 96, tools/gen_earth.py) checked on the copy: a write of the
    // partition cut short leaves a header that passes begin()'s checks over old or erased texels.
    uint8_t want[32], got[32];
    memcpy(want, g_copy + 96, 32);
    mbedtls_sha256(g_copy + kHeaderBytes, g_size - kHeaderBytes, got, 0);
    if (memcmp(want, got, 32) != 0) {
        Serial.println("[earth] the texture's checksum is wrong (a write cut short?): the flat colours instead");
        heap_caps_free(g_copy);
        g_copy = nullptr;
        g_bytes = nullptr;  // not read in place either
        g_size = 0;
        g_problem = "the earth texture's checksum is wrong: write it again (tools/flash_earth.sh)";
        return false;
    }
    const uint32_t us = micros() - t0;
    Serial.printf("[earth] copied into the PSRAM in %u ms (%.1f MB/s) at %p\n", (unsigned)(us / 1000),
                  us ? g_size / (double)us : 0.0, g_copy);
    g_source = Source::Psram;
    return true;
}

const uint8_t *copy() { return g_copy; }
Source source() { return g_source; }
void setSource(Source s) { g_source = s; }

const uint8_t *texture() {
    if (g_source == Source::None) return nullptr;
    return g_source == Source::Psram && g_copy ? g_copy : g_bytes;  // no copy: the flash
}

const char *sourceName(Source s) {
    return s == Source::Psram ? "the PSRAM copy" : s == Source::Flash ? "the flash, in place" : "none (the flat colours)";
}

}  // namespace earthdata
