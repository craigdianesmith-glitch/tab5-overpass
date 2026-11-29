#include "pass_filter.h"

#include <cctype>
#include <cstring>

namespace passfilter {

namespace {

float clampMag(float m) { return m < kLowest ? kLowest : (m > kHighest ? kHighest : m); }

// Snapped to the step, so repeated taps don't drift (0.5 is exact in float anyway).
float snap(float m) { return std::round(m / kStep) * kStep; }

}  // namespace

bool nameContains(const char *name, const char *part) {
    if (!part || !*part) return true;
    if (!name) return false;
    const size_t n = std::strlen(name), p = std::strlen(part);
    for (size_t i = 0; i + p <= n; ++i) {
        size_t k = 0;
        while (k < p && std::toupper((unsigned char)name[i + k]) == std::toupper((unsigned char)part[k])) ++k;
        if (k == p) return true;
    }
    return false;
}

bool matches(const Filter &f, const char *name, float peakMag) {
    if (!nameContains(name, f.name)) return false;
    if (!f.magActive()) return true;
    if (std::isnan(peakMag)) return false;
    if (!std::isnan(f.minMag) && peakMag < f.minMag) return false;
    if (!std::isnan(f.maxMag) && peakMag > f.maxMag) return false;
    return true;
}

void stepMin(Filter &f, int dir) {
    f.minMag = std::isnan(f.minMag) ? kMinStart : clampMag(snap(f.minMag + dir * kStep));
    if (!std::isnan(f.maxMag) && f.maxMag < f.minMag) f.maxMag = f.minMag;
}

void stepMax(Filter &f, int dir) {
    f.maxMag = std::isnan(f.maxMag) ? kMaxStart : clampMag(snap(f.maxMag + dir * kStep));
    if (!std::isnan(f.minMag) && f.minMag > f.maxMag) f.minMag = f.maxMag;
}

void setName(Filter &f, const char *name) {
    std::strncpy(f.name, name ? name : "", kMaxName);
    f.name[kMaxName] = '\0';
}

void clear(Filter &f) { f = Filter(); }

}  // namespace passfilter
