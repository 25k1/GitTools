#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#ifdef _WIN32
#define MA_ENABLE_WASAPI
#else
#define MA_ENABLE_PULSEAUDIO
#define MA_ENABLE_ALSA
#endif
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_MP3
#define MA_NO_WAV
#define MA_NO_SSE2
#define MA_NO_AVX2
#define MA_NO_NEON
#define MA_DR_FLAC_NO_SIMD
#define MA_DR_FLAC_NO_CRC
#define MA_DR_FLAC_NO_OGG
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#include "audio/Audio.hpp"

#include "git/Config.hpp"
#include "util/Encoding.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <deque>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>

namespace git_tools {

namespace {

constexpr auto kReopenDelay = std::chrono::seconds(2);

std::wstring DeviceId(const ma_context& context, const ma_device_id& id) {
#ifdef _WIN32
    (void)context;
    return std::wstring(id.wasapi, wcsnlen(id.wasapi, std::size(id.wasapi)));
#else
    const char* name = context.backend == ma_backend_pulseaudio ? id.pulse : id.alsa;
    return Utf8ToWide(std::string_view(name, strnlen(name, sizeof(id.alsa))));
#endif
}

bool InitContext(ma_context& context) {
    return ma_context_init(nullptr, 0, nullptr, &context) == MA_SUCCESS;
}

template <typename F>
void ForEachPlaybackDevice(ma_context& context, F&& fn) {
    ma_device_info* infos = nullptr;
    ma_uint32       count = 0;
    if (ma_context_get_devices(&context, &infos, &count, nullptr, nullptr) !=
        MA_SUCCESS) {
        return;
    }
    for (ma_uint32 i = 0; i < count; ++i) fn(infos[i]);
}

std::vector<float> Decode(std::string_view flac, ma_uint32 channels,
                          ma_uint32 sampleRate) {
    unsigned int sourceChannels = 0;
    unsigned int sourceRate     = 0;
    ma_uint64    sourceFrames   = 0;
    float*       source         = flac.empty() || channels == 0
                                      ? nullptr
                                      : ma_dr_flac_open_memory_and_read_pcm_frames_f32(
                              flac.data(), flac.size(), &sourceChannels, &sourceRate,
                              &sourceFrames, nullptr);
    if (!source) return {};

    const auto convert = [&](float* out, ma_uint64 capacity) {
        return ma_convert_frames(out, capacity, ma_format_f32, channels, sampleRate,
                                 source, sourceFrames, ma_format_f32, sourceChannels,
                                 sourceRate);
    };
    std::vector<float> samples(convert(nullptr, 0) * channels);
    samples.resize(convert(samples.data(), samples.size() / channels) * channels);
    ma_dr_flac_free(source, nullptr);
    return samples;
}

class Player {
public:
    void Prepare(const std::wstring& device, const std::vector<Sound>& sounds) {
        if (!Open(device)) return;
        for (Sound sound : sounds) Clip(sound);
    }

    void Play(const std::wstring& device, Sound sound, float volume) {
        if (open_ && (lost_.load() || !ma_device_is_started(&device_))) Close();
        if (!Open(device)) return;
        if (Clip(sound).empty()) return;
        ma_device_set_master_volume(&device_, volume);
        state_.store(Pack(static_cast<size_t>(sound) + 1, 0));
    }

    std::vector<AudioDevice> Devices() {
        if (!EnsureContext()) return {};
        std::vector<AudioDevice> devices;
        ForEachPlaybackDevice(context_, [&](const ma_device_info& info) {
            devices.push_back({DeviceId(context_, info.id), Utf8ToWide(info.name)});
        });
        return devices;
    }

    void Close() {
        if (open_) ma_device_uninit(&device_);
        if (contextReady_) ma_context_uninit(&context_);
        open_         = false;
        contextReady_ = false;
        state_.store(0);
        for (std::vector<float>& clip : clips_) clip.clear();
    }

private:
    static uint64_t Pack(size_t clip, size_t cursor) {
        return (static_cast<uint64_t>(clip) << 32) | static_cast<uint32_t>(cursor);
    }

    const std::vector<float>& Clip(Sound sound) {
        std::vector<float>& clip = clips_[static_cast<size_t>(sound)];
        if (clip.empty()) {
            const std::string_view bytes = SoundBytes(sound);
            clip                         = bytes.empty()
                                               ? SynthesizedSound(sound, device_.playback.channels,
                                                                  device_.sampleRate)
                                               : Decode(bytes, device_.playback.channels, device_.sampleRate);
        }
        return clip;
    }

    bool EnsureContext() {
        if (!contextReady_) contextReady_ = InitContext(context_);
        return contextReady_;
    }

    bool Open(const std::wstring& wanted) {
        if (open_) return true;
        const auto now = std::chrono::steady_clock::now();
        if (failedAt_ && now - *failedAt_ < kReopenDelay) return false;
        if (!TryOpen(wanted)) {
            failedAt_ = now;
            if (contextReady_) ma_context_uninit(&context_);
            contextReady_ = false;
            return false;
        }
        failedAt_.reset();
        return true;
    }

