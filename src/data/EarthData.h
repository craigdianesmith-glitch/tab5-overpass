// The globe's Earth texture (docs/EARTH_TEXTURE.md): the "earth" flash partition, mapped into
// the address space where it lies, its header checked. Without it (not written yet, or a
// different version) the globe keeps its flat colours.
#pragma once

#include <cstddef>
#include <cstdint>

namespace earthdata {

// Maps and checks the partition, once; true when the texture is there and whole.
bool begin();
// The whole file (header first), or nullptr when begin() failed.
const uint8_t *bytes();
size_t size();
// Why begin() failed, for the log and the About screen ("" when it didn't).
const char *problem();

}  // namespace earthdata
