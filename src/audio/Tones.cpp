#include "audio/Audio.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <span>

namespace git_tools {

namespace {

struct Note {
    float frequency;
    float startMs;
    float lengthMs;
    float gain;
};

constexpr Note kCheckPassed[] = {
    {1318.5f, 0, 70, 0.30f}
};
constexpr Note kCheckRunning[] = {
    {880.0f, 0, 45, 0.18f}
};
constexpr Note kCheckFailed[] = {
    {233.1f, 0, 120, 0.30f},
    {246.9f, 0, 120, 0.22f},
};
constexpr Note kChecksPassed[] = {
    {523.3f,  0,   120, 0.28f},
    {659.3f,  90,  120, 0.28f},
    {784.0f,  180, 120, 0.28f},
    {1046.5f, 270, 260, 0.30f},
};
constexpr Note kChecksFailed[] = {
    {392.0f, 0,   180, 0.34f},
    {277.2f, 170, 340, 0.34f},
};

constexpr Note kReviewThread[] = {
    {740.0f, 0,  50, 0.30f},
    {987.8f, 55, 70, 0.30f},
};

std::span<const Note> NotesOf(Sound sound) {
    switch (sound) {
        case Sound::CheckPassed:  return kCheckPassed;
        case Sound::CheckRunning: return kCheckRunning;
        case Sound::CheckFailed:  return kCheckFailed;
        case Sound::ChecksPassed: return kChecksPassed;
        case Sound::ChecksFailed: return kChecksFailed;
        case Sound::ReviewThread: return kReviewThread;
        default:                  return {};
    }
}

float Envelope(float t, float length) {
    constexpr float kAttack  = 0.005f;
    constexpr float kRelease = 0.008f;
    if (t < 0 || t >= length) return 0;
    const float attack  = std::min(t / kAttack, 1.0f);
    const float release = std::min((length - t) / kRelease, 1.0f);
    return attack * release * std::exp(-t / (length * 0.35f));
}

}

std::vector<float> SynthesizedSound(Sound sound, unsigned channels, unsigned sampleRate) {
    const std::span<const Note> notes = NotesOf(sound);
    if (notes.empty() || channels == 0 || sampleRate == 0) return {};
    float endMs = 0;
    for (const Note& note : notes) endMs = std::max(endMs, note.startMs + note.lengthMs);
    const size_t       frames = static_cast<size_t>(endMs / 1000.0f * sampleRate) + 1;
    std::vector<float> samples(frames * channels, 0.0f);
    constexpr float    kTau = 2.0f * std::numbers::pi_v<float>;
    for (size_t frame = 0; frame < frames; ++frame) {
        const float time  = static_cast<float>(frame) / static_cast<float>(sampleRate);
        float       value = 0;
        for (const Note& note : notes) {
            const float t = time - note.startMs / 1000.0f;
            const float e = Envelope(t, note.lengthMs / 1000.0f);
            if (e == 0) continue;
            const float phase = kTau * note.frequency * t;
            value += note.gain * e *
                     (std::sin(phase) + 0.25f * std::sin(2 * phase) +
                      0.08f * std::sin(3 * phase));
        }
        value = std::clamp(value, -1.0f, 1.0f);
        std::fill_n(samples.begin() + static_cast<std::ptrdiff_t>(frame * channels),
                    channels, value);
    }
    return samples;
}

}
