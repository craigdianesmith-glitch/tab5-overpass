// Host check: the fast search (findPasses, float SGP4) against the reference (double) for every
// satellite in an OMM CSV file: every reference pass reaching the minimum elevation must be
// found, and the worst differences in each time and value are printed.
//   compare_search FILE LAT LON ALT_M START_UNIX HOURS
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

#include "passes.h"

using namespace astro;

int main(int argc, char** argv) {
    if (argc < 7) { std::fprintf(stderr, "usage: compare_search FILE LAT LON ALT_M START_UNIX HOURS\n"); return 2; }
    std::ifstream in(argv[1]);
    std::string line;
    std::getline(in, line);
    const Observer o{std::atof(argv[2]), std::atof(argv[3]), std::atof(argv[4])};
    const double j0 = jdFromUnix(std::atof(argv[5])), j1 = j0 + std::atof(argv[6]) / 24.0;
    PassSettings set;
    set.keepTrack = false;
    set.stdMag = -1.8;
    double wAos = 0, wLos = 0, wMax = 0, wEl = 0, wVs = 0, wVe = 0, wMag = 0, tFast = 0, tRef = 0;
    int ref = 0, found = 0, extra = 0, visRef = 0, visFast = 0, visAgree = 0;
    while (std::getline(in, line)) {
        auto sat = Satellite::fromCsv(line);
        if (!sat) continue;
        auto t0 = std::chrono::steady_clock::now();
        const auto r = findPassesReference(*sat, o, j0, j1, set);
        auto t1 = std::chrono::steady_clock::now();
        const auto f = findPasses(*sat, o, j0, j1, set);
        auto t2 = std::chrono::steady_clock::now();
        tRef += std::chrono::duration<double>(t1 - t0).count();
        tFast += std::chrono::duration<double>(t2 - t1).count();
        int matched = 0;
        for (const auto& p : r) {
            if (p.maxEl < set.minElevationDeg) continue;
            ++ref;
            const Pass* q = nullptr;
            for (const auto& c : f) if (std::fabs(c.aosJd - p.aosJd) * 86400 < 60) q = &c;
            if (!q) { std::printf("  not found: %s rise %.5f max el %.2f\n", sat->name().c_str(), p.aosJd, p.maxEl); continue; }
            ++found; ++matched;
            wAos = std::max(wAos, std::fabs(q->aosJd - p.aosJd) * 86400);
            wLos = std::max(wLos, std::fabs(q->losJd - p.losJd) * 86400);
            wMax = std::max(wMax, std::fabs(q->maxJd - p.maxJd) * 86400);
            wEl = std::max(wEl, (double)std::fabs(q->maxEl - p.maxEl));
            visRef += p.visible; visFast += q->visible; visAgree += p.visible == q->visible;
            if (p.visible != q->visible)
                std::printf("  visibility differs: %s max el %.1f, reference %d (%.0f s seen), fast %d\n", sat->name().c_str(), p.maxEl,
                            p.visible, p.visible ? (p.visEndJd - p.visStartJd) * 86400 : 0.0, q->visible);
            if (p.visible && q->visible) {
                if (std::fabs(q->visStartJd - p.visStartJd) * 86400 > 5 || std::fabs(q->visEndJd - p.visEndJd) * 86400 > 5)
                    std::printf("  visible part differs: %s rise %.5f max el %.1f: reference %.0f to %.0f s, fast %.0f to %.0f s (from rise)\n",
                                sat->name().c_str(), p.aosJd, p.maxEl, (p.visStartJd - p.aosJd) * 86400, (p.visEndJd - p.aosJd) * 86400,
                                (q->visStartJd - p.aosJd) * 86400, (q->visEndJd - p.aosJd) * 86400);
                wVs = std::max(wVs, std::fabs(q->visStartJd - p.visStartJd) * 86400);
                wVe = std::max(wVe, std::fabs(q->visEndJd - p.visEndJd) * 86400);
                if (!std::isnan(p.peakMag) && !std::isnan(q->peakMag)) wMag = std::max(wMag, (double)std::fabs(q->peakMag - p.peakMag));
            }
        }
        extra += (int)f.size() - matched;
    }
    std::printf("reference passes reaching the minimum: %d, found %d, extra in fast %d; visible: reference %d, fast %d, agree %d\n", ref,
                found, extra, visRef, visFast, visAgree);
    std::printf("worst: rise %.2f s, set %.2f s, highest %.2f s, highest el %.3f deg, visible start %.2f s, end %.2f s, peak mag %.2f\n", wAos,
                wLos, wMax, wEl, wVs, wVe, wMag);
    std::printf("time: reference %.3f s, fast %.3f s (%.1fx)\n", tRef, tFast, tRef / tFast);
    std::printf("evaluations (both searches): %u elevation, %u full\n", g_passStats.elCalls, g_passStats.pointCalls);
}
