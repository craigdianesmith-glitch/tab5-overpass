// The pass search's assembly (lib/astro/src/fast_orbit_p4.S) against its C twins
// (FastOrbit::positionFromC, FastSky::elevationC and seenC, pathAtC), bit for bit, under qemu
// (see run.sh).
// Built for RV32 with -DASTRO_ASM, so positionFrom() and elevation() are the device's
// dispatch and astro::useAsm picks the assembly or the C.
//
//   check orbits SEED SATS STARTS STEPS   invented elements (SATS of them): STARTS starts each,
//                                         STEPS positions from each over 0..3 days, every
//                                         position and its elevation from a random observer,
//                                         plus the Sun, the Moon and points near the observer;
//                                         and each position, those near the observer and one in
//                                         line with the Sun through FastSky::seen at levels 0-2
//                                         with a random pass's settings
//   check csv STARTS STEPS                the same for the OMM CSV lines on stdin (header first)
//   check paths SEED N                    the path's interpolation (pathAtC) against its assembly
//                                         over N random paths
//   check passes SEED SATS                findPasses, assembly against C, invented elements, a
//                                         random observer and settings each: identical lists
//   check passescsv SEED                  the same for the OMM CSV on stdin
//   check digest SEED SATS                for each satellite, its constants and a hash of the C's
//                                         positions and elevations from them; check redigest
//                                         the hashes again from a digest's constants on stdin
//                                         (the host's C against the P4's: builds without the
//                                         assembly too)
//   check bench WHAT N ASM                for instruction counts (run.sh COUNT=1): WHAT is pos
//                                         (positionFrom), el (elevation), search (48 hours of
//                                         findPasses for an ISS-like orbit, N times), searchcsv
//                                         (48 hours for N satellites on stdin, 0 all), predict
//                                         (the device's whole prediction for the satellites on
//                                         stdin: their brightness, the naked eye at Bortle 5, the
//                                         first 50 naked-eye passes' tracks), parse (only reading
//                                         them, to take off predict's count); ASM 0 or 1
//
// Exits 0 only if nothing differs.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "fast_math.h"
#include "fast_orbit.h"
#include "passes.h"
#include "satellite.h"

using namespace astro;

namespace {

uint32_t g_seed = 1;
uint32_t rnd() {  // xorshift32
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}
double uni() { return (rnd() >> 8) * (1.0 / 16777216.0); }  // [0, 1)
double range(double lo, double hi) { return lo + (hi - lo) * uni(); }

uint32_t bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}
uint64_t bits(double d) {
    uint64_t u;
    std::memcpy(&u, &d, 8);
    return u;
}

// One invented element set as a CelesTrak OMM CSV line: mostly low orbits like the visual
// group's, some higher (up to the near-Earth model's 225-minute limit), some so low they use
// SGP4's simple model or decay within the days looked at, eccentricities up to 0.7 (some of
// which SGP4 refuses or that decay), drag of either sign.
std::string invented(int i) {
    double n;
    const double kind = uni();
    if (kind < 0.6) n = range(13.0, 16.0);
    else if (kind < 0.8) n = range(6.5, 13.0);
    else n = range(16.0, 16.6);
    double e;
    const double ek = uni();
    if (ek < 0.6) e = range(0.0, 0.01);
    else if (ek < 0.9) e = range(0.01, 0.1);
    else e = range(0.1, 0.7);
    double bstar = std::pow(10.0, range(-6.0, -2.7)) * (uni() < 0.1 ? -1 : 1);
    if (uni() < 0.05) bstar = 0;
    char line[400];
    const int day = 20 + static_cast<int>(rnd() % 8), hour = static_cast<int>(rnd() % 24);
    std::snprintf(line, sizeof line,
                  "INVENTED %d,2026-999A,2026-11-%02dT%02d:%02d:%02d.%06d,%.8f,%.8f,%.4f,%.4f,%.4f,%.4f,0,U,%d,999,1000,%.8E,%.8f,0",
                  i, day, hour, static_cast<int>(rnd() % 60), static_cast<int>(rnd() % 60), static_cast<int>(rnd() % 1000000), n, e,
                  range(0, 180), range(0, 360), range(0, 360), range(0, 360), 90000 + i, bstar, range(-1e-4, 1e-3));
    return line;
}

