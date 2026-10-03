#pragma once
#include "ShotOnSE.hpp"
#include <array>
#include <mutex>

namespace shotonse {
// Device-independent PCM mixer, also usable for deterministic offline tests.
// Thread safe, bounded to 16 voices; no allocations or buffer destruction in render().
class SoundMixer final {
public:
    static constexpr std::size_t maxVoices = 16;
    static constexpr std::uint32_t sampleRate = 48000;
    VoiceId play(std::shared_ptr<const SoundBuffer> sound, PlayOptions options = {});
    void setVolume(VoiceId id, float volume);
    void stop(VoiceId id);
    void stopAll();
    // Reclaim completed buffers on a non-audio thread, outside the mixer mutex.
    // play() also reclaims completed buffers; SoundPlayer collects automatically.
    void collectFinished();
    [[nodiscard]] std::size_t activeVoiceCount() const;
    void render(std::span<std::int16_t> stereoSamples);
private:
    struct Voice {
        std::shared_ptr<const SoundBuffer> sound;
        VoiceId id = invalidVoice;
        double frame = 0, increment = 1;
        float gain = 0, target = 1;
        bool loop = false;
    };
    using RetiredBuffers = std::array<std::shared_ptr<const SoundBuffer>, maxVoices>;
    void collectFinishedLocked(RetiredBuffers& retired);
    mutable std::mutex mutex_;
    std::array<Voice, maxVoices> voices_{};
    VoiceId nextId_ = 1;
};
}
