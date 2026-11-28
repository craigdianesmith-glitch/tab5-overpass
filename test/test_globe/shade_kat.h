// Rays from a real frame (the ISS's view at 16:04:30 UTC on 27 Nov 2026, 1280x720, the grid's
// rows at y = 40, 180, 360 and 680: space, glow, limb, land, coast and the terminator), their
// ShadeParams
// written as exact hex floats so that every compiler starts from the same bits. test_globe
// shades them with the host's C and tools/globe_pie_check (check kat) with the P4's C and its
// assembly under qemu: all three must give kExpected, the hash of the four spans' colours; and
// with synth_earth.h's texture (seed 1) at level 0 then level 1, the look texLook() gives,
// kExpectedTex: the colours and each ray's TexRay (0x72a936dd, the colours alone, until the
// thinner haze of 28 Nov 2026; 0x03dbd799 until the darker night of 28 Nov 2026).
#pragma once

#include <cstdint>

#include "globe_kernels.h"

namespace shade_kat {

struct Span {
    globe::kernels::ShadeParams p;
    float u0, du;
    int n;
};

constexpr int kSpans = 4;
constexpr uint32_t kExpected = 0x91282c44;
constexpr uint32_t kExpectedTex = 0x04eaf4b5;
// With synth_clouds.h's map (seed 1) over that texture as well, globe.cpp's cloud look: levels 0
// and 1, without and with the shadows (cloudsLook()), the colours and TexRay (0x5ac6e58c until the
// darker night and the clouds' light table of 28 Nov 2026).
constexpr uint32_t kExpectedClouds = 0xef6a268c;

// globe.cpp's look for the textured shading, every switch on.
inline void texLook(globe::kernels::TexParams& tp) {
    tp.flags = globe::kernels::kTexRelief | globe::kernels::kTexLights | globe::kernels::kTexGlint;
    tp.reliefGain = 1, tp.darkest = 0.25f;
    tp.nightMul = {0.045f, 0.050f, 0.060f}, tp.lightColour = {1.0f, 0.82f, 0.55f}, tp.lightGain = 0.9f;
    tp.glintColour = {0.42f, 0.40f, 0.35f}, tp.glintMin = 0.6f;
}

// globe.cpp's clouds (earthLevel) from a map that fits the texture's level: the far rays (past
// edge 0.8) from level 1 with level 0.
inline bool cloudsLook(globe::kernels::ShadeParams& p, const uint8_t* map, int level, bool shadows) {
    globe::kernels::TexParams& tp = p.tex;
    const uint8_t *c0, *c1;
    int n0, n1;
    int32_t fb0, fb1;
    if (!globe::kernels::cloudLevel(map, 0, c0, n0, fb0) || !globe::kernels::cloudLevel(map, 1, c1, n1, fb1)) return false;
    tp.cloud = level ? c1 : c0, tp.cloudFaceBytes = level ? fb1 : fb0, tp.cloudRowBytes = (level ? n1 : n0) + 2;
    tp.cloudFar = level ? nullptr : c1, tp.cloudFarFaceBytes = fb1, tp.cloudFarRowBytes = n1 + 2;
    tp.cloudFarK = 0.05f;  // the rim's rays (synth_earth.h's texels are too big for globe.cpp's rule)
    tp.cloudTab = globe::kernels::cloudTable();
    tp.flags |= globe::kernels::kTexClouds | (shadows ? globe::kernels::kTexShadows : 0u);
    static globe::kernels::CloudLight light;  // the clouds' light by the Sun's height, for this look
    globe::kernels::cloudLight(p, light);
    tp.cloudLight = &light;
    return true;
}

inline void spans(Span out[kSpans]) {
    {  // grid row 10 (y = 40): 41 rays
        globe::kernels::ShadeParams& p = out[0].p;
        float& u0 = out[0].u0;
        float& du = out[0].du;
        int& n = out[0].n;
        p.E = {0x1.5218e8p-1, -0x1.6449c8p-5, 0x1.ab2028p-1};
        p.right2 = {0x1.0d30cap-3, 0x1.fee4a4p+0, 0x0p+0};
        p.fwd = {-0x1.3d826ap-1, 0x1.4e97b8p-5, -0x1.911dd4p-1};
        p.sun = {0x1.9f5b5cp-2, -0x1.adcb54p-1, -0x1.725ab4p-2};
        p.satDir = {0x1.3d826ap-1, -0x1.4e97b8p-5, 0x1.911dd4p-1};
        p.A = {-0x1.6a3366p+0, 0x1.7db048p-4, 0x1.f034a8p-2};
        p.K1 = 0x1.1233ep-3, p.invGlow = 0x1.192b46p+5, p.cosFoot = 0x1.e0d298p-1;
        p.tw = 0x1.ac260ap-4, p.invTw = 0x1.3223p+2, p.landScale = 0x1p-16;
        p.eR = 0x1p-27, p.eF = -0x1.109978p+0, p.eA = -0x1.1174c8p-1, p.v2 = 0x1.fe641ap-2;
        p.nO = {0x1.757576p+0, 0x1.6babacp+2, 0x1.181818p+2};
        p.dN = {0x1.565656p+0, 0x1.5bdbd8p+1, 0x1.37374p-1};
        p.dO = {0x1.181818p+2, 0x1.5p+4, 0x1.ee0e0ep+3};
        p.dD = {0x1.3effp+2, 0x1.5bdbd8p+2, -0x1.5e1e1cp+2};
        p.atm = {0x1.afcfdp+3, 0x1.481818p+5, 0x1.a0404p+4};
        p.space = {0x1.565656p+0, 0x1.da5a5ap+1, 0x1.27a7a8p+1};
        p.footAdd = {0x1.f1f1f2p-2, 0x1.3c3c3cp+0, 0x1.757576p-1};
        u0 = -0x1.697828p-3, du = 0x1.212cecp-7, n = 41;
    }
    {  // grid row 45 (y = 180): 139 rays
        globe::kernels::ShadeParams& p = out[1].p;
        float& u0 = out[1].u0;
        float& du = out[1].du;
        int& n = out[1].n;
        p.E = {0x1.5218e8p-1, -0x1.6449c8p-5, 0x1.ab2028p-1};
        p.right2 = {0x1.0d30cap-3, 0x1.fee4a4p+0, 0x0p+0};
        p.fwd = {-0x1.3d826ap-1, 0x1.4e97b8p-5, -0x1.911dd4p-1};
        p.sun = {0x1.9f5b5cp-2, -0x1.adcb54p-1, -0x1.725ab4p-2};
        p.satDir = {0x1.3d826ap-1, -0x1.4e97b8p-5, 0x1.911dd4p-1};
        p.A = {-0x1.24aa8p+0, 0x1.3469ap-4, -0x1.5486d4p-3};
        p.K1 = 0x1.1233ep-3, p.invGlow = 0x1.192b46p+5, p.cosFoot = 0x1.e0d298p-1;
        p.tw = 0x1.ac260ap-4, p.invTw = 0x1.3223p+2, p.landScale = 0x1p-16;
        p.eR = 0x1p-27, p.eF = -0x1.109978p+0, p.eA = -0x1.cb37c8p-1, p.v2 = 0x1.42fb56p-3;
        p.nO = {0x1.757576p+0, 0x1.6babacp+2, 0x1.181818p+2};
        p.dN = {0x1.565656p+0, 0x1.5bdbd8p+1, 0x1.37374p-1};
        p.dO = {0x1.181818p+2, 0x1.5p+4, 0x1.ee0e0ep+3};
        p.dD = {0x1.3effp+2, 0x1.5bdbd8p+2, -0x1.5e1e1cp+2};
        p.atm = {0x1.afcfdp+3, 0x1.481818p+5, 0x1.a0404p+4};
        p.space = {0x1.565656p+0, 0x1.da5a5ap+1, 0x1.27a7a8p+1};
        p.footAdd = {0x1.f1f1f2p-2, 0x1.3c3c3cp+0, 0x1.757576p-1};
        u0 = -0x1.37c46ep-1, du = 0x1.212cecp-7, n = 139;
    }
    {  // grid row 90 (y = 360): 165 rays
        globe::kernels::ShadeParams& p = out[2].p;
        float& u0 = out[2].u0;
        float& du = out[2].du;
        int& n = out[2].n;
        p.E = {0x1.5218e8p-1, -0x1.6449c8p-5, 0x1.ab2028p-1};
        p.right2 = {0x1.0d30cap-3, 0x1.fee4a4p+0, 0x0p+0};
        p.fwd = {-0x1.3d826ap-1, 0x1.4e97b8p-5, -0x1.911dd4p-1};
        p.sun = {0x1.9f5b5cp-2, -0x1.adcb54p-1, -0x1.725ab4p-2};
        p.satDir = {0x1.3d826ap-1, -0x1.4e97b8p-5, 0x1.911dd4p-1};
        p.A = {-0x1.3d826ap-1, 0x1.4e97b8p-5, -0x1.911dd4p-1};
        p.K1 = 0x1.1233ep-3, p.invGlow = 0x1.192b46p+5, p.cosFoot = 0x1.e0d298p-1;
        p.tw = 0x1.ac260ap-4, p.invTw = 0x1.3223p+2, p.landScale = 0x1p-16;
        p.eR = 0x1p-27, p.eF = -0x1.109978p+0, p.eA = -0x1.109978p+0, p.v2 = 0x0p+0;
        p.nO = {0x1.757576p+0, 0x1.6babacp+2, 0x1.181818p+2};
        p.dN = {0x1.565656p+0, 0x1.5bdbd8p+1, 0x1.37374p-1};
        p.dO = {0x1.181818p+2, 0x1.5p+4, 0x1.ee0e0ep+3};
        p.dD = {0x1.3effp+2, 0x1.5bdbd8p+2, -0x1.5e1e1cp+2};
        p.atm = {0x1.afcfdp+3, 0x1.481818p+5, 0x1.a0404p+4};
        p.space = {0x1.565656p+0, 0x1.da5a5ap+1, 0x1.27a7a8p+1};
        p.footAdd = {0x1.f1f1f2p-2, 0x1.3c3c3cp+0, 0x1.757576p-1};
        u0 = -0x1.72818ep-1, du = 0x1.212cecp-7, n = 165;
    }
    {  // grid row 170 (y = 680): 41 rays
        globe::kernels::ShadeParams& p = out[3].p;
        float& u0 = out[3].u0;
        float& du = out[3].du;
        int& n = out[3].n;
        p.E = {0x1.5218e8p-1, -0x1.6449c8p-5, 0x1.ab2028p-1};
        p.right2 = {0x1.0d30cap-3, 0x1.fee4a4p+0, 0x0p+0};
        p.fwd = {-0x1.3d826ap-1, 0x1.4e97b8p-5, -0x1.911dd4p-1};
        p.sun = {0x1.9f5b5cp-2, -0x1.adcb54p-1, -0x1.725ab4p-2};
        p.satDir = {0x1.3d826ap-1, -0x1.4e97b8p-5, 0x1.911dd4p-1};
        p.A = {0x1.95e4f4p-1, -0x1.abbba8p-5, -0x1.453d6ep+0};
        p.K1 = 0x1.1233ep-3, p.invGlow = 0x1.192b46p+5, p.cosFoot = 0x1.e0d298p-1;
        p.tw = 0x1.ac260ap-4, p.invTw = 0x1.3223p+2, p.landScale = 0x1p-16;
        p.eR = 0x1p-27, p.eF = -0x1.109978p+0, p.eA = -0x1.1174c6p-1, p.v2 = 0x1.fe641ap-2;
        p.nO = {0x1.757576p+0, 0x1.6babacp+2, 0x1.181818p+2};
        p.dN = {0x1.565656p+0, 0x1.5bdbd8p+1, 0x1.37374p-1};
        p.dO = {0x1.181818p+2, 0x1.5p+4, 0x1.ee0e0ep+3};
        p.dD = {0x1.3effp+2, 0x1.5bdbd8p+2, -0x1.5e1e1cp+2};
        p.atm = {0x1.afcfdp+3, 0x1.481818p+5, 0x1.a0404p+4};
        p.space = {0x1.565656p+0, 0x1.da5a5ap+1, 0x1.27a7a8p+1};
        p.footAdd = {0x1.f1f1f2p-2, 0x1.3c3c3cp+0, 0x1.757576p-1};
        u0 = -0x1.697828p-3, du = 0x1.212cecp-7, n = 41;
    }
}

// FNV-1a over the rays' TexRay (the texture's per-pixel detail), field by field.
inline uint32_t hashRays(const globe::kernels::TexRay* x, int n, uint32_t h) {
    for (int i = 0; i < n; ++i)
        for (uint32_t v : {(uint32_t)x[i].iu, (uint32_t)x[i].iv, (uint32_t)x[i].g, (uint32_t)x[i].m, (uint32_t)x[i].face})
            h = (h ^ v) * 16777619u;
    return h;
}

// FNV-1a over the spans' r, g and b, in order.
inline uint32_t hash(const int16_t* r, const int16_t* g, const int16_t* b, int n, uint32_t h = 2166136261u) {
    for (int i = 0; i < n; ++i)
        for (int16_t v : {r[i], g[i], b[i]}) h = (h ^ (uint16_t)v) * 16777619u;
    return h;
}

}  // namespace shade_kat
