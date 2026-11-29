// Live clouds' data side (docs/CLOUDS.md 4 and 5): the PNG from the WMS decoded to 8-bit grey,
// the grey turned into cloudiness against an estimate of the clear surface under it, and that
// resampled onto the Earth texture's cube map (EARTH_TEXTURE.md 4: the same faces, warp and
// 1-texel border), laid out as clouds.bin. The steps are tools/clouds_fetch.py's, in single
// precision and in bounded memory; test/test_clouds checks them against it.
//
// Plain C++ (no Arduino): the device (src/data/CloudData.cpp) and the host tests build it alike.
// Big buffers come from mem() (the device points it at the PSRAM).
#pragma once

#include <cstddef>
#include <cstdint>

namespace clouds {

// --- The map's format (CLOUDS.md 5) -------------------------------------------------------------
constexpr uint32_t kMagic = 0x4350564fu;  // "OVPC"
constexpr uint16_t kVersion = 1;
constexpr int kHeaderBytes = 64;
// Level 0 and 1: texels a face edge. They must match the Earth texture's levels (the globe draws a
// map only over a texture its size): a build for a 640 texture sets OVERPASS_CLOUD_N0=640.
#ifndef OVERPASS_CLOUD_N0
#define OVERPASS_CLOUD_N0 512
#endif
constexpr int kN0 = OVERPASS_CLOUD_N0, kN1 = OVERPASS_CLOUD_N0 / 4;
constexpr int kStride0 = kN0 + 2, kStride1 = kN1 + 2;
constexpr size_t kFace0 = (size_t)kStride0 * kStride0, kFace1 = (size_t)kStride1 * kStride1;
constexpr size_t kOffset0 = kHeaderBytes, kOffset1 = kOffset0 + 6 * kFace0;
constexpr size_t kMapBytes = kOffset1 + 6 * kFace1;  // 1,686,640 at 512; 2,630,488 at 640
constexpr float kWarpC0 = 1.2f, kWarpC1 = -0.2f;
// Header fields (little-endian): magic 0, version 4, header bytes 6, bytes a texel 8, levels 9,
// source 10, frame time 12 (u32 Unix UTC), level L at 16 + 12 L (u16 N, u16 stride, u32 face
// bytes, u32 offset), warp 40 (2 x f32), total bytes 48, and the levels' CRC-32 at 52 (0 when not
// set; the flash cache sets it).
constexpr int kHdrFrame = 12, kHdrSource = 10, kHdrTotal = 48, kHdrCrc = 52;

enum Source : uint16_t { kNone = 0, kNoaa = 1, kEumetsat = 2 };
const char *sourceName(uint16_t s);  // "NOAA GMGSI", "EUMETSAT", "none"

// The image asked for: 2048 x 1024, 0.176 degree a pixel.
constexpr int kSrcW = 2048, kSrcH = 1024;

// --- Memory ---------------------------------------------------------------------------------------
struct Mem {
    void *(*alloc)(size_t bytes);  // nullptr when there is no room
    void (*free)(void *p);
};
// malloc and free unless set.
Mem &mem();
// Called every few rows of the long loops (the device: a tick off for the idle task); nullptr for none.
extern void (*yieldHook)();

// --- Decode ---------------------------------------------------------------------------------------
// A PNG of exactly w x h, 8 bits a channel, not interlaced, grey, grey + alpha, RGB, RGBA or
// palette, into w * h grey bytes as Pillow's convert("L") makes them (alpha 0 -> 255, no data, as
// clouds_fetch.py's load_grey). grey must hold pngGreyBytes(w, h): a grey PNG is inflated
// straight into it, a filter byte a row more than the image. At most 90 KB of scratch from mem()
// (8 KB + a row for grey). nullptr, or why not.
constexpr size_t pngGreyBytes(int w, int h) { return (size_t)(w + 1) * h; }
const char *decodePng(const uint8_t *png, size_t n, uint8_t *grey, int w, int h);
// The PNG's size (from IHDR), false if it isn't one.
bool pngSize(const uint8_t *png, size_t n, int &w, int &h);

// --- Land -----------------------------------------------------------------------------------------
// Land (1) or sea for each pixel of a w x h latitude-longitude image, from lib/globe's land mask
// as clouds_fetch.py's equirect_land: bits row-major, bit x & 31 of word (y * w + x) / 32. Made
// once (w * h / 8 bytes: 256 KB at 2048 x 1024).
bool makeLand(uint32_t *bits, int w, int h);

// --- Grey to cloudiness (CLOUDS.md 4.3) -----------------------------------------------------------
// In place: grey (brighter = colder, 254-255 no data) becomes round(255 c / 2), c the cloudiness
// in [0, 2], 0 where there is no data. src: kEumetsat maps its grey onto NOAA's scale first.
// land from makeLand at the same size. w a multiple of 256, h = w / 2. About 0.7 MB of scratch
// from mem(). nullptr, or why not.
const char *cloudiness(uint8_t *img, int w, int h, const uint32_t *land, uint16_t src);

// --- Onto the cube (CLOUDS.md 4.4) ----------------------------------------------------------------
// Fills map (kMapBytes) with the header and levels 0 (512) and 1 (128) from the w x h
// cloudiness image: level 0's texels the mean of 2 x 2 bilinear samples, level 1's of 8 x 8 (on
// one shared grid of 1040 x 1040 samples a face). The CRC field is left 0. 70 KB of scratch from
// mem(). nullptr, or why not.
const char *buildCube(const uint8_t *cloud, int w, int h, uint8_t *map, uint32_t frameUnix, uint16_t src);

// --- The map's header -----------------------------------------------------------------------------
// True if map (n bytes) is a whole map of this layout (the CRC checked if it is set).
bool mapLooksRight(const uint8_t *map, size_t n);
uint32_t mapFrame(const uint8_t *map);
uint16_t mapSource(const uint8_t *map);
uint32_t mapCrc(const uint8_t *map);  // the levels' CRC-32 as computed now
void setMapCrc(uint8_t *map);

// --- Time and the server's answer -----------------------------------------------------------------
// Unix seconds of a UTC date and time.
int64_t unixTime(int y, int mo, int d, int h, int mi, int s);
// The frame GeoServer chose, from its Warning header ("99 Default value used:
// time=2026-11-28T02:00:00.000Z ..." or "Nearest value used"); 0 if none is named.
uint32_t frameFromWarning(const char *warning);

}  // namespace clouds
