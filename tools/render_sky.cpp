// Renders the all-sky dome (lib/sky; DESIGN.md 7.2) on the host into a PNG, to look at.
//
//   g++ -std=c++17 -O2 -Ilib/astro/src -Ilib/sky/src tools/render_sky.cpp lib/sky/src/sky.cpp
//       lib/astro/src/astro.cpp -o render_sky
//   ./render_sky 2026-11-28T18:00:00Z [--lat 55.8642 --lon -4.2518 --alt 40] [--size 720]
//       [--east-right] [--mag 6.0] [--out sky.png]
//
// The time is UTC (ISO 8601 with a Z, or Unix seconds). The default observer is DESIGN.md 11's
// Glasgow test point. Azimuthal equidistant, zenith at the centre, north up, east on the LEFT
// (the sky seen looking up) unless --east-right. Drawn: the sky's colour from the Sun's height,
// 30 and 60 degree rings, constellation lines (as great circles, cut at the horizon) with the
// best-known constellations' abbreviations, the stars (size and colour from V and B-V) with the
// brightest named, the Moon with its phase turned towards the Sun, the planets labelled, and
// N/E/S/W. While lib/sky has no star catalogue (docs/LICENSES.md "Sky") the line stars are drawn
// as plain dots instead; -DSKY_STARS_INC='"FILE"' compiles in a table from tools/gen_stars.py --out
// for a private look.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "astro.h"
#include "sky.h"