std::vector<std::string> stdinLines() {
    std::vector<std::string> v;
    std::string line;
    std::getline(std::cin, line);  // the header
    while (std::getline(std::cin, line))
        if (!line.empty()) v.push_back(line);
    return v;
}

Observer randomObserver() { return {range(-89.9, 89.9), range(-180, 180), range(-100, 4000)}; }

struct Tally {
    long positions = 0, refused = 0, elevations = 0, bad = 0;
    long looks = 0, seen = 0, mags = 0, margins = 0;  // FastSky::seen: calls, seen, with a magnitude, with a margin
};

void report(const char* what, const char* name, double a, double b) {
    std::printf("  DIFFERS %s (%s): C %.9g (%08x) asm %.9g (%08x)\n", what, name, a, bits(static_cast<float>(a)), b,
                bits(static_cast<float>(b)));
}

// Both elevations of r (and both ranges, with and without the range wanted).
void checkElevation(const FastSky& sky, const Vec3f& r, float seconds, Tally& t, const char* name) {
    float rc = -1, ra = -2;
    const float ec = sky.elevationC(r, seconds, &rc);
    useAsm = true;
    const float ea = sky.elevation(r, seconds, &ra);
    const float ea0 = sky.elevation(r, seconds);
    ++t.elevations;
    if (bits(ec) != bits(ea) || bits(rc) != bits(ra) || bits(ec) != bits(ea0)) {
        if (t.bad++ < 20) {
            report("elevation", name, ec, ea);
            report("range", name, rc, ra);
            std::printf("    r = %a %a %a, seconds %a\n", r.x, r.y, r.z, seconds);
        }
    }
}

// A random pass's settings for FastSky::seen: the Sun and the Moon anywhere (so every
// elevation, twilight and phase comes up), the limits anywhere or off, a standard magnitude
// or none, the Moon's share or none, the naked eye judged or not.
FastPassConsts randomPass() {
    FastPassConsts v{};
    auto direction = [](float dist, float& x, float& y, float& z) {
        const double th = range(0, kTwoPi), ph = std::acos(range(-1, 1));
        x = static_cast<float>(dist * std::sin(ph) * std::cos(th));
        y = static_cast<float>(dist * std::sin(ph) * std::sin(th));
        z = static_cast<float>(dist * std::cos(ph));
    };
    direction(static_cast<float>(range(1.47e8, 1.52e8)), v.sunX, v.sunY, v.sunZ);
    const float sn = 1.0f / std::sqrt(v.sunX * v.sunX + v.sunY * v.sunY + v.sunZ * v.sunZ);
    v.sunDirX = v.sunX * sn, v.sunDirY = v.sunY * sn, v.sunDirZ = v.sunZ * sn;
    direction(static_cast<float>(range(3.56e5, 4.07e5)), v.moonX, v.moonY, v.moonZ);
    v.minEl = (rnd() % 3) ? static_cast<float>(range(-5, 40)) : -90.0f;
    v.sunMax = (rnd() % 3) ? static_cast<float>(range(-20, 5)) : 90.0f;
    v.stdMag = (rnd() % 8) ? static_cast<float>(range(-2, 8)) : NAN;
    v.dark = static_cast<float>(bortleLimit(1 + static_cast<int>(rnd() % 9)));
    v.moonK = (rnd() % 4) ? static_cast<float>(range(0, 1.5)) : 0.0f;
    v.judge = (rnd() % 4) ? 1 : 0;
    return v;
}

