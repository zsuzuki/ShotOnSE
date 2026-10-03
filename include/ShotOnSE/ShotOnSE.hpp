#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace shotonse {

class Error final : public std::runtime_error {
public:
    explicit Error(const std::string& message);
};

struct SoundFormat final {
    std::uint32_t sampleRate = 0;
    std::uint16_t channels = 0;
    std::uint16_t bitsPerSample = 0;
};

class SoundBuffer final {
public:
    static SoundBuffer loadWav(std::string_view path);
    static SoundBuffer fromPcm16(SoundFormat format, std::vector<std::int16_t> samples);

    [[nodiscard]] const SoundFormat& format() const noexcept;
    [[nodiscard]] std::span<const std::int16_t> samples() const noexcept;
    [[nodiscard]] double durationSeconds() const noexcept;
    [[nodiscard]] bool empty() const noexcept;

private:
    SoundFormat format_;
    std::vector<std::int16_t> samples_;
};

using VoiceId = std::uint64_t;
inline constexpr VoiceId invalidVoice = 0;
struct PlayOptions {
    float volume = 1;
    float pitch = 1;
    bool loop = false;
};

class SoundPlayer final {
public:
    SoundPlayer();
    ~SoundPlayer();

    SoundPlayer(const SoundPlayer&) = delete;
    SoundPlayer& operator=(const SoundPlayer&) = delete;
    SoundPlayer(SoundPlayer&&) noexcept;
    SoundPlayer& operator=(SoundPlayer&&) noexcept;

    void play(const SoundBuffer& sound, float volume = 1.0f);
    // The buffer is retained until completion or stop; looping voices use the same handle.
    VoiceId playVoice(std::shared_ptr<const SoundBuffer> sound, const PlayOptions& options);
    void setVolume(VoiceId id, float volume);
    void stop(VoiceId id);
    void stopAll();
    [[nodiscard]] std::size_t activeVoiceCount() const;
    [[nodiscard]] bool healthy() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace shotonse
