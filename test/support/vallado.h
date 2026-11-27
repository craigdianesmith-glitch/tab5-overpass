// Vallado's SGP4 verification set (test/SGP4-VER.TLE, from dnwrnr/sgp4 and identical to
// python-sgp4's) against his published C++ results (test/tcppver.out, from python-sgp4):
// test data only, never in the firmware (docs/LICENSES.md).
#pragma once

#include <SGP4.h>
#include <Tle.h>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

struct ValladoResult {
    int cases = 0, rows = 0, failedRows = 0;
    double worstPosKm = 0, worstVelKmS = 0;
    double worstNearKm = 0, worstDeepKm = 0;  // periods under and over 225 minutes
    unsigned worstSat = 0;
    double worstAt = 0;
    std::string problem;
};

inline std::string findTestFile(const char* name) {
    for (const char* dir : {"test/", "../test/", "../../test/", ""}) {
        std::string p = std::string(dir) + name;
        if (std::ifstream(p).good()) return p;
    }
    return name;
}

inline ValladoResult runVallado() {
    ValladoResult res;
    // Expected rows by satellite number: tsince, x, y, z, vx, vy, vz.
    std::map<unsigned, std::vector<std::vector<double>>> want;
    std::ifstream out(findTestFile("tcppver.out"));
    std::string line;
    unsigned sat = 0;
    while (std::getline(out, line)) {
        if (line.find(" xx") != std::string::npos) { sat = std::stoul(line); continue; }
        std::istringstream ss(line);
        std::vector<double> row(7);
        bool ok = true;
        for (double& v : row) ok = ok && static_cast<bool>(ss >> v);
        if (ok) want[sat].push_back(row);
    }
    std::ifstream tles(findTestFile("SGP4-VER.TLE"));
    std::string l1;
    while (std::getline(tles, line)) {
        if (line.rfind("1 ", 0) == 0) { l1 = line; continue; }
        if (line.rfind("2 ", 0) != 0 || l1.empty()) continue;
        ++res.cases;
        libsgp4::Tle tle(l1.substr(0, 69), line.substr(0, 69));
        libsgp4::SGP4 model(tle);
        const unsigned n = tle.NoradNumber();
        // 33333 and 33334 are Vallado's checks of SGP4's error codes (an eccentricity of 0.995
        // decaying, a mean motion of 0.00001 rev/day), not orbits: their numbers past the
        // error aren't comparable. The tests check they fail without harm instead.
        if (n == 33333 || n == 33334) { l1.clear(); --res.cases; continue; }
        for (const auto& row : want[n]) {
            ++res.rows;
            try {
                const libsgp4::Eci e = model.FindPosition(row[0]);
                const libsgp4::Vector p = e.Position(), v = e.Velocity();
                const double dp = std::sqrt(std::pow(p.x - row[1], 2) + std::pow(p.y - row[2], 2) + std::pow(p.z - row[3], 2));
                const double dv = std::sqrt(std::pow(v.x - row[4], 2) + std::pow(v.y - row[5], 2) + std::pow(v.z - row[6], 2));
                const bool deep = 1440.0 / tle.MeanMotion() >= 225.0;
                double& worst = deep ? res.worstDeepKm : res.worstNearKm;
                if (dp > worst) worst = dp;
                if (dp > res.worstPosKm) { res.worstPosKm = dp; res.worstSat = n; res.worstAt = row[0]; }
                if (dv > res.worstVelKmS) res.worstVelKmS = dv;
            } catch (const std::exception& ex) {
                ++res.failedRows;
                if (res.problem.empty()) res.problem = std::to_string(n) + " at " + std::to_string(row[0]) + ": " + ex.what();
            }
        }
        l1.clear();
    }
    return res;
}
