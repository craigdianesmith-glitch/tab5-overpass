// The globe's Earth texture (docs/EARTH_TEXTURE.md): the "earth" flash partition, mapped into
// the address space where it lies, its header checked. Without it (not written yet, or a
// different version) the globe keeps its flat colours. The globe reads it either in place (the
// flash, through the cache) or from a copy in the PSRAM made once (6.4 MB), whichever source()
// says; ##X cycles the choice on a development build, to measure both on the Tab5.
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

// Where the globe reads the texture from.
enum class Source : uint8_t { Psram, Flash, None };
// Copies the mapped partition into the PSRAM, once (later calls return what the first did); the
// time it took is logged. False without a texture or the room.
bool makeCopy();
// The PSRAM copy, or nullptr.
const uint8_t *copy();
// The source in use (the PSRAM copy once made, else the flash; None: the flat colours), and its
// bytes: texture() is what Style::earth is given (nullptr for None or no texture).
Source source();
void setSource(Source s);
const uint8_t *texture();
const char *sourceName(Source s);

}  // namespace earthdata