namespace {

// --- A canvas of float RGB, with antialiased dots and lines ------------------------------------
struct Canvas {
    int w, h;
    std::vector<float> px;  // RGB 0..1
    Canvas(int w_, int h_) : w(w_), h(h_), px(static_cast<size_t>(w_) * h_ * 3, 0.0f) {}
    void blend(int x, int y, uint32_t rgb, float a) {
        if (x < 0 || y < 0 || x >= w || y >= h || a <= 0) return;
        if (a > 1) a = 1;
        float* p = &px[(static_cast<size_t>(y) * w + x) * 3];
        const float c[3] = {((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f};
        for (int k = 0; k < 3; ++k) p[k] += (c[k] - p[k]) * a;
    }
    void add(int x, int y, uint32_t rgb, float a) {  // additive, for star glows
        if (x < 0 || y < 0 || x >= w || y >= h || a <= 0) return;
        float* p = &px[(static_cast<size_t>(y) * w + x) * 3];
        p[0] = std::min(1.0f, p[0] + ((rgb >> 16) & 255) / 255.0f * a);
        p[1] = std::min(1.0f, p[1] + ((rgb >> 8) & 255) / 255.0f * a);
        p[2] = std::min(1.0f, p[2] + (rgb & 255) / 255.0f * a);
    }
    // A soft disc of radius r (pixels), full inside, a pixel's ramp at the edge.
    void disc(float cx, float cy, float r, uint32_t rgb, float alpha = 1.0f) {
        const int x0 = static_cast<int>(std::floor(cx - r - 1)), x1 = static_cast<int>(std::ceil(cx + r + 1));
        const int y0 = static_cast<int>(std::floor(cy - r - 1)), y1 = static_cast<int>(std::ceil(cy + r + 1));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float d = std::sqrt((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
                const float a = std::min(1.0f, std::max(0.0f, r + 0.5f - d));
                if (r < 1.0f) blend(x, y, rgb, alpha * a * r);  // small stars: fainter, not smaller
                else blend(x, y, rgb, alpha * a);
            }
    }
    // Wu-style line: distance to the segment, a pixel wide.
    void line(float ax, float ay, float bx, float by, uint32_t rgb, float alpha, float width = 1.0f) {
        const int x0 = static_cast<int>(std::floor(std::min(ax, bx) - width - 1)), x1 = static_cast<int>(std::ceil(std::max(ax, bx) + width + 1));
        const int y0 = static_cast<int>(std::floor(std::min(ay, by) - width - 1)), y1 = static_cast<int>(std::ceil(std::max(ay, by) + width + 1));
        const float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float px_ = x + 0.5f, py_ = y + 0.5f;
                float t = l2 > 0 ? ((px_ - ax) * dx + (py_ - ay) * dy) / l2 : 0;
                t = std::min(1.0f, std::max(0.0f, t));
                const float qx = ax + t * dx - px_, qy = ay + t * dy - py_;
                const float d = std::sqrt(qx * qx + qy * qy);
                blend(x, y, rgb, alpha * std::min(1.0f, std::max(0.0f, width * 0.5f + 0.5f - d)));
            }
    }
    void circle(float cx, float cy, float r, uint32_t rgb, float alpha) {
        const int n = std::max(64, static_cast<int>(r * 0.8f));
        for (int i = 0; i < n; ++i) {
            const float a0 = 6.2831853f * i / n, a1 = 6.2831853f * (i + 1) / n;
            line(cx + r * std::cos(a0), cy + r * std::sin(a0), cx + r * std::cos(a1), cy + r * std::sin(a1), rgb, alpha);
        }
    }
};

// --- A 5 x 7 font (capitals, digits, a little punctuation), drawn at a whole-number scale ----------
const char* glyph(char c) {
    // Seven rows of five columns each, '#' lit.
    switch (c) {
        case 'A': return " ### #   ##   #######   ##   ##   #";
        case 'B': return "#### #   ##   ##### #   ##   ##### ";
        case 'C': return " ### #   ##    #    #    #   # ### ";
        case 'D': return "#### #   ##   ##   ##   ##   ##### ";
        case 'E': return "######    #    #### #    #    #####";
        case 'F': return "######    #    #### #    #    #    ";
        case 'G': return " ### #   ##    # ####   ##   # ####";
        case 'H': return "#   ##   ##   #######   ##   ##   #";
        case 'I': return " ###   #    #    #    #    #   ### ";
        case 'J': return "  ###   #    #    #    # #  #  ##  ";
        case 'K': return "#   ##  # # #  ##   # #  #  # #   #";
        case 'L': return "#    #    #    #    #    #    #####";
        case 'M': return "#   ### ### # ## # ##   ##   ##   #";
        case 'N': return "#   ##   ###  ## # ##  ###   ##   #";
        case 'O': return " ### #   ##   ##   ##   ##   # ### ";
        case 'P': return "#### #   ##   ##### #    #    #    ";
        case 'Q': return " ### #   ##   ##   ## # ##  #  ## #";
        case 'R': return "#### #   ##   ##### # #  #  # #   #";
        case 'S': return " #####    #     ###     #    ##### ";
        case 'T': return "#####  #    #    #    #    #    #  ";
        case 'U': return "#   ##   ##   ##   ##   ##   # ### ";
        case 'V': return "#   ##   ##   ##   ##   # # #   #  ";
        case 'W': return "#   ##   ##   ## # ## # ### ###   #";
        case 'X': return "#   ##   # # #   #   # # #   ##   #";
        case 'Y': return "#   ##   # # #   #    #    #    #  ";
        case 'Z': return "#####    #   #   #   #   #    #####";
        case '0': return " ### #   ##  ### # ###  ##   # ### ";
        case '1': return "  #   ##    #    #    #    #   ### ";
        case '2': return " ### #   #    #   #   #   #   #####";
        case '3': return " ### #   #    #  ##     ##   # ### ";
        case '4': return "   #   ##  # # #  # #####   #    # ";
        case '5': return "######    ####     #    ##   # ### ";
        case '6': return "  ##  #   #    #### #   ##   # ### ";
        case '7': return "#####    #   #   #   #    #    #   ";
        case '8': return " ### #   ##   # ### #   ##   # ### ";
        case '9': return " ### #   ##   # ####    #   #  ##  ";
        case '-': return "                ###                ";
        case ':': return "      ##   ##        ##   ##       ";
        case '.': return "                          ##   ##  ";
        case ',': return "                     ##   ##  #    ";
        case '/': return "    #    #   #   #   #   #    #    ";
        case '(': return "   #   #   #    #    #     #     # ";
        case ')': return " #     #     #    #    #   #   #   ";
        case '+': return "       #    #  #####  #    #       ";
        case '%': return "##  ###  #   #   #   #   #  ###  ##";
        default: return nullptr;  // space and anything else: blank
    }
}

void text(Canvas& cv, float x, float y, const std::string& s, uint32_t rgb, int scale = 1, float alpha = 1.0f) {
    int cx = static_cast<int>(x), cy = static_cast<int>(y);
    for (char ch : s) {
        const char c = static_cast<char>(ch >= 'a' && ch <= 'z' ? ch - 32 : ch);
        const char* g = glyph(c);
        if (g)
            for (int r = 0; r < 7; ++r)
                for (int k = 0; k < 5; ++k)
                    if (g[r * 5 + k] == '#')
                        for (int dy = 0; dy < scale; ++dy)
                            for (int dx = 0; dx < scale; ++dx) cv.blend(cx + k * scale + dx, cy + r * scale + dy, rgb, alpha);
        cx += 6 * scale;
    }
}
float textWidth(const std::string& s, int scale = 1) { return static_cast<float>(s.size() * 6 * scale - scale); }

// --- PNG (RGB, zlib stored blocks), as tools/render_globe.cpp -------------------------------------
uint32_t crcTable[256];
uint32_t crc(const uint8_t* p, size_t n, uint32_t c = 0xFFFFFFFFu) {
    for (size_t i = 0; i < n; ++i) c = crcTable[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c;
}
void be32(std::vector<uint8_t>& v, uint32_t x) {
    for (int s = 24; s >= 0; s -= 8) v.push_back(static_cast<uint8_t>(x >> s));
}
void chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    be32(out, static_cast<uint32_t>(data.size()));
    std::vector<uint8_t> td(type, type + 4);
    td.insert(td.end(), data.begin(), data.end());
    out.insert(out.end(), td.begin(), td.end());
    be32(out, crc(td.data(), td.size()) ^ 0xFFFFFFFFu);
}
bool writePng(const char* path, const Canvas& cv) {
    for (uint32_t n = 0; n < 256; ++n) {
        uint32_t c = n;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crcTable[n] = c;
    }
    std::vector<uint8_t> raw;
    for (int y = 0; y < cv.h; ++y) {
        raw.push_back(0);
        for (int x = 0; x < cv.w; ++x)
            for (int k = 0; k < 3; ++k) {
                const float v = cv.px[(static_cast<size_t>(y) * cv.w + x) * 3 + k];
                raw.push_back(static_cast<uint8_t>(std::min(255.0f, std::max(0.0f, v * 255.0f + 0.5f))));
            }
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    for (size_t off = 0; off < raw.size();) {
        const size_t n = std::min<size_t>(65535, raw.size() - off);
        z.push_back(off + n >= raw.size() ? 1 : 0);
        z.push_back(static_cast<uint8_t>(n & 0xff));
        z.push_back(static_cast<uint8_t>(n >> 8));
        z.push_back(static_cast<uint8_t>(~n & 0xff));
        z.push_back(static_cast<uint8_t>((~n >> 8) & 0xff));
        z.insert(z.end(), raw.begin() + off, raw.begin() + off + n);
        off += n;
    }
    be32(z, (b << 16) | a);
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    std::vector<uint8_t> ihdr;
    be32(ihdr, static_cast<uint32_t>(cv.w));
    be32(ihdr, static_cast<uint32_t>(cv.h));
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk(out, "IHDR", ihdr);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    return std::fclose(f) == 0 && ok;
}

uint32_t mix(uint32_t a, uint32_t b, float t) {
    t = std::min(1.0f, std::max(0.0f, t));
    uint32_t o = 0;
    for (int s = 16; s >= 0; s -= 8) {
        const float v = ((a >> s) & 255) + t * ((((b >> s) & 255)) - static_cast<float>((a >> s) & 255));
        o |= static_cast<uint32_t>(v + 0.5f) << s;
    }
    return o;
}

// The sky's colour at the zenith and the horizon for a Sun altitude.
void skyColours(float sunAlt, uint32_t& zenith, uint32_t& horizon) {
    const uint32_t nightZ = 0x03060d, nightH = 0x0a1020, twiZ = 0x0c1a3a, twiH = 0x2a3f6e, dayZ = 0x2f6fb8, dayH = 0x8fb9e3;
    if (sunAlt <= -18) zenith = nightZ, horizon = nightH;
    else if (sunAlt <= -6) zenith = mix(nightZ, twiZ, (sunAlt + 18) / 12), horizon = mix(nightH, twiH, (sunAlt + 18) / 12);
    else zenith = mix(twiZ, dayZ, (sunAlt + 6) / 10), horizon = mix(twiH, dayH, (sunAlt + 6) / 10);
}

double parseTime(const char* s) {
    char* end = nullptr;
    const double v = std::strtod(s, &end);
    if (end && *end == '\0') return v;
    std::tm tm{};
    if (std::sscanf(s, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) < 5) {
        std::fprintf(stderr, "bad time: %s\n", s);
        std::exit(2);
    }
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    return static_cast<double>(timegm(&tm));
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr,
                     "usage: %s UTC_TIME [--lat D --lon D --alt M] [--size N] [--east-right] [--mag M] [--out FILE.png]\n",
                     argv[0]);
        return 2;
    }
    const double unix = parseTime(argv[1]);
    astro::Observer obs{55.8642, -4.2518, 40.0};
    int size = 720;
    bool eastLeft = true;
    float magLimit = 6.0f;
    const char* out = "sky.png";
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? argv[++i] : (std::fprintf(stderr, "%s needs a value\n", a.c_str()), std::exit(2), ""); };
        if (a == "--lat") obs.latDeg = std::atof(next());
        else if (a == "--lon") obs.lonDeg = std::atof(next());
        else if (a == "--alt") obs.altM = std::atof(next());
        else if (a == "--size") size = std::atoi(next());
        else if (a == "--east-right") eastLeft = false;
        else if (a == "--mag") magLimit = static_cast<float>(std::atof(next()));
        else if (a == "--out") out = next();
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }
    const double jd = astro::jdFromUnix(unix);
    Canvas cv(size, size);
    sky::Dome dome;
    dome.cx = dome.cy = size * 0.5f;
    dome.radius = size * 0.5f - 34;
    dome.eastLeft = eastLeft;