// FastSky::seen, C against assembly, at each level, out[] holding sentinels it mustn't touch
// unless the C does.
// alongSun: r moved onto the line from the observer through the Sun, either side (phase angles
// near 0 and pi).
void checkSeen(const FastSky& sky, Vec3f r, float seconds, Tally& t, const char* name, bool alongSun = false) {
    const FastPassConsts v = randomPass();
    if (alongSun) {
        const Vec3f ob = sky.observerTeme(seconds);
        const float k = static_cast<float>(range(200, 3000)) * ((rnd() & 1) ? 1.0f : -1.0f);
        r = {ob.x + k * v.sunDirX, ob.y + k * v.sunDirY, ob.z + k * v.sunDirZ};
    }
    for (int level = 0; level <= 2; ++level) {
        float oc[2] = {-123.0f, -456.0f}, oa[2] = {-123.0f, -456.0f};
        const int sc = sky.seenC(r, v, seconds, level, oc);
        useAsm = true;
        const int sa = sky.seen(r, v, seconds, level, oa);
        ++t.looks;
        t.seen += sc;
        t.mags += oc[0] != -123.0f;
        t.margins += oc[1] != -456.0f;
        if (sc != sa || bits(oc[0]) != bits(oa[0]) || bits(oc[1]) != bits(oa[1])) {
            if (t.bad++ < 20) {
                std::printf("  DIFFERS seen (%s) level %d: C %d %.9g %.9g (%08x %08x), asm %d %.9g %.9g (%08x %08x)\n", name, level, sc, oc[0],
                            oc[1], bits(oc[0]), bits(oc[1]), sa, oa[0], oa[1], bits(oa[0]), bits(oa[1]));
                std::printf("    r = %a %a %a, seconds %a\n", r.x, r.y, r.z, seconds);
            }
        }
    }
}

void checkSatellite(const std::string& line, int starts, int steps, Tally& t) {
    auto sat = Satellite::fromCsv(line);
    if (!sat) return;
    FastOrbit f;
    if (!f.init(*sat)) return;
    for (int s = 0; s < starts; ++s) {
        // From the epoch to a month after it (and a little before).
        f.startAt(range(-1440.0, 30 * 1440.0));
        const Observer o = randomObserver();
        const FastSky sky(o, sat->epochJd() + range(-1, 30));
        for (int i = 0; i < steps; ++i) {
            float dt;
            const uint32_t k = rnd() % 16;
            if (k == 0) dt = 0;
            else if (k == 1) dt = static_cast<float>(range(-5, 5));
            else dt = static_cast<float>(range(0, 3 * 1440.0));
            Vec3f c{1.5f, 2.5f, 3.5f}, a{1.5f, 2.5f, 3.5f};
            const bool okC = f.positionFromC(dt, c);
            useAsm = true;
            const bool okA = f.positionFrom(dt, a);
            ++t.positions;
            t.refused += !okC;
            if (okC != okA || bits(c.x) != bits(a.x) || bits(c.y) != bits(a.y) || bits(c.z) != bits(a.z)) {
                if (t.bad++ < 20) {
                    std::printf("  DIFFERS position (%s) dt %a: C %d %.9g %.9g %.9g, asm %d %.9g %.9g %.9g\n", sat->name().c_str(), dt,
                                okC, c.x, c.y, c.z, okA, a.x, a.y, a.z);
                    std::printf("    C bits %08x %08x %08x, asm %08x %08x %08x\n", bits(c.x), bits(c.y), bits(c.z), bits(a.x),
                                bits(a.y), bits(a.z));
                }
                continue;
            }
            if (!okC) continue;
            const float seconds = dt * 60.0f;
            checkElevation(sky, c, seconds, t, sat->name().c_str());
            checkSeen(sky, c, seconds, t, sat->name().c_str());
            // Far (the Sun, the Moon) and near (just off the observer: the zenith and the
            // horizon, tiny ranges, both of fastAsin's branches and its ends).
            if (i % 4 == 0) {
                const double th = range(0, kTwoPi), ph = std::acos(range(-1, 1));
                const double dist = (rnd() & 1) ? range(1.47e8, 1.52e8) : range(3.56e5, 4.07e5);
                const Vec3f far{static_cast<float>(dist * std::sin(ph) * std::cos(th)), static_cast<float>(dist * std::sin(ph) * std::sin(th)),
                                static_cast<float>(dist * std::cos(ph))};
                checkElevation(sky, far, seconds, t, "far");
                const Vec3f ob = sky.observerTeme(seconds);
                const float d = static_cast<float>(std::pow(10.0, range(-3, 3)));
                const Vec3f nearby{ob.x + d * static_cast<float>(range(-1, 1)), ob.y + d * static_cast<float>(range(-1, 1)),
                                   ob.z + d * static_cast<float>(range(-1, 1))};
                checkElevation(sky, nearby, seconds, t, "near");
                checkSeen(sky, nearby, seconds, t, "near");
                const float up = static_cast<float>(range(0.5, 2000));
                const float nrm = std::sqrt(ob.x * ob.x + ob.y * ob.y + ob.z * ob.z);
                const Vec3f zenith{ob.x * (1 + up / nrm), ob.y * (1 + up / nrm), ob.z * (1 + up / nrm)};
                checkElevation(sky, zenith, seconds, t, "zenith");
                checkSeen(sky, zenith, seconds, t, "zenith");
                checkSeen(sky, c, seconds, t, "in line with the Sun", true);
            }
        }
    }
}

