// A small cloud map in clouds.bin's layout (docs/CLOUDS.md 5), made from a hash, for test_globe and
// tools/globe_pie_check: two levels with synth_earth.h's N (32 and 8 texels a face), so that it
// fits synth_earth.h's texture as the real map fits earth.bin. Every byte the same on every machine.
//   plausible (wild false): clear sky and cloud in patches of 4 x 4 level-0 texels (one on level 1),
//              each patch's cloudiness anywhere from thin to the coldest tops, a little texture in it;
//              about a third clear.
//   wild: every texel anything, for checking that the assembly reads every byte where the C does.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "synth_earth.h"

namespace synth_clouds {

constexpr int kN[2] = {synth_earth::kN[0], synth_earth::kN[1]};

inline std::vector<uint8_t> make(uint32_t seed = 1, bool wild = false) {
    constexpr uint32_t kHeader = 64;
    uint32_t offset[2], faceBytes[2];
    uint32_t total = kHeader;
    for (int l = 0; l < 2; ++l) {
        const uint32_t st = kN[l] + 2;
        faceBytes[l] = st * st;
        offset[l] = total;
        total += 6 * faceBytes[l];
    }
    std::vector<uint8_t> b(total, 0);
    auto put16 = [&b](size_t at, uint16_t v) { std::memcpy(&b[at], &v, 2); };
    auto put32 = [&b](size_t at, uint32_t v) { std::memcpy(&b[at], &v, 4); };
    auto putf = [&b](size_t at, float v) { std::memcpy(&b[at], &v, 4); };
    std::memcpy(&b[0], "OVPC", 4);
    put16(4, 1), put16(6, (uint16_t)kHeader);
    b[8] = 1, b[9] = 2;
    put16(10, 1);              // NOAA GMGSI
    put32(12, 1795831200u);    // 28 Nov 2026 02:00 UTC
    for (int l = 0; l < 2; ++l) {
        put16(16 + 12 * l, (uint16_t)kN[l]);
        put16(18 + 12 * l, (uint16_t)(kN[l] + 2));
        put32(20 + 12 * l, faceBytes[l]);
        put32(24 + 12 * l, offset[l]);
    }
    putf(40, 1.2f), putf(44, -0.2f);
    put32(48, total);
    for (int l = 0; l < 2; ++l) {
        const int st = kN[l] + 2;
        for (int f = 0; f < 6; ++f)
            for (int j = 0; j < st; ++j)
                for (int i = 0; i < st; ++i) {
                    const uint32_t h = synth_earth::hash(seed * 0x9E3779B9u ^ synth_earth::hash((uint32_t)(((l * 8 + f) * 64 + j) * 64 + i)));
                    uint8_t v = (uint8_t)h;
                    if (!wild) {
                        const int cell = l == 0 ? 4 : 1;
                        const uint32_t ph = synth_earth::hash(seed + 77u + (uint32_t)((f * 16 + j / cell) * 16 + i / cell));
                        const int base = (ph % 3) == 0 ? 0 : 20 + (int)((ph >> 8) % 236);
                        int x = base ? base + (int)((h >> 8) % 41) - 20 : (int)((h >> 8) % 7) == 0 ? (int)(h % 9) : 0;
                        v = (uint8_t)(x < 0 ? 0 : x > 255 ? 255 : x);
                    }
                    b[offset[l] + (size_t)f * faceBytes[l] + (size_t)j * st + i] = v;
                }
    }
    return b;
}

}  // namespace synth_clouds