    // Once a frame: the frame for the moment, the Sun, the Moon, the planets.
    const sky::Mat3f toHorizon = sky::j2000ToHorizon(jd, obs);
    float sunAlt, sunAz;
    sky::altAz(sky::sunHorizon(jd, obs), sunAlt, sunAz);
    const sky::MoonView moon = sky::moonView(jd, obs);
    sky::Planet planets[sky::kPlanetCount];
    sky::planets(jd, planets);

    // The sky: a gradient from the horizon up, darker away from the Sun.
    uint32_t zen, hor;
    skyColours(sunAlt, zen, hor);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const float dx = x + 0.5f - dome.cx, dy = y + 0.5f - dome.cy, r = std::sqrt(dx * dx + dy * dy) / dome.radius;
            float* p = &cv.px[(static_cast<size_t>(y) * size + x) * 3];
            const uint32_t c = r <= 1.0f ? mix(zen, hor, r * r) : 0x101214;
            p[0] = ((c >> 16) & 255) / 255.0f, p[1] = ((c >> 8) & 255) / 255.0f, p[2] = (c & 255) / 255.0f;
        }
    cv.circle(dome.cx, dome.cy, dome.radius * 2 / 3, 0x6f8fb0, 0.25f);  // 30 degrees
    cv.circle(dome.cx, dome.cy, dome.radius / 3, 0x6f8fb0, 0.25f);      // 60 degrees
    cv.circle(dome.cx, dome.cy, dome.radius, 0x9fb4c4, 0.7f);

    // Constellation lines: great circles, a point every degree or so, cut at the horizon.
    std::vector<sky::Vec3f> verts(sky::lineVertexCount());
    sky::lineVerticesToFrame(toHorizon, verts.data());
    for (int s = 0; s < sky::lineSegmentCount(); ++s) {
        int ia, ib;
        sky::lineSegment(s, ia, ib);
        const sky::Vec3f a = verts[ia], b = verts[ib];
        if (a.z < 0 && b.z < 0) continue;
        const float ang = std::acos(std::min(1.0f, std::max(-1.0f, sky::dot(a, b))));
        const int n = std::max(1, static_cast<int>(ang / (1.0f * 3.14159265f / 180)));
        float px = 0, py = 0;
        bool prev = false;
        for (int k = 0; k <= n; ++k) {
            const float t = static_cast<float>(k) / n;
            sky::Vec3f v = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
            const float l = std::sqrt(sky::dot(v, v));
            v = {v.x / l, v.y / l, v.z / l};
            float x, y;
            const bool up = sky::domeProject(dome, v, x, y);
            if (up && prev) cv.line(px, py, x, y, 0x5f86b8, 0.55f);
            px = x, py = y, prev = up;
        }
    }
    // The best-known constellations' abbreviations.
    for (int c = 0; c < sky::constellationCount(); ++c) {
        if (sky::constellationRank(c) > 1) continue;
        float x, y;
        if (!sky::domeProject(dome, toHorizon.apply(sky::constellationLabelJ2000(c)), x, y)) continue;
        const std::string ab = sky::constellationAbbr(c);
        text(cv, x - textWidth(ab) / 2, y - 3, ab, 0x7fa3d1, 1, 0.75f);
    }

    // Stars, faintest first so the bright ones draw over them; or the line stars as dots.
    const int nStars = sky::starsBrighterThan(magLimit);
    if (nStars > 0) {
        std::vector<sky::Vec3f> enu(nStars);
        sky::starsToFrame(toHorizon, nStars, enu.data());
        for (int i = nStars - 1; i >= 0; --i) {
            float x, y;
            if (!sky::domeProject(dome, enu[i], x, y)) continue;
            const float m = sky::starMag(i);
            // Faint near the horizon (extinction), as the eye sees them.
            float alt, az;
            sky::altAz(enu[i], alt, az);
            const float ext = static_cast<float>(astro::extinction(std::max(1.0f, alt)));
            const float r = sky::starRadius(m + ext, magLimit, 0.6f, 4.5f);
            cv.disc(x, y, r, sky::bvToRgb(sky::starBV(i)));
            if (m < 1.5f) cv.disc(x, y, r * 2.2f, sky::bvToRgb(sky::starBV(i)), 0.12f);
        }
        for (int k = 0; k < sky::namedStarCount(); ++k) {
            const int i = sky::namedStarIndex(k);
            if (sky::starMag(i) > 1.6f && std::strcmp(sky::starName(i), "Polaris")) continue;
            float x, y;
            if (!sky::domeProject(dome, enu[i], x, y)) continue;
            text(cv, x + 6, y + 3, sky::starName(i), 0xbfc9d6, 1, 0.85f);
        }
    } else {
        for (const sky::Vec3f& v : verts) {
            float x, y;
            if (sky::domeProject(dome, v, x, y)) cv.disc(x, y, 1.4f, 0xe8eef6);
        }
    }

    // Planets.
    for (const sky::Planet& p : planets) {
        float x, y;
        if (!sky::domeProject(dome, toHorizon.apply(p.dir), x, y)) continue;
        const float r = sky::starRadius(static_cast<float>(p.mag), magLimit, 0.6f, 4.5f) + 0.8f;
        cv.disc(x, y, r, p.rgb);
        cv.disc(x, y, r * 2.0f, p.rgb, 0.15f);
        char label[48];
        std::snprintf(label, sizeof label, "%s %.1f", p.name, p.mag);
        text(cv, x + 7, y - 9, label, 0xffd27a, 1);
    }

    // The Moon: a lit sphere, its terminator from the phase, its bright limb towards the Sun.
    {
        float x, y;
        if (sky::domeProject(dome, moon.enu, x, y)) {
            const float R = 11.0f;
            const float limb = sky::domeAngleTowards(dome, moon.enu, moon.sunEnu);
            const float psi = std::acos(std::max(-1.0f, std::min(1.0f, 2 * moon.illuminated - 1)));  // phase angle
            const float sx = std::sin(psi), sz = std::cos(psi);  // the Sun in the disc's frame (u to the limb)
            const float cl = std::cos(limb), sl = std::sin(limb);
            for (int py = static_cast<int>(y - R - 2); py <= static_cast<int>(y + R + 2); ++py)
                for (int px = static_cast<int>(x - R - 2); px <= static_cast<int>(x + R + 2); ++px) {
                    const float dx = (px + 0.5f - x) / R, dy = (py + 0.5f - y) / R, d2 = dx * dx + dy * dy;
                    if (d2 > 1.0f + 2.0f / R) continue;
                    const float edge = std::min(1.0f, std::max(0.0f, (1.0f - std::sqrt(d2)) * R + 0.5f));
                    const float u = dx * cl + dy * sl, v = -dx * sl + dy * cl;
                    (void)v;
                    const float nz = std::sqrt(std::max(0.0f, 1.0f - d2));
                    const float lit = u * sx + nz * sz;
                    const float shade = std::min(1.0f, std::max(0.0f, lit * 4.0f + 0.5f));
                    cv.blend(px, py, mix(0x2a2c31, 0xf4f1e6, shade), edge);
                }
            char label[48];
            std::snprintf(label, sizeof label, "MOON %d%%", static_cast<int>(moon.illuminated * 100 + 0.5f));
            text(cv, x + R + 5, y - 3, label, 0xf4f1e6, 1);
        }
    }

    // N, E, S, W outside the horizon.
    const char* card[4] = {"N", "E", "S", "W"};
    for (int k = 0; k < 4; ++k) {
        const sky::Vec3f v = sky::fromAltAz(0, 90.0f * k);
        float x, y;
        sky::domeProject(dome, v, x, y);
        const float ox = (x - dome.cx) / dome.radius, oy = (y - dome.cy) / dome.radius;
        x = dome.cx + ox * (dome.radius + 17), y = dome.cy + oy * (dome.radius + 17);
        text(cv, x - 5, y - 7, card[k], 0xffffff, 2);
    }

    // What and when.
    char title[96];
    const std::time_t t = static_cast<std::time_t>(unix);
    std::tm g;
    gmtime_r(&t, &g);
    std::snprintf(title, sizeof title, "%04d-%02d-%02d %02d:%02d UTC", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour,
                  g.tm_min);
    text(cv, 8, 8, title, 0xdfe8f2, 1);
    std::snprintf(title, sizeof title, "%.4f, %.4f  SUN %.1f", obs.latDeg, obs.lonDeg, sunAlt);
    text(cv, 8, 18, title, 0x9fb4c4, 1);
    if (nStars == 0) text(cv, 8, size - 14, "NO STAR CATALOGUE: LINE STARS ONLY", 0x9fb4c4, 1);

    if (!writePng(out, cv)) {
        std::fprintf(stderr, "cannot write %s\n", out);
        return 1;
    }
    std::printf("%s: sun %.1f, moon alt %.1f az %.1f lit %.2f %s; %d stars\n", out, sunAlt, moon.altDeg, moon.azDeg,
                moon.illuminated, moon.waxing ? "waxing" : "waning", nStars);
    for (const sky::Planet& p : planets) {
        float alt, az;
        sky::altAz(toHorizon.apply(p.dir), alt, az);
        std::printf("  %-8s alt %6.1f az %6.1f mag %5.2f lit %.2f\n", p.name, alt, az, p.mag, p.illuminated);
    }
    return 0;
}