// pathAtC against astro_path_f: random knots (some not ready), spacings, starts and x (on the
// knots, between, at the ends and past them).
int checkPaths(int paths) {
    long looks = 0, placed = 0, bad = 0;
    for (int k = 0; k < paths; ++k) {
        const int n = 3 + static_cast<int>(rnd() % 60);
        std::vector<Vec3f> r(n + 1);
        std::vector<uint8_t> ready(n - 2);
        for (auto& q : r) q = {static_cast<float>(range(-8000, 8000)), static_cast<float>(range(-8000, 8000)), static_cast<float>(range(-8000, 8000))};
        for (auto& b : ready) b = (rnd() % 5) != 0;
        const FastPathConsts p{static_cast<float>(range(0, 250000)), static_cast<float>(range(1, 60)), n, ready.data(), r.data()};
        for (int j = 0; j < 200; ++j) {
            float x;
            const uint32_t kind = rnd() % 8;
            if (kind == 0) x = fmaF(static_cast<float>(rnd() % (n + 1)), p.h, p.t0);  // a knot
            else if (kind == 1) x = p.t0 + static_cast<float>(range(-2, 0)) * p.h;      // before
            else if (kind == 2) x = p.t0 + static_cast<float>(range(n, n + 2)) * p.h;   // after
            else x = p.t0 + static_cast<float>(range(0, n)) * p.h;
            Vec3f c{1.5f, 2.5f, 3.5f}, a{1.5f, 2.5f, 3.5f};
            const int okC = pathAtC(p, x, c);
            useAsm = true;
            const int okA = pathAt(p, x, a);
            ++looks;
            placed += okC;
            if (okC != okA || bits(c.x) != bits(a.x) || bits(c.y) != bits(a.y) || bits(c.z) != bits(a.z)) {
                if (bad++ < 20)
                    std::printf("  DIFFERS path: n %d t0 %a h %a x %a: C %d %08x %08x %08x, asm %d %08x %08x %08x\n", n, p.t0, p.h, x, okC, bits(c.x),
                                bits(c.y), bits(c.z), okA, bits(a.x), bits(a.y), bits(a.z));
            }
        }
    }
    std::printf("paths: %d, %ld looks (%ld placed): %ld differ\n", paths, looks, placed, bad);
    return bad ? 1 : 0;
}

int finish(const Tally& t, const char* what) {
    std::printf("%s: %ld positions (%ld refused by both), %ld elevations, %ld looks (%ld seen, %ld magnitudes, %ld margins): %ld differ\n",
                what, t.positions, t.refused, t.elevations, t.looks, t.seen, t.mags, t.margins, t.bad);
    return t.bad ? 1 : 0;
}

