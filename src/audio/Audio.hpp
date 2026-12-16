#pragma once

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace git_tools {

enum class Sound {
    LineInserted,
    LineDeleted,
    CheckPassed,
    CheckRunning,
    CheckFailed,
    ChecksPassed,
    ChecksFailed,
    ReviewThread,
};

inline constexpr size_t kSoundCount = 8;

std::string_view SoundBytes(Sound sound);

std::vector<float> SynthesizedSound(Sound sound, unsigned channels, unsigned sampleRate);

struct AudioDevice {
    std::wstring id;
    std::wstring name;
};

std::vector<AudioDevice> ListAudioDevices();

void PrepareSounds(std::initializer_list<Sound> sounds);

void PlaySoundEffect(Sound sound);

void CloseAudio();

void ShutdownAudio();

}
