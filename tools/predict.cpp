// Host tool: passes for one observer from a CelesTrak OMM CSV file, printed as text or CSV.
//   predict FILE LAT LON ALT_M [--start UNIX] [--hours H] [--norad N] [--all] [--csv]
//            [--min-el DEG] [--sun DEG] [--std-mag M]
// Used to check the predictor against other software (docs/VALIDATION.md).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>

#include "passes.h"

using namespace astro;

static std::string utc(double jd) {
    const time_t t = static_cast<time_t>(std::llround(unixFromJd(jd)));
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", std::gmtime(&t));
    return buf;
}

int main(int argc, char** argv) {
    if (argc < 5) {
        std::fprintf(stderr, "usage: predict FILE LAT LON ALT_M [--start UNIX] [--hours H] [--norad N] [--all] [--csv] [--min-el DEG] [--sun DEG] [--std-mag M]\n");
        return 2;
    }
    Observer o{std::atof(argv[2]), std::atof(argv[3]), std::atof(argv[4])};
    double start = static_cast<double>(std::time(nullptr)), hours = 48;
    long norad = -1;
    bool all = false, csv = false;
    PassSettings set;
    for (int i = 5; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--start") start = std::atof(argv[++i]);
        else if (a == "--hours") hours = std::atof(argv[++i]);
        else if (a == "--norad") norad = std::atol(argv[++i]);
        else if (a == "--all") all = true;
        else if (a == "--csv") csv = true;
        else if (a == "--min-el") set.minElevationDeg = std::atof(argv[++i]);
        else if (a == "--sun") set.sunMaxElevationDeg = std::atof(argv[++i]);
        else if (a == "--std-mag") set.stdMag = std::atof(argv[++i]);
    }
    set.keepTrack = false;
    std::ifstream in(argv[1]);
    std::string line;
    std::getline(in, line);  // the header
    const double j0 = jdFromUnix(start), j1 = j0 + hours / 24.0;
    if (csv) std::printf("norad,name,aos,max,los,max_el,aos_az,max_az,los_az,visible,vis_start,vis_end,vis_start_el,vis_end_el,peak_mag\n");
    int sats = 0, count = 0;
    std::clock_t c0 = std::clock();
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::string why;
        auto sat = Satellite::fromCsv(line, &why);
        if (!sat) { std::fprintf(stderr, "skipped: %s (%s)\n", why.c_str(), line.substr(0, 30).c_str()); continue; }
        if (norad >= 0 && sat->norad() != static_cast<uint32_t>(norad)) continue;
        ++sats;
        for (const Pass& p : findPasses(*sat, o, j0, j1, set)) {
            if (!all && !p.visible) continue;
            ++count;
            if (csv) {
                std::printf("%u,\"%s\",%s,%s,%s,%.2f,%.1f,%.1f,%.1f,%d,%s,%s,%.2f,%.2f,%.2f\n", p.norad, sat->name().c_str(),
                            utc(p.aosJd).c_str(), utc(p.maxJd).c_str(), utc(p.losJd).c_str(), p.maxEl, p.aosAz, p.maxAz, p.losAz,
                            p.visible ? 1 : 0, p.visible ? utc(p.visStartJd).c_str() : "", p.visible ? utc(p.visEndJd).c_str() : "",
                            p.visStartEl, p.visEndEl, p.peakMag);
            } else {
                std::printf("%-24s rise %s az %5.1f  max %s el %5.1f az %5.1f  set %s az %5.1f", sat->name().c_str(),
                            utc(p.aosJd).c_str(), p.aosAz, utc(p.maxJd).c_str() + 11, p.maxEl, p.maxAz, utc(p.losJd).c_str() + 11, p.losAz);
                if (p.visible) std::printf("  SEEN %s (el %4.1f) to %s (el %4.1f) mag %.1f", utc(p.visStartJd).c_str() + 11, p.visStartEl,
                                           utc(p.visEndJd).c_str() + 11, p.visEndEl, p.peakMag);
                std::printf("\n");
            }
        }
    }
    std::fprintf(stderr, "%d satellites, %d passes, %.2f s of CPU; %u elevation calls, %u full points\n", sats, count, double(std::clock() - c0) / CLOCKS_PER_SEC, g_passStats.elCalls, g_passStats.pointCalls);
    return 0;
}