// Every field of a pass list, floats and doubles as bits.
std::string dump(const std::vector<Pass>& ps) {
    std::string s;
    char b[512];
    for (const Pass& p : ps) {
        std::snprintf(b, sizeof b, "%u %llx %llx %llx %llx %llx | %x %x %x %x %x %x %x %x %x %d %x %d %llx %llx %d | %zu\n", p.norad,
                      (unsigned long long)bits(p.aosJd), (unsigned long long)bits(p.losJd), (unsigned long long)bits(p.maxJd),
                      (unsigned long long)bits(p.visStartJd), (unsigned long long)bits(p.visEndJd), bits(p.maxEl), bits(p.aosAz),
                      bits(p.losAz), bits(p.maxAz), bits(p.visStartEl), bits(p.visEndEl), bits(p.visStartAz), bits(p.visEndAz),
                      bits(p.peakMag), p.visible, bits(p.bestMargin), p.nakedEye, (unsigned long long)bits(p.shadowInJd),
                      (unsigned long long)bits(p.shadowOutJd), static_cast<int>(p.visibleEnds), p.track.size());
        s += b;
        for (const PassPoint& q : p.track) {
            std::snprintf(b, sizeof b, "  %llx %x %x %x %d\n", (unsigned long long)bits(q.jd), bits(q.az), bits(q.el), bits(q.mag), q.sunlit);
            s += b;
        }
    }
    return s;
}

int checkPasses(const std::vector<std::string>& lines) {
    long sats = 0, passes = 0, visible = 0, bad = 0;
    for (const std::string& line : lines) {
        auto sat = Satellite::fromCsv(line);
        if (!sat) continue;
        const Observer o = randomObserver();
        const double j0 = sat->epochJd() + range(-1, 20);
        PassSettings set;
        set.minElevationDeg = (rnd() & 1) ? 10.0 : range(0, 30);
        set.sunMaxElevationDeg = (rnd() & 1) ? -6.0 : range(-18, 0);
        set.stdMag = (rnd() % 4) ? range(-2, 6) : NAN;
        set.bortle = static_cast<int>(rnd() % 10);
        set.keepTrack = (rnd() % 4) == 0;
        useAsm = false;
        const auto c = findPasses(*sat, o, j0, j0 + 2.0, set);
        useAsm = true;
        const auto a = findPasses(*sat, o, j0, j0 + 2.0, set);
        ++sats;
        passes += static_cast<long>(c.size());
        for (const Pass& p : c) visible += p.visible;
        if (dump(c) != dump(a)) {
            if (bad++ < 10) std::printf("  DIFFERS passes (%s): C %zu, asm %zu\n", sat->name().c_str(), c.size(), a.size());
        }
    }
    std::printf("passes: %ld satellites, %ld passes (%ld visible) from each: %ld lists differ\n", sats, passes, visible, bad);
    return bad ? 1 : 0;
}

// FNV-1a over the C's results.
uint64_t g_hash = 1469598103934665603ull;
void mix(uint32_t v) {
    for (int i = 0; i < 4; ++i) g_hash = (g_hash ^ ((v >> (8 * i)) & 0xff)) * 1099511628211ull;
}

