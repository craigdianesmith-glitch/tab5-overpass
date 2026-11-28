// Renders the satellite's-view globe (lib/globe) on the host into a PNG, and times it.
//
//   g++ -std=c++17 -O2 -Ilib/astro/src -Ilib/sgp4/src -Ilib/globe/src tools/render_globe.cpp
//       lib/globe/src/*.cpp lib/astro/src/*.cpp lib/sgp4/src/*.cpp -o render_globe
//   ./render_globe OMM_CSV_FILE NORAD UNIX_TIME LAT LON ALT_M
//       [--mode sat|chase] [--yaw D] [--pitch D] [--zoom Z] [--step 0-4] [--blend 0|1] [--land 0|1]
//       [--size WxH] [--reps N] [--frames N --every SECONDS] [--earth EARTH_BIN] [--relief 0|1]
//       [--lights 0|1] [--glint 0|1] [--detail PX] [--clouds CLOUDS_BIN] [--shadows 0|1] [--far TEXELS]
//       [--out FILE.png]
//   ./render_globe --scene NAME [the options above]     tools/preview_earth.py's and
//       tools/preview_clouds.py's scenes, for comparing their looks with lib/globe's: the satellite 420
//       km over the scene's place, the Sun by preview_earth.py's own formula at its time; NAME list
//       for the names
//
// --earth: the Earth texture (docs/EARTH_TEXTURE.md), the whole of earth.bin read into memory.
// --detail: Style::earthDetailPx (the texture's per-pixel detail where a texel is smaller; 0 none).
// --clouds: a cloud map (docs/CLOUDS.md 5: tools/clouds_fetch.py's clouds.bin) over the texture,
// Style::clouds; --shadows 1 with their shadows and relief (Style::cloudShadows); --far
// Style::cloudFarTexels.
// --frames N --every S: N frames S seconds of simulated time apart (FILE_00.png ...), each
// scene built afresh at its own time as the device does every frame (at 60x, 30 s of
// simulated time is half a second of real time).
//
// OMM_CSV_FILE: CelesTrak's elements as CSV (FORMAT=csv), header line and all.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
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

// tools/preview_earth.py's scenes and its Sun (the Astronomical Almanac's low-precision formula
// and GMST), so that the two renderers can be compared frame for frame.
struct PreviewScene {
    const char* name;
    bool chase;
    double lat, lon;
    int y, mo, d, h, mi;
    float zoom;
    float north = 0.6f;  // the heading: east plus this much north
};
const PreviewScene kScenes[] = {
    {"glasgow_day", false, 55.86, -4.25, 2026, 11, 28, 12, 0, 1},
    {"alps_morning", false, 46.3, 9.0, 2026, 11, 28, 8, 30, 1},
    {"himalaya_morning", false, 29.5, 85.0, 2026, 11, 28, 3, 30, 1},
    {"cairo_night", false, 30.04, 31.24, 2026, 11, 28, 20, 0, 1},
    {"tokyo_night", false, 35.68, 139.7, 2026, 11, 28, 13, 0, 1},
    {"europe_dusk", false, 50.0, 10.0, 2026, 11, 28, 15, 0, 1},
    {"outside_zoom4", false, 35.0, 15.0, 2026, 11, 28, 17, 0, 4},
    {"outside_zoom12", false, 20.0, 30.0, 2026, 11, 28, 18, 0, 12},
    {"atlantic_glint", false, 2.0, -5.0, 2026, 11, 28, 12, 0, 1},
    {"chase_alps", true, 47.5, 6.0, 2026, 11, 28, 8, 30, 1},
    // tools/preview_clouds.py's (its europe_dusk is the one above): over Glasgow at noon and at
    // 02:00 UTC (the cloud frame's own time, night), the mid-Atlantic in the afternoon, and from
    // outside heading north-north-east towards Scotland (its chase_scotland).
    {"glasgow_noon", false, 55.86, -4.25, 2026, 11, 28, 12, 0, 1},
    {"glasgow_night", false, 55.86, -4.25, 2026, 11, 28, 2, 0, 1},
    {"atlantic", false, 42.0, -32.0, 2026, 11, 28, 14, 0, 1},
    {"chase_scotland", true, 54.0, -9.0, 2026, 11, 28, 11, 0, 1, 2.22f},
    // From outside at night (over France at 22:00 UTC, heading north-east over the Low Countries'
    // lights) and at dusk (over Glasgow at 16:04 UTC, tools/globe_prof's frame).
    {"chase_night", true, 45.5, 2.0, 2026, 11, 28, 22, 0, 1},
    {"chase_dusk", true, 55.86, -4.25, 2026, 11, 28, 16, 4, 1},
};

