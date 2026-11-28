// A zlib stream's inflate (RFC 1950/1951), written for Overpass (docs/CLOUDS.md 4.1): stored,
// fixed and dynamic Huffman blocks, the Adler-32 checked. The input is read through a callback
// (a PNG's IDAT chunks follow one another with chunk headers between), the output goes through a
// 64 KB window to a sink in pieces, so the whole inflated stream is never held: a 2048 x 1024
// RGB PNG needs the window and two rows, not 6 MB. Plain C++, no allocation, no statics.
#pragma once

#include <cstddef>
#include <cstdint>

namespace clouds {

struct InflateIo {
    // The next piece of the compressed stream: sets *p and returns its length, 0 at the end.
    size_t (*next)(void *ctx, const uint8_t **p);
    // The output in order, in pieces of any size; false stops the inflate.
    bool (*sink)(void *ctx, const uint8_t *p, size_t n);
    void *ctx;
};

constexpr size_t kInflateWindow = 65536;
// The two Huffman tables' scratch, and an inflate's through the window (the window first).
constexpr size_t kInflateTables = 8192;
constexpr size_t kInflateScratch = kInflateWindow + kInflateTables;

// Inflates one zlib stream. scratch: kInflateScratch bytes, 4-byte aligned. Returns nullptr, or why it
// failed. *outBytes (if given) is the number of bytes passed to the sink.
const char *inflateZlib(const InflateIo &io, uint8_t *scratch, size_t *outBytes = nullptr);
// The same straight into dst (at most cap bytes; more is an error), with no window or sink: for
// a PNG whose rows are the image's. tables: kInflateTables bytes, 4-byte aligned.
const char *inflateZlibTo(size_t (*next)(void *ctx, const uint8_t **p), void *ctx, uint8_t *dst, size_t cap,
                          uint8_t *tables, size_t *outBytes = nullptr);

// CRC-32 (IEEE, as zlib's crc32), for the cache's check.
uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n);

}  // namespace clouds
