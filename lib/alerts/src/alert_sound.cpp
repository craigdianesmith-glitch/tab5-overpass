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

// The oscillators read a sine table (linear between its points: under 1e-6 off, far below 16-bit
// sound) and decay by a factor a sample, so the sounds take no sinf or expf a sample: made at boot,
// they took 4.5 s on the P4 that way (28 Nov 2026), now a few tens of ms.
constexpr int kTable = 4096;
const float *sineTable() {
    static float table[kTable + 1];
    static bool made = false;
    if (!made) {
        for (int i = 0; i <= kTable; ++i) table[i] = sinf(kTwoPi * (float)i / kTable);
        made = true;
    }
    return table;
}

// sin(2 pi x), x in cycles (any value).
inline float sine(const float *table, float x) {
    x -= floorf(x);
    const float f = x * kTable;
    const int i = std::min((int)f, kTable - 1);
    return table[i] + (f - (float)i) * (table[i + 1] - table[i]);
}

void addBell(std::vector<float> &buf, int rate, const Note &n) {
    const float *table = sineTable();
    const size_t first = (size_t)lroundf(n.start * rate);
    constexpr int kParts = sizeof kBell / sizeof kBell[0];
    float env[kParts], decay[kParts], phase[kParts], step[kParts];
    for (int k = 0; k < kParts; ++k) {
        env[k] = kBell[k].amp;
        decay[k] = expf(-1.0f / (rate * n.tau * kBell[k].tauScale));
        phase[k] = 0;
        step[k] = n.freq * kBell[k].ratio / rate;
    }
    for (size_t i = first; i < buf.size(); ++i) {
        const float t = (float)(i - first) / rate;
        float v = 0;
        for (int k = 0; k < kParts; ++k) {
            v += env[k] * sine(table, phase[k]);
            env[k] *= decay[k];
            phase[k] += step[k];
            if (phase[k] >= 1.0f) phase[k] -= 1.0f;
        }
        buf[i] += n.amp * attack(t) * v;
    }
}

void addFm(std::vector<float> &buf, int rate, const Note &n) {
    const float *table = sineTable();
    const size_t first = (size_t)lroundf(n.start * rate);
    const float step = n.freq / rate, indexDecay = expf(-1.0f / (rate * kIndexTau)),
                envDecay = expf(-1.0f / (rate * n.tau));
    float phase = 0, index = kIndex0, env = 1.0f;
    for (size_t i = first; i < buf.size(); ++i) {
        const float t = (float)(i - first) / rate;
        // sin(w + index sin w), w = 2 pi phase: the inner sine's swing in cycles is index / 2 pi.
        buf[i] += n.amp * attack(t) * env * sine(table, phase + index * sine(table, phase) / kTwoPi);
        index *= indexDecay;
        env *= envDecay;
        phase += step;
        if (phase >= 1.0f) phase -= 1.0f;
    }
}

}  // namespace

// Sputnik 1 as it was heard (researched 30 Nov 2026: Silicon Chip's reconstruction, NJARC's notes
// on the 1957 recordings): an unmodulated carrier keyed on and off, made audible by a listener's
// receiver (its BFO) as a pure tone whose pitch was the listener's tuning; one receiver heard about
// 0.2 s on, 0.2 s off early in the flight, nearer 0.3 s as the batteries ran down. Here: 700 Hz,
// 0.3 s on, 0.3 s off (the user's pick by ear), 3 ms keying edges, a weak shortwave signal's hiss
// under it and the multipath's slow phasing in and out. Rotating phasors for the tone and the
// phasing, not a sinf a sample (made at boot).
void addSputnik(std::vector<float> &buf, int rate) {
    const float freq = 700.0f, on = 0.3f, period = 0.6f, edge = 0.003f;
    // The hiss: white noise from a fixed LCG (the same every time) through two one-pole
    // low-passes, eased in over the attack.
    uint32_t seed = 0x5A77E1u;
    float lp1 = 0, lp2 = 0;
    // Phasors: the tone, and the phasing's two slow sines (0.7 and 0.23 Hz).
    auto phasor = [&](float f, float ph0, float &c, float &s, float &dc, float &ds) {
        c = cosf(ph0), s = sinf(ph0), dc = cosf(kTwoPi * f / rate), ds = sinf(kTwoPi * f / rate);
    };
    float tc, ts, tdc, tds, ac, as, adc, ads, bc, bs, bdc, bds;
    phasor(freq, 0.0f, tc, ts, tdc, tds);
    phasor(0.7f, 0.6f, ac, as, adc, ads);
    phasor(0.23f, 1.3f, bc, bs, bdc, bds);
    const size_t onN = (size_t)lroundf(on * rate), periodN = (size_t)lroundf(period * rate), edgeN = (size_t)lroundf(edge * rate);
    for (size_t i = 0; i < buf.size(); ++i) {
        seed = seed * 1664525u + 1013904223u;
        const float white = (float)(int32_t)(seed >> 8) / 8388608.0f - 1.0f;
        lp1 += 0.35f * (white - lp1);
        lp2 += 0.35f * (lp1 - lp2);
        float v = 0.22f * lp2 * std::min(1.0f, (float)i / (kAttack * rate));
        const size_t k = i % periodN;
        if (k < onN) {
            float key = 1.0f;
            if (k < edgeN) key = 0.5f - 0.5f * cosf(kPi * (float)k / edgeN);
            else if (k > onN - edgeN) key = 0.5f - 0.5f * cosf(kPi * (float)(onN - k) / edgeN);
            const float fade = 0.72f + 0.28f * as * bs;
            v += key * fade * ts;
        }
        buf[i] += v;
        float n;
        n = tc * tdc - ts * tds, ts = ts * tdc + tc * tds, tc = n;
        n = ac * adc - as * ads, as = as * adc + ac * ads, ac = n;
        n = bc * bdc - bs * bds, bs = bs * bdc + bc * bds, bc = n;
    }
}

float soundPeak(Sound s) { return s == Sound::Sputnik ? 0.5f * kPeak : kPeak; }

float soundSeconds(Sound s) { return s == Sound::Chime ? 0.85f : s == Sound::Rise ? 1.10f : 2.40f; }

size_t soundSamples(Sound s, int rate) { return (size_t)lroundf(soundSeconds(s) * rate); }

void synthSound(Sound s, int16_t *out, size_t n, int rate) {
    if (n == 0) return;
    std::vector<float> buf(n, 0.0f);
    if (s == Sound::Chime) {
        for (const Note &note : kChime) addBell(buf, rate, note);
    } else if (s == Sound::Sputnik) {
        addSputnik(buf, rate);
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
    const float scale = peak > 0 ? soundPeak(s) * 32767.0f / peak : 0.0f;
    for (size_t i = 0; i < n; ++i) {
        const long v = lroundf(buf[i] * scale);
        out[i] = (int16_t)std::max(-32767L, std::min(32767L, v));
    }
}

}  // namespace alerts
