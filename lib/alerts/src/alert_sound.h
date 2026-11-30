// The alert sounds, synthesised for Overpass (docs/DECISIONS.md, 28 Nov 2026): nothing recorded
// or copied, worked out from a few lines of maths at boot into a buffer the speaker plays.
//
//   Chime - the lead times' (15, 5, 1 minutes before): two soft bell strikes a fifth apart,
//           A5 then E6, each a sine with two quiet overtones decaying faster than it; 0.85 s.
//   Rise  - "now", as the pass comes into view: a quick rising C major arpeggio (C6 E6 G6 C7)
//           in two-operator FM, bright at each strike and mellowing as the index falls, the top
//           note left to ring; 1.1 s. Brighter and busier than the chime, so the two are told
//           apart without looking.
//   Sputnik - the boot's: Sputnik 1's signal as a listener heard it in 1957 - a pure tone (an
//           unmodulated carrier through a receiver's BFO), here 700 Hz, keyed 0.3 s on and 0.3 s
//           off, under a weak shortwave signal's hiss and slow fading; our own synthesis, nothing
//           recorded; 2.4 s (four beeps), at half the alerts' loudness (soundPeak).
//
// Every note starts with a 3 ms raised-cosine attack (no click), and the whole sound ends on a
// raised-cosine fade over its last 80 ms to exactly 0; it is scaled so that its loudest sample
// is kPeak of full scale (no clipping, headroom for the speaker's gain). Plain C++ with no
// Arduino, M5 or ESP code: tested on the host (test/test_alerts), written as WAV files for
// listening on a PC by tools/alert_wavs.cpp.
#pragma once

#include <cstddef>
#include <cstdint>

namespace alerts {

enum class Sound : uint8_t { Chime, Rise, Sputnik };

// The rate the Tab5's speaker runs at (M5Unified's default output), so nothing is resampled.
constexpr int kSoundRate = 48000;
// The loudest sample as a fraction of full scale.
constexpr float kPeak = 0.7f;

float soundSeconds(Sound s);
// The loudest sample as a fraction of full scale: kPeak, the boot's Sputnik half of it.
float soundPeak(Sound s);
// How many samples the sound is at `rate`.
size_t soundSamples(Sound s, int rate);
// The sound into out[0, n) (n from soundSamples()), mono, 16-bit signed.
void synthSound(Sound s, int16_t *out, size_t n, int rate);

}  // namespace alerts
