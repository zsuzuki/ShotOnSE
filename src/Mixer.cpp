#include "ShotOnSE/Mixer.hpp"
#include <algorithm>
#include <cmath>

namespace shotonse {
namespace {
float gain(float value) {
    if (!std::isfinite(value)) throw Error("Volume must be finite");
    return std::clamp(value, 0.f, 1.f);
}
}
VoiceId SoundMixer::play(std::shared_ptr<const SoundBuffer> sound, PlayOptions options) {
    const float volume = gain(options.volume);
    if (!std::isfinite(options.pitch) || options.pitch < .5f || options.pitch > 2.f)
        throw Error("Pitch must be between 0.5 and 2");
    if (!sound || sound->empty()) return invalidVoice;
    RetiredBuffers retired{};
    VoiceId id = invalidVoice;
    {
        std::lock_guard lock(mutex_);
        collectFinishedLocked(retired);
        for (auto &v : voices_) if (!v.sound) {
            id = nextId_++;
            if (nextId_ == invalidVoice) ++nextId_;
            v = {std::move(sound), id, 0, 1, volume, volume, options.loop};
            v.increment = double(v.sound->format().sampleRate) / sampleRate * options.pitch;
            break;
        }
    }
    return id; // Drop the new voice when full; never grow or steal an ambient loop.
}
void SoundMixer::setVolume(VoiceId id, float volume) {
    const float target = gain(volume);
    std::lock_guard lock(mutex_);
    for (auto &v : voices_) if (id != invalidVoice && v.id == id) v.target = target;
}
void SoundMixer::stop(VoiceId id) {
    RetiredBuffers retired{};
    {
        std::lock_guard lock(mutex_);
        for (std::size_t i = 0; i < voices_.size(); ++i) {
            auto &v = voices_[i];
            if (id != invalidVoice && v.id == id) {
                retired[i] = std::move(v.sound);
                v = {};
            }
        }
    }
}
void SoundMixer::stopAll() {
    RetiredBuffers retired{};
    {
        std::lock_guard lock(mutex_);
        for (std::size_t i = 0; i < voices_.size(); ++i) {
            retired[i] = std::move(voices_[i].sound);
            voices_[i] = {};
        }
    }
}
void SoundMixer::collectFinishedLocked(RetiredBuffers& retired) {
    for (std::size_t i = 0; i < voices_.size(); ++i) {
        if (voices_[i].id == invalidVoice) {
            retired[i] = std::move(voices_[i].sound);
            voices_[i] = {};
        }
    }
}
void SoundMixer::collectFinished() {
    RetiredBuffers retired{};
    {
        std::lock_guard lock(mutex_);
        collectFinishedLocked(retired);
    }
}
std::size_t SoundMixer::activeVoiceCount() const {
    std::lock_guard lock(mutex_);
    return std::count_if(voices_.begin(), voices_.end(), [](const auto &v) {return v.id != invalidVoice;});
}
void SoundMixer::render(std::span<std::int16_t> output) {
    if (output.size() % 2) throw Error("Mixer output must contain complete stereo frames");
    std::lock_guard lock(mutex_);
    for (std::size_t offset = 0; offset < output.size();) {
        std::array<float, 1024> mixed{};
        const auto count = std::min(mixed.size(), output.size() - offset);
        for (auto &v : voices_) {
            if (v.id == invalidVoice) continue;
            const auto samples = v.sound->samples();
            const auto channels = v.sound->format().channels;
            const auto frames = samples.size() / channels;
            for (std::size_t frame = 0; frame < count / 2; ++frame) {
                if (v.frame >= frames) {
                    if (v.loop) v.frame = std::fmod(v.frame, double(frames));
                    else {v.id = invalidVoice; break;}
                }
                const auto a = std::size_t(v.frame);
                const auto b = a + 1 < frames ? a + 1 : v.loop ? 0 : a;
                const float fraction = float(v.frame - a);
                v.gain += std::clamp(v.target - v.gain, -1.f / 960, 1.f / 960);
                for (std::size_t channel = 0; channel < 2; ++channel) {
                    const auto c = channels == 1 ? 0 : channel;
                    const float value = samples[a * channels + c] * (1 - fraction) + samples[b * channels + c] * fraction;
                    mixed[2 * frame + channel] += value * v.gain;
                }
                v.frame += v.increment;
            }
            if (!v.loop && v.frame >= frames) v.id = invalidVoice;
        }
        for (std::size_t i = 0; i < count; ++i)
            output[offset + i] = std::int16_t(std::clamp(mixed[i], -32768.f, 32767.f));
        offset += count;
    }
}
}
