#include "alert_sound.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace alerts {

namespace {

constexpr float kTwoPi = 6.28318530718f;
constexpr float kPi = 3.14159265359f;
constexpr float kAttack = 0.003f;  // seconds
constexpr float kFade = 0.080f;    // the end's fade, seconds

// One partial of a bell note: frequency as a multiple of the note's, loudness, decay.
struct Partial {
    float ratio, amp, tauScale;
};

// The chime's bell: a soft sine with a quiet octave and a quieter, slightly sharp twelfth, the
// overtones dying first (as in a struck bar: the note's colour fades to a pure tone).
constexpr Partial kBell[] = {{1.0f, 1.0f, 1.0f}, {2.0f, 0.18f, 0.4f}, {3.01f, 0.06f, 0.25f}};

struct Note {
    float start, freq, amp, tau;
};
// A5 then E6: a rising fifth, "ding - ding".
constexpr Note kChime[] = {{0.00f, 880.00f, 1.00f, 0.28f}, {0.17f, 1318.51f, 0.85f, 0.28f}};
// C6 E6 G6 C7, 75 ms apart, the top one ringing longest.
constexpr Note kRise[] = {{0.000f, 1046.50f, 0.75f, 0.16f},
                          {0.075f, 1318.51f, 0.75f, 0.16f},
                          {0.150f, 1567.98f, 0.80f, 0.18f},
                          {0.225f, 2093.00f, 1.00f, 0.34f}};
// The rise's FM: the modulator at the note's own frequency (harmonic overtones), its index
// falling from kIndex0 with kIndexTau - bright at the strike, a near sine as it rings.
constexpr float kIndex0 = 1.6f, kIndexTau = 0.08f;

float attack(float t) { return t >= kAttack ? 1.0f : 0.5f - 0.5f * cosf(kPi * t / kAttack); }

void addBell(std::vector<float> &buf, int rate, const Note &n) {
    const size_t first = (size_t)lroundf(n.start * rate);
    for (size_t i = first; i < buf.size(); ++i) {
        const float t = (float)(i - first) / rate;
        float v = 0;
        for (const Partial &p : kBell) v += p.amp * expf(-t / (n.tau * p.tauScale)) * sinf(kTwoPi * n.freq * p.ratio * t);
        buf[i] += n.amp * attack(t) * v;
    }
}

void addFm(std::vector<float> &buf, int rate, const Note &n) {
    const size_t first = (size_t)lroundf(n.start * rate);
    for (size_t i = first; i < buf.size(); ++i) {
        const float t = (float)(i - first) / rate;
        const float index = kIndex0 * expf(-t / kIndexTau);
        const float w = kTwoPi * n.freq * t;
        buf[i] += n.amp * attack(t) * expf(-t / n.tau) * sinf(w + index * sinf(w));
    }
}

}  // namespace

float soundSeconds(Sound s) { return s == Sound::Chime ? 0.85f : 1.10f; }

size_t soundSamples(Sound s, int rate) { return (size_t)lroundf(soundSeconds(s) * rate); }

void synthSound(Sound s, int16_t *out, size_t n, int rate) {
    if (n == 0) return;
    std::vector<float> buf(n, 0.0f);
    if (s == Sound::Chime) {
        for (const Note &note : kChime) addBell(buf, rate, note);
    } else {
        for (const Note &note : kRise) addFm(buf, rate, note);
    }
    // The end: a raised-cosine fade over the last kFade, reaching 0 at the last sample.
    const size_t fade = std::min(n - 1, (size_t)lroundf(kFade * rate));
    for (size_t k = 0; k <= fade; ++k) {
        const float x = fade ? (float)k / fade : 1.0f;  // 0 at the fade's start, 1 at the end
        buf[n - 1 - fade + k] *= 0.5f + 0.5f * cosf(kPi * x);
    }
    buf[n - 1] = 0.0f;
    float peak = 0;
    for (float v : buf) peak = std::max(peak, fabsf(v));
    const float scale = peak > 0 ? kPeak * 32767.0f / peak : 0.0f;
    for (size_t i = 0; i < n; ++i) {
        const long v = lroundf(buf[i] * scale);
        out[i] = (int16_t)std::max(-32767L, std::min(32767L, v));
    }
}

}  // namespace alerts
