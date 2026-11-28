// A small Earth texture in earth.bin's format (docs/EARTH_TEXTURE.md 10), made from a hash, for
// test_globe and tools/globe_pie_check: two levels, 32 and 8 texels a face, with seas (relief code
// 255), land with slopes, and towns. Every byte is the same on every machine (integer hashing,
// and floats only from exact conversions and correctly rounded divisions).
//   plausible (wild false): land and sea in patches, slopes and lights as the real file has them.
//   wild: every texel word and relief table entry anything (entry 255 too), for checking the
//         assembly reads every field where the C does.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace synth_earth {

constexpr int kN[2] = {32, 8};
constexpr uint32_t kHeader = 8192;

inline uint32_t hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

inline std::vector<uint8_t> make(uint32_t seed = 1, bool wild = false) {
    uint32_t offset[2], faceBytes[2];
    uint32_t total = kHeader;
    for (int l = 0; l < 2; ++l) {
        const uint32_t st = kN[l] + 2;
        faceBytes[l] = 4 * st * st;
        offset[l] = total;
        total += 6 * faceBytes[l];
    }
    std::vector<uint8_t> b(total, 0);
    auto put32 = [&b](size_t at, uint32_t v) { std::memcpy(&b[at], &v, 4); };
    auto putf = [&b](size_t at, float v) { std::memcpy(&b[at], &v, 4); };
    std::memcpy(&b[0], "OVPE", 4);
    b[4] = 1, b[6] = kHeader & 255, b[7] = kHeader >> 8, b[8] = 4, b[9] = 2;
    putf(12, 1.2f), putf(16, -0.2f), putf(20, 5.67f), putf(24, 0.75f);
    put32(28, total);
    for (int l = 0; l < 2; ++l) {
        const uint32_t st = kN[l] + 2;
        put32(32 + 16 * l, (uint32_t)kN[l] | (st << 16));
        put32(36 + 16 * l, faceBytes[l]);
        put32(40 + 16 * l, offset[l]);
    }
    // The relief table: slopes up to 1.6 either way along each axis, land 1; 255 water, flat.
    for (int c = 0; c < 256; ++c) {
        const uint32_t h = hash(seed * 7919u + (uint32_t)c);
        float al = (float)((int)(h % 3201u) - 1600) / 1000.0f, be = (float)((int)((h >> 12) % 3201u) - 1600) / 1000.0f;
        float land = 1.0f, extra = 0.0f;
        if (c == 0) al = be = 0;
        if (c == 255) al = be = land = 0;
        if (wild) {  // anything at all, the water's entry too
            al = (float)((int)(h % 20001u) - 10000) / 997.0f;
            be = (float)((int)(hash(h) % 20001u) - 10000) / 991.0f;
            land = (float)(hash(h + 1) % 2001u) / 1000.0f;
            extra = 3.0f;
        }
        putf(128 + 16 * c, al), putf(132 + 16 * c, be), putf(136 + 16 * c, land), putf(140 + 16 * c, extra);
        putf(4224 + 4 * c, (float)(c * c) / 65025.0f);
    }
    for (int l = 0; l < 2; ++l) {
        const int st = kN[l] + 2;
        for (int f = 0; f < 6; ++f)
            for (int j = 0; j < st; ++j)
                for (int i = 0; i < st; ++i) {
                    const uint32_t h = hash(seed ^ hash((uint32_t)(((l * 8 + f) * 64 + j) * 64 + i)));
                    uint32_t w = h;
                    if (!wild) {
                        // Land and sea in patches of 4 x 4 level-0 texels (one texel on level 1).
                        const int cell = l == 0 ? 4 : 1;
                        const bool land = (hash(seed + (uint32_t)((f * 16 + j / cell) * 16 + i / cell)) & 3) != 0;
                        const uint32_t colour = land ? (h & 0xFFFFu) : (0x2A00u | (h & 0x1Fu));  // the sea bluish
                        const uint32_t relief = land ? ((h >> 16) % 255u) : 255u;                // a land code 0..254
                        const uint32_t lights = land && ((h >> 24) & 7) == 0 ? (h >> 8) & 255u : 0u;
                        w = colour | (relief << 16) | (lights << 24);
                    }
                    put32(offset[l] + (size_t)f * faceBytes[l] + 4 * ((size_t)j * st + i), w);
                }
    }
    return b;
}

}  // namespace synth_earth