const char* kIssLike =
    "ISS-LIKE,1998-067A,2026-11-27T12:00:00.000000,15.50000000,.00050000,51.6400,120.0000,80.0000,280.0000,0,U,25544,999,"
    "50000,.20000000E-3,.10000000E-3,0";

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: check orbits|csv|passes|passescsv|digest|bench ...\n");
        return 2;
    }
    const std::string mode = argv[1];
    auto arg = [&](int i, long def) { return argc > i ? std::strtol(argv[i], nullptr, 0) : def; };
    if (mode == "orbits") {
        g_seed = static_cast<uint32_t>(arg(2, 1));
        const int sats = static_cast<int>(arg(3, 2000)), starts = static_cast<int>(arg(4, 3)), steps = static_cast<int>(arg(5, 200));
        Tally t;
        for (int i = 0; i < sats; ++i) checkSatellite(invented(i), starts, steps, t);
        return finish(t, "invented orbits");
    }
    if (mode == "csv") {
        const int starts = static_cast<int>(arg(2, 20)), steps = static_cast<int>(arg(3, 500));
        Tally t;
        for (const std::string& line : stdinLines()) checkSatellite(line, starts, steps, t);
        return finish(t, "orbits from stdin");
    }
    if (mode == "paths") {
        g_seed = static_cast<uint32_t>(arg(2, 1));
        return checkPaths(static_cast<int>(arg(3, 2000)));
    }
    if (mode == "passes") {
        g_seed = static_cast<uint32_t>(arg(2, 1));
        std::vector<std::string> lines;
        for (int i = 0, n = static_cast<int>(arg(3, 200)); i < n; ++i) lines.push_back(invented(i));
        return checkPasses(lines);
    }
    if (mode == "passescsv") {
        g_seed = static_cast<uint32_t>(arg(2, 1));
        return checkPasses(stdinLines());
    }
    if (mode == "digest" || mode == "redigest") {
        // The host's C against the P4's. digest: one line a satellite, its float constants
        // (worked out in double through this platform's libm) and a hash of the C's positions
        // and elevations from them. redigest: the same hashes from the constants on stdin (a
        // digest's lines), so both platforms start from the same bits.
        std::vector<std::pair<FastOrbitConsts, FastSkyConsts>> sets;
        if (mode == "digest") {
            g_seed = static_cast<uint32_t>(arg(2, 1));
            for (int i = 0, sats = static_cast<int>(arg(3, 300)); i < sats; ++i) {
                auto sat = Satellite::fromCsv(invented(i));
                FastOrbit f;
                if (!sat || !f.init(*sat)) continue;
                f.startAt(range(-1440.0, 30 * 1440.0));
                const FastSky sky(randomObserver(), sat->epochJd() + range(-1, 30));
                sets.emplace_back(f.consts(), sky.consts());
            }
        } else {
            std::string line;
            while (std::getline(std::cin, line)) {
                FastOrbitConsts k;
                FastSkyConsts q;
                uint32_t* w = reinterpret_cast<uint32_t*>(&k);
                const char* c = line.c_str();
                char* e;
                for (size_t j = 0; j < sizeof k / 4; ++j, c = e) w[j] = static_cast<uint32_t>(std::strtoul(c, &e, 16));
                w = reinterpret_cast<uint32_t*>(&q);
                for (size_t j = 0; j < sizeof q / 4; ++j, c = e) w[j] = static_cast<uint32_t>(std::strtoul(c, &e, 16));
                sets.emplace_back(k, q);
            }
        }
        long points = 0;
        for (size_t i = 0; i < sets.size(); ++i) {
            FastOrbit f;
            f.setConsts(sets[i].first);
            const FastSky sky(sets[i].second);
            g_seed = static_cast<uint32_t>(i * 2654435761u + 1);
            g_hash = 1469598103934665603ull;
            for (int k = 0; k < 100; ++k) {
                const float dt = static_cast<float>(range(0, 3 * 1440.0));
                Vec3f r;
                const bool ok = f.positionFromC(dt, r);
                mix(ok);
                if (!ok) continue;
                ++points;
                mix(bits(r.x)), mix(bits(r.y)), mix(bits(r.z));
                float rg;
                mix(bits(sky.elevationC(r, dt * 60.0f, &rg)));
                mix(bits(rg));
            }
            if (mode == "digest") {
                const uint32_t* w = reinterpret_cast<const uint32_t*>(&sets[i].first);
                for (size_t j = 0; j < sizeof(FastOrbitConsts) / 4; ++j) std::printf("%08x ", w[j]);
                w = reinterpret_cast<const uint32_t*>(&sets[i].second);
                for (size_t j = 0; j < sizeof(FastSkyConsts) / 4; ++j) std::printf("%08x ", w[j]);
            }
            std::printf("%016llx\n", (unsigned long long)g_hash);
        }
        std::fprintf(stderr, "%zu satellites, %ld points\n", sets.size(), points);
        return 0;
    }
    if (mode == "bench") {
        const std::string what = argc > 2 ? argv[2] : "pos";
        const long n = arg(3, 1000);
        useAsm = arg(4, 1) != 0;
        auto sat = Satellite::fromCsv(kIssLike);
        FastOrbit f;
        f.init(*sat);
        f.startAt(600.0);
        const Observer o{55.8642, -4.2518, 40};
        const FastSky sky(o, sat->epochJd() + 600.0 / 1440);
        Vec3f q;
        volatile float sink = 0;
        float acc = 0;
        f.positionFrom(10.0f, q);
        if (what == "pos") {
            for (long i = 0; i < n; ++i) {
                f.positionFrom(i * 1.44f, q);
                acc += q.x;
            }
        } else if (what == "el") {
            for (long i = 0; i < n; ++i) acc += sky.elevation(q, i * 86.4f);
        } else if (what == "search") {
            PassSettings set;
            set.stdMag = -1.8;
            set.bortle = 4;
            set.keepTrack = false;
            for (long i = 0; i < n; ++i) acc += static_cast<float>(findPasses(*sat, o, sat->epochJd() + i, sat->epochJd() + i + 2.0, set).size());
        } else if (what == "searchcsv") {
            // 48 hours for each satellite on stdin (N of them, 0 for all), from 27 Nov 2026
            // 16:31:25 UTC (the visual group's validation, docs/VALIDATION.md), as the Tab5.
            PassSettings set;
            set.keepTrack = false;
            const double j0 = jdFromUnix(1795797085.0);
            long done = 0;
            for (const std::string& line : stdinLines()) {
                if (n > 0 && done >= n) break;
                auto s = Satellite::fromCsv(line);
                if (!s) continue;
                ++done;
                acc += static_cast<float>(findPasses(*s, o, j0, j0 + 2.0, set).size());
            }
        } else if (what == "parse") {
            // What predict reads before its work (the device times it apart): its count is
            // taken off predict's.
            for (const std::string& line : stdinLines()) acc += Satellite::fromCsv(line) ? 1.0f : 0.0f;
        } else if (what == "predict") {
            // The device's whole prediction (src/data/Predictor.cpp): 48 hours for each
            // satellite on stdin (N of them, 0 for all) with its standard magnitude (the ISS
            // -1.8, the rest 4.0) and the naked-eye judgement (Bortle 5), then the tracks of the
            // first 50 naked-eye passes in the order the pass list shows them.
            const double j0 = jdFromUnix(1795797085.0);
            std::vector<std::unique_ptr<Satellite>> sats;
            for (const std::string& line : stdinLines()) {
                if (n > 0 && static_cast<long>(sats.size()) >= n) break;
                if (auto s = Satellite::fromCsv(line)) sats.push_back(std::move(s));
            }
            struct Row {
                Pass p;
                const Satellite* s;
            };
            std::vector<Row> rows;
            int visible = 0, naked = 0;
            for (const auto& s : sats) {
                if (j0 - s->epochJd() > 14.0) continue;
                PassSettings set;
                set.stdMag = s->norad() == 25544 ? -1.8 : 4.0;
                set.bortle = 5;
                set.keepTrack = false;
                for (Pass& p : findPasses(*s, o, j0, j0 + 2.0, set)) {
                    visible += p.visible;
                    naked += p.nakedEye;
                    rows.push_back({std::move(p), s.get()});
                }
            }
            std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
                return (a.p.visible ? a.p.visStartJd : a.p.aosJd) < (b.p.visible ? b.p.visStartJd : b.p.aosJd);
            });
            int tracks = 0;
            long points = 0;
            for (const Row& r : rows) {
                if (tracks >= 50) break;
                if (!r.p.nakedEye) continue;
                PassSettings ts;
                ts.stdMag = r.p.norad == 25544 ? -1.8 : 4.0;
                points += static_cast<long>(passTrack(*r.s, o, r.p.aosJd, r.p.losJd, ts).size());
                ++tracks;
            }
            acc += static_cast<float>(points);
            std::fprintf(stderr, "%zu passes, %d visible, %d naked-eye; %d tracks, %ld points\n", rows.size(), visible, naked, tracks,
                         points);
        }
        sink = acc;
        (void)sink;
        if (what != "pos" && what != "el")
            std::fprintf(stderr, "%u elevations, %u full points\n", g_passStats.elCalls, g_passStats.pointCalls);
        return 0;
    }
    std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
    return 2;
}