void previewSun(const PreviewScene& p, double out[3]) {
    const double kD = 3.14159265358979323846 / 180;
    const int a = (14 - p.mo) / 12, yy = p.y + 4800 - a, mm = p.mo + 12 * a - 3;
    const long jdn = p.d + (153 * mm + 2) / 5 + 365L * yy + yy / 4 - yy / 100 + yy / 400 - 32045;
    const double jd = jdn - 0.5 + (p.h + p.mi / 60.0) / 24.0, n = jd - 2451545.0;
    const double L = std::fmod(280.460 + 0.9856474 * n, 360) * kD, g = std::fmod(357.528 + 0.9856003 * n, 360) * kD;
    const double lam = L + 1.915 * kD * std::sin(g) + 0.020 * kD * std::sin(2 * g);
    const double eps = (23.439 - 0.0000004 * n) * kD;
    const double v[3] = {std::cos(lam), std::cos(eps) * std::sin(lam), std::sin(eps) * std::sin(lam)};
    const double gmst = std::fmod(280.46061837 + 360.98564736629 * n, 360) * kD;
    const double c = std::cos(gmst), s = std::sin(gmst);
    out[0] = c * v[0] + s * v[1], out[1] = -s * v[0] + c * v[1], out[2] = v[2];
}

}  // namespace

