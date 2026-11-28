// The alert sounds (lib/alerts/src/alert_sound.h) as WAV files, to listen to on a PC:
//
//   g++ -std=c++17 -O2 -Ilib/alerts/src tools/alert_wavs.cpp lib/alerts/src/alert_sound.cpp -o alert_wavs
//   ./alert_wavs ~/.cache/overpass-alerts
//
// writes chime.wav and rise.wav (mono, 16-bit, 48 kHz: the samples the Tab5 plays) into the
// directory given.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "alert_sound.h"

namespace {

void put32(FILE *f, uint32_t v) {
    const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    fwrite(b, 1, 4, f);
}
void put16(FILE *f, uint16_t v) {
    const uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    fwrite(b, 1, 2, f);
}

bool writeWav(const std::string &path, const std::vector<int16_t> &s, int rate) {
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint32_t bytes = (uint32_t)(s.size() * 2);
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + bytes);
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put16(f, 1);  // PCM
    put16(f, 1);  // mono
    put32(f, (uint32_t)rate);
    put32(f, (uint32_t)rate * 2);
    put16(f, 2);
    put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, bytes);
    for (int16_t v : s) put16(f, (uint16_t)v);
    return fclose(f) == 0;
}

}  // namespace

int main(int argc, char **argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    struct {
        alerts::Sound sound;
        const char *name;
    } const sounds[] = {{alerts::Sound::Chime, "chime.wav"}, {alerts::Sound::Rise, "rise.wav"}};
    for (const auto &s : sounds) {
        std::vector<int16_t> pcm(alerts::soundSamples(s.sound, alerts::kSoundRate));
        alerts::synthSound(s.sound, pcm.data(), pcm.size(), alerts::kSoundRate);
        const std::string path = dir + "/" + s.name;
        if (!writeWav(path, pcm, alerts::kSoundRate)) {
            fprintf(stderr, "could not write %s\n", path.c_str());
            return 1;
        }
        printf("%s: %zu samples, %.2f s\n", path.c_str(), pcm.size(), pcm.size() / (double)alerts::kSoundRate);
    }
    return 0;
}
