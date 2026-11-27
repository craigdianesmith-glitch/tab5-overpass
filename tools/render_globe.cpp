// Renders the satellite's-view globe (lib/globe) on the host into a PNG, and times it.
//
//   g++ -std=c++17 -O2 -Ilib/astro/src -Ilib/sgp4/src -Ilib/globe/src tools/render_globe.cpp
//       lib/globe/src/*.cpp lib/astro/src/*.cpp lib/sgp4/src/*.cpp -o render_globe
//   ./render_globe OMM_CSV_FILE NORAD UNIX_TIME LAT LON ALT_M
//       [--mode sat|chase] [--yaw D] [--pitch D] [--zoom Z] [--step 0-4] [--blend 0|1] [--land 0|1]
//       [--size WxH] [--reps N] [--frames N --every SECONDS] [--out FILE.png]
//
// --frames N --every S: N frames S seconds of simulated time apart (FILE_00.png ...), each
// scene built afresh at its own time as the device does every frame (at 60x, 30 s of
// simulated time is half a second of real time).
//
// OMM_CSV_FILE: CelesTrak's elements as CSV (FORMAT=csv), header line and all.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "globe.h"
#include "globe_scene.h"
#include "satellite.h"

namespace {

// --- A PNG writer: RGB, zlib "stored" blocks (no compression), so nothing else is needed. --
uint32_t crcTable[256];
void makeCrcTable() {
    for (uint32_t n = 0; n < 256; ++n) {
        uint32_t c = n;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crcTable[n] = c;
    }
}
uint32_t crc(const uint8_t* p, size_t n, uint32_t c = 0xFFFFFFFFu) {
    for (size_t i = 0; i < n; ++i) c = crcTable[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c;
}
void be32(std::vector<uint8_t>& v, uint32_t x) {
    for (int s = 24; s >= 0; s -= 8) v.push_back((uint8_t)(x >> s));
}
void chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    be32(out, (uint32_t)data.size());
    std::vector<uint8_t> td(type, type + 4);
    td.insert(td.end(), data.begin(), data.end());
    out.insert(out.end(), td.begin(), td.end());
    be32(out, crc(td.data(), td.size()) ^ 0xFFFFFFFFu);
}
bool writePng(const char* path, const std::vector<uint16_t>& px, int w, int h) {
    makeCrcTable();
    std::vector<uint8_t> raw;
    raw.reserve((size_t)h * (w * 3 + 1));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        for (int x = 0; x < w; ++x) {
            const uint16_t c = px[(size_t)y * w + x];
            const int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
            raw.push_back((uint8_t)((r << 3) | (r >> 2)));
            raw.push_back((uint8_t)((g << 2) | (g >> 4)));
            raw.push_back((uint8_t)((b << 3) | (b >> 2)));
        }
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    for (size_t off = 0; off < raw.size() || off == 0;) {
        const size_t n = std::min<size_t>(65535, raw.size() - off);
        z.push_back(off + n >= raw.size() ? 1 : 0);
        z.push_back((uint8_t)(n & 0xff));
        z.push_back((uint8_t)(n >> 8));
        z.push_back((uint8_t)(~n & 0xff));
        z.push_back((uint8_t)((~n >> 8) & 0xff));
        z.insert(z.end(), raw.begin() + off, raw.begin() + off + n);
        off += n;
        if (n == 0) break;
    }
    be32(z, (b << 16) | a);
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    std::vector<uint8_t> ihdr;
    be32(ihdr, (uint32_t)w);
    be32(ihdr, (uint32_t)h);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk(out, "IHDR", ihdr);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    return std::fclose(f) == 0 && ok;
}

std::string findLine(const char* path, unsigned norad) {
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // NORAD_CAT_ID is the 12th field.
        std::vector<std::string> f;
        size_t s = 0;
        for (;;) {
            const size_t e = line.find(',', s);
            f.push_back(line.substr(s, e == std::string::npos ? std::string::npos : e - s));
            if (e == std::string::npos) break;
            s = e + 1;
        }
        if (f.size() >= 12 && std::strtoul(f[11].c_str(), nullptr, 10) == norad) return line;
    }
    return {};
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 7) {
        std::fprintf(stderr,
                     "usage: %s OMM_CSV NORAD UNIX_TIME LAT LON ALT_M [--mode sat|chase] [--yaw D] [--pitch D] "
                     "[--zoom Z] [--step N] [--blend 0|1] [--land 0|1] [--size WxH] [--reps N] "
                     "[--frames N --every S] [--out FILE.png]\n",
                     argv[0]);
        return 2;
    }
    const unsigned norad = (unsigned)std::strtoul(argv[2], nullptr, 10);
    const double unixTime = std::atof(argv[3]);
    astro::Observer home{std::atof(argv[4]), std::atof(argv[5]), std::atof(argv[6])};
    globe::View view;
    globe::Style style;
    int w = 1280, h = 720, reps = 1, frames = 1;
    double every = 30;
    const char* out = "globe.png";
    for (int i = 7; i + 1 < argc; i += 2) {
        if (!std::strcmp(argv[i], "--mode"))
            view.mode = !std::strcmp(argv[i + 1], "chase") ? globe::ViewMode::Chase : globe::ViewMode::Satellite;
        else if (!std::strcmp(argv[i], "--yaw")) view.yawDeg = (float)std::atof(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--blend")) style.blend = std::atoi(argv[i + 1]) != 0;
        else if (!std::strcmp(argv[i], "--frames")) frames = std::max(1, std::atoi(argv[i + 1]));
        else if (!std::strcmp(argv[i], "--every")) every = std::atof(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--pitch")) view.pitchDeg = (float)std::atof(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--zoom")) view.zoom = (float)std::atof(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--step")) style.shadeStep = std::atoi(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--reps")) reps = std::atoi(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--land")) style.land = std::atoi(argv[i + 1]) != 0;
        else if (!std::strcmp(argv[i], "--size")) std::sscanf(argv[i + 1], "%dx%d", &w, &h);
        else if (!std::strcmp(argv[i], "--out")) out = argv[i + 1];
        else {
            std::fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }
    const std::string line = findLine(argv[1], norad);
    std::string why;
    auto sat = line.empty() ? nullptr : astro::Satellite::fromCsv(line, &why);
    if (!sat) {
        std::fprintf(stderr, "no usable elements for %u in %s %s\n", norad, argv[1], why.c_str());
        return 1;
    }

    static globe::Scene scene;  // 12 KB: not on the stack
    const double jd = astro::jdFromUnix(unixTime);
    auto b0 = std::chrono::steady_clock::now();
    globe::buildScene(*sat, home, jd, scene);
    auto b1 = std::chrono::steady_clock::now();
    globe::buildScene(*sat, home, jd + 1.0 / 86400.0, scene);  // the next second: the track reused
    auto b2 = std::chrono::steady_clock::now();
    globe::buildScene(*sat, home, jd, scene);

    std::vector<uint16_t> px((size_t)w * h);
    globe::Frame frame{px.data(), w, h, w, false};
    for (int fr = 0; fr < frames; ++fr) {
    if (fr > 0) globe::buildScene(*sat, home, jd + fr * every / 86400.0, scene);
    globe::RenderInfo info;
    uint64_t best = ~0ull, sum = 0;
    for (int r = 0; r < reps; ++r) {
        globe::render(scene, view, frame, &info, &style);
        best = std::min<uint64_t>(best, info.usTotal);
        sum += info.usTotal;
    }
    float lat, lon;
    globe::toLatLon(globe::normalize(scene.sat), lat, lon);
    const double altKm = globe::length(scene.sat) * globe::kEarthRadiusKm - globe::kEarthRadiusKm;
    std::printf("%s at %.2f, %.2f, %.0f km; zoom %.2f yaw %.1f pitch %.1f; focal %.1f px, disc %.1f px\n",
                sat->name().c_str(), lat, lon, altKm, view.zoom, view.yawDeg, view.pitchDeg, info.focalPx,
                info.discRadiusPx);
    std::printf("scene: first build %.2f ms (%d track points), next second %.3f ms\n",
                std::chrono::duration<double, std::milli>(b1 - b0).count(), scene.trackCount,
                std::chrono::duration<double, std::milli>(b2 - b1).count());
    std::printf("render: %.2f ms best, %.2f ms mean of %d (space+earth %.2f [%u samples, %dx%d blocks], stars %.2f, "
                "lines+markers %.2f [%u segments])\n",
                best / 1000.0, sum / 1000.0 / reps, reps, info.usEarth / 1000.0, info.earthSamples, info.blockSize,
                info.blockSize, info.usStars / 1000.0, info.usLines / 1000.0, info.segments);
    std::printf("markers: home %s (%.0f, %.0f), sub-point %s (%.0f, %.0f), satellite %s (%.0f, %.0f)\n",
                info.home.visible ? "shown" : "hidden", info.home.x, info.home.y,
                info.subPoint.visible ? "shown" : "hidden", info.subPoint.x, info.subPoint.y,
                info.satellite.visible ? "shown" : "hidden", info.satellite.x, info.satellite.y);
    std::string name = out;
    if (frames > 1) {
        char sfx[16];
        std::snprintf(sfx, sizeof sfx, "_%02d", fr);
        const size_t dot = name.rfind(".png");
        name.insert(dot == std::string::npos ? name.size() : dot, sfx);
    }
    if (!writePng(name.c_str(), px, w, h)) {
        std::fprintf(stderr, "can't write %s\n", name.c_str());
        return 1;
    }
    std::printf("wrote %s\n", name.c_str());
    }
    return 0;
}