int main(int argc, char** argv) {
    const bool preview = argc > 1 && !std::strcmp(argv[1], "--scene");
    if (preview && (argc < 3 || !std::strcmp(argv[2], "list"))) {
        for (const PreviewScene& p : kScenes) std::printf("%s\n", p.name);
        return argc < 3 ? 2 : 0;
    }
    if (!preview && argc < 7) {
        std::fprintf(stderr,
                     "usage: %s OMM_CSV NORAD UNIX_TIME LAT LON ALT_M [--mode sat|chase] [--yaw D] [--pitch D] "
                     "[--zoom Z] [--step N] [--blend 0|1] [--land 0|1] [--size WxH] [--reps N] "
                     "[--frames N --every S] [--earth EARTH_BIN] [--relief 0|1] [--lights 0|1] [--glint 0|1] [--detail PX] "
                     "[--out FILE.png]\n       %s --scene NAME|list [options]\n",
                     argv[0], argv[0]);
        return 2;
    }
    const unsigned norad = preview ? 0 : (unsigned)std::strtoul(argv[2], nullptr, 10);
    const double unixTime = preview ? 0 : std::atof(argv[3]);
    astro::Observer home{preview ? 0 : std::atof(argv[4]), preview ? 0 : std::atof(argv[5]),
                         preview ? 0 : std::atof(argv[6])};
    globe::View view;
    globe::Style style;
    int w = 1280, h = 720, reps = 1, frames = 1;
    double every = 30;
    const char* out = "globe.png";
    std::vector<uint8_t> earth, clouds;
    const PreviewScene* scene0 = nullptr;
    if (preview) {
        for (const PreviewScene& p : kScenes)
            if (!std::strcmp(p.name, argv[2])) scene0 = &p;
        if (!scene0) {
            std::fprintf(stderr, "no scene %s (--scene list)\n", argv[2]);
            return 2;
        }
        view.mode = scene0->chase ? globe::ViewMode::Chase : globe::ViewMode::Satellite;
        view.zoom = scene0->zoom;
    }
    for (int i = preview ? 3 : 7; i + 1 < argc; i += 2) {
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
        else if (!std::strcmp(argv[i], "--relief")) style.earthRelief = std::atoi(argv[i + 1]) != 0;
        else if (!std::strcmp(argv[i], "--lights")) style.earthLights = std::atoi(argv[i + 1]) != 0;
        else if (!std::strcmp(argv[i], "--glint")) style.earthGlint = std::atoi(argv[i + 1]) != 0;
        else if (!std::strcmp(argv[i], "--detail")) style.earthDetailPx = (float)std::atof(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--earth")) {
            std::ifstream in(argv[i + 1], std::ios::binary);
            earth.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            if (earth.size() < 8192) {
                std::fprintf(stderr, "can't read the Earth texture %s\n", argv[i + 1]);
                return 1;
            }
        }
        else if (!std::strcmp(argv[i], "--clouds")) {
            std::ifstream in(argv[i + 1], std::ios::binary);
            clouds.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            if (clouds.size() < 64) {
                std::fprintf(stderr, "can't read the cloud map %s\n", argv[i + 1]);
                return 1;
            }
        }
        else if (!std::strcmp(argv[i], "--shadows")) style.cloudShadows = std::atoi(argv[i + 1]) != 0;
        else if (!std::strcmp(argv[i], "--far")) style.cloudFarTexels = (float)std::atof(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--size")) std::sscanf(argv[i + 1], "%dx%d", &w, &h);
        else if (!std::strcmp(argv[i], "--out")) out = argv[i + 1];
        else {
            std::fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (!earth.empty()) style.earth = earth.data();  // a vector's data: aligned well past 16 bytes
    if (!clouds.empty()) style.clouds = clouds.data();
    static globe::Scene scene;  // 12 KB: not on the stack
    std::vector<uint16_t> px((size_t)w * h);
    globe::Frame frame{px.data(), w, h, w, false};
    if (preview) {
        // preview_earth.py's scene: the satellite 420 km over the place, heading east-north-east.
        const globe::Vec3f up = globe::fromLatLon((float)scene0->lat, (float)scene0->lon);
        scene.satValid = true;
        scene.sat = up * (1.0f + 420.0f / globe::kEarthRadiusKm);
        scene.satVel = globe::normalize(globe::cross(globe::Vec3f{0, 0, 1}, up) + globe::Vec3f{0, 0, scene0->north});
        double sun[3];
        previewSun(*scene0, sun);
        scene.sun = {(float)sun[0], (float)sun[1], (float)sun[2]};
        globe::RenderInfo info;
        globe::render(scene, view, frame, &info, &style);
        std::printf("%s: earth %.2f ms, %u rays, %dx%d blocks, level %d%s\n", scene0->name, info.usEarth / 1000.0,
                    info.earthSamples, info.blockSize, info.blockSize, info.earthLevel,
                    info.clouds ? (style.cloudShadows ? ", clouds and shadows" : ", clouds") : "");
        if (!writePng(out, px, w, h)) {
            std::fprintf(stderr, "can't write %s\n", out);
            return 1;
        }
        std::printf("wrote %s\n", out);
        return 0;
    }
    const std::string line = findLine(argv[1], norad);
    std::string why;
    auto sat = line.empty() ? nullptr : astro::Satellite::fromCsv(line, &why);
    if (!sat) {
        std::fprintf(stderr, "no usable elements for %u in %s %s\n", norad, argv[1], why.c_str());
        return 1;
    }

    const double jd = astro::jdFromUnix(unixTime);
    auto b0 = std::chrono::steady_clock::now();
    globe::buildScene(*sat, home, jd, scene);
    auto b1 = std::chrono::steady_clock::now();
    globe::buildScene(*sat, home, jd + 1.0 / 86400.0, scene);  // the next second: the track reused
    auto b2 = std::chrono::steady_clock::now();
    globe::buildScene(*sat, home, jd, scene);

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