    bool TryOpen(const std::wstring& wanted) {
        if (!EnsureContext()) return false;

        ma_device_id id{};
        bool         found = false;
        if (!wanted.empty()) {
            ForEachPlaybackDevice(context_, [&](const ma_device_info& info) {
                if (!found && DeviceId(context_, info.id) == wanted) {
                    id    = info.id;
                    found = true;
                }
            });
        }

        ma_device_config config     = ma_device_config_init(ma_device_type_playback);
        config.playback.pDeviceID   = found ? &id : nullptr;
        config.playback.format      = ma_format_f32;
        config.performanceProfile   = ma_performance_profile_low_latency;
        config.dataCallback         = &Player::OnData;
        config.notificationCallback = &Player::OnNotification;
        config.pUserData            = this;

        if (ma_device_init(&context_, &config, &device_) != MA_SUCCESS) return false;
        if (ma_device_start(&device_) != MA_SUCCESS) {
            ma_device_uninit(&device_);
            return false;
        }
        lost_.store(false);
        open_ = true;
        return true;
    }

    static void OnNotification(const ma_device_notification* notification) {
        if (notification->type == ma_device_notification_type_stopped) {
            static_cast<Player*>(notification->pDevice->pUserData)->lost_.store(true);
        }
    }

    static void OnData(ma_device* device, void* output, const void*, ma_uint32 frames) {
        auto*          self  = static_cast<Player*>(device->pUserData);
        const uint64_t state = self->state_.load();
        const size_t   clip  = static_cast<size_t>(state >> 32);
        if (clip == 0 || clip > kSoundCount) return;
        const std::vector<float>& samples = self->clips_[clip - 1];
        const size_t              cursor  = static_cast<uint32_t>(state);
        if (cursor >= samples.size()) return;
        const size_t count = std::min(size_t{frames} * device->playback.channels,
                                      samples.size() - cursor);
        std::copy_n(samples.data() + cursor, count, static_cast<float*>(output));
        const size_t next = cursor + count;
        uint64_t     seen = state;
        self->state_.compare_exchange_strong(
            seen, next >= samples.size() ? 0 : Pack(clip, next));
    }

    ma_context                                           context_{};
    ma_device                                            device_{};
    bool                                                 contextReady_ = false;
    bool                                                 open_         = false;
    std::optional<std::chrono::steady_clock::time_point> failedAt_;
    std::array<std::vector<float>, kSoundCount>          clips_;
    std::atomic<uint64_t>                                state_{0};
    std::atomic<bool>                                    lost_{false};
};

class AudioThread {
public:
    template <typename F>
    bool Post(F&& task) {
        {
            std::lock_guard lock(mu_);
            if (stopped_) return false;
            tasks_.emplace_back(std::forward<F>(task));
            if (!thread_.joinable()) thread_ = std::thread(&AudioThread::Run, this);
        }
        cv_.notify_one();
        return true;
    }

    template <typename F>
    auto Call(F&& task) {
        using Result = decltype(task());
        std::mutex              mu;
        std::condition_variable done;
        std::optional<Result>   result;
        const bool              posted = Post([&] {
            Result          value = task();
            std::lock_guard lock(mu);
            result.emplace(std::move(value));
            done.notify_one();
        });
        if (!posted) return Result{};
        std::unique_lock lock(mu);
        done.wait(lock, [&] { return result.has_value(); });
        return std::move(*result);
    }

    void Shutdown() {
        {
            std::lock_guard lock(mu_);
            if (!thread_.joinable()) return;
            tasks_.emplace_back([this] { player_.Close(); });
            stopped_ = true;
        }
        cv_.notify_one();
        thread_.join();
        std::lock_guard lock(mu_);
        stopped_ = false;
    }

    Player& player() { return player_; }

private:
    void Run() {
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock lock(mu_);
                cv_.wait(lock, [this] { return stopped_ || !tasks_.empty(); });
                if (tasks_.empty()) return;
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
            task();
        }
    }

    std::mutex                        mu_;
    std::condition_variable           cv_;
    std::deque<std::function<void()>> tasks_;
    bool                              stopped_ = false;
    std::thread                       thread_;
    Player                            player_;
};

AudioThread& Audio() {
    static AudioThread* audio = new AudioThread;
    return *audio;
}
}

std::vector<AudioDevice> ListAudioDevices() {
    return Audio().Call([] { return Audio().player().Devices(); });
}

void PrepareSounds(std::initializer_list<Sound> sounds) {
    if (SoundVolumePercent() == 0) return;
    std::wstring       device = ConfigGet(kAudioDeviceKey);
    std::vector<Sound> clips(sounds.begin(), sounds.end());
    Audio().Post([device = std::move(device), clips = std::move(clips)] {
        Audio().player().Prepare(device, clips);
    });
}

void PlaySoundEffect(Sound sound) {
    const int volume = SoundVolumePercent();
    if (volume <= 0) return;
    Audio().Post([device = ConfigGet(kAudioDeviceKey), sound,
                  gain   = static_cast<float>(volume) / 100.0f] {
        Audio().player().Play(device, sound, gain);
    });
}

void CloseAudio() {
    Audio().Post([] { Audio().player().Close(); });
}

void ShutdownAudio() {
    Audio().Shutdown();
}

}
