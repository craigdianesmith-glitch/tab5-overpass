// The home screen's pass filter (the user's request, 29 Nov 2026): a brightness range and a
// name, applied to the pass table before it's listed. Kept free of Arduino so the native tests
// build it (test/test_passfilter).
//
// Magnitudes run backwards: a lower number is brighter. "Min" and "max" are the numbers as
// typed, so min -2, max 2 keeps everything from mag -2 (bright) to mag 2 (fainter).
#pragma once

#include <cmath>
#include <cstddef>

namespace passfilter {

// The steppers' range and step.
constexpr float kLowest = -6.0f, kHighest = 8.0f, kStep = 0.5f;
// Where a stepper starts when it's switched on: the ISS's usual range, and the
// alerts' default limit (DESIGN.md 4).
constexpr float kMinStart = -2.0f, kMaxStart = 3.0f;
constexpr size_t kMaxName = 24;  // CelesTrak's names are 24 characters at most

struct Filter {
    float minMag = NAN;   // NAN: no lower limit
    float maxMag = NAN;   // NAN: no upper limit
    char name[kMaxName + 1] = "";  // "" : any name; otherwise a part of it, any case

    bool magActive() const { return !std::isnan(minMag) || !std::isnan(maxMag); }
    bool active() const { return magActive() || name[0] != '\0'; }
};

// Whether a pass with this name and peak magnitude (NAN: unknown) gets through. A pass whose
// brightness isn't known is left out while either brightness limit is on: there's nothing to
// say it is in range.
bool matches(const Filter &f, const char *name, float peakMag);

// Case-insensitive "does `name` contain `part`"; an empty part is in every name.
bool nameContains(const char *name, const char *part);

// The steppers. Each moves one step, starting from its start value when off, clamped to the
// range, and keeps min <= max by pushing the other limit along.
void stepMin(Filter &f, int dir);
void stepMax(Filter &f, int dir);

void setName(Filter &f, const char *name);
void clear(Filter &f);

}  // namespace passfilter
