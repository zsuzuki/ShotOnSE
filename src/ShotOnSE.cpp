#include "ShotOnSE/ShotOnSE.hpp"

#include <AudioToolbox/AudioToolbox.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_set>

namespace shotonse {
namespace {

struct WavChunkHeader {
    char id[4];
    std::uint32_t size;
};

std::uint16_t readU16(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    if (offset + 2 > bytes.size()) {
        throw Error("Unexpected end of WAV data");
    }
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset]) |
                                      (static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
}

std::uint32_t readU32(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    if (offset + 4 > bytes.size()) {
        throw Error("Unexpected end of WAV data");
    }
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

bool tagEquals(const std::vector<std::uint8_t>& bytes, std::size_t offset, const char* tag)
{
    return offset + 4 <= bytes.size() && std::memcmp(bytes.data() + offset, tag, 4) == 0;
}

std::string osStatusMessage(OSStatus status, std::string_view operation)
{
    char code[5] = {};
    const auto bigEndian = CFSwapInt32HostToBig(static_cast<std::uint32_t>(status));
    std::memcpy(code, &bigEndian, 4);

    std::string message(operation);
    message += " failed: ";
    if (std::all_of(code, code + 4, [](char ch) {
            return ch >= 32 && ch <= 126;
        })) {
        message += "'";
        message += code;
        message += "'";
    } else {
        message += std::to_string(status);
    }
    return message;
}

[[noreturn]] void throwIfAudioError(OSStatus status, std::string_view operation)
{
    throw Error(osStatusMessage(status, operation));
}

void checkAudio(OSStatus status, std::string_view operation)
{
    if (status != noErr) {
        throwIfAudioError(status, operation);
    }
}

struct Playback {
    AudioQueueRef queue = nullptr;
    AudioQueueBufferRef buffer = nullptr;
    std::mutex disposeMutex;
    bool disposed = false;
};

} // namespace

Error::Error(const std::string& message)
    : std::runtime_error(message)
{
}

SoundBuffer SoundBuffer::loadWav(std::string_view path)
{
    std::ifstream file(std::string(path), std::ios::binary);
    if (!file) {
        throw Error("Could not open WAV file: " + std::string(path));
    }

    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
    if (bytes.size() < 12 || !tagEquals(bytes, 0, "RIFF") || !tagEquals(bytes, 8, "WAVE")) {
        throw Error("Not a RIFF/WAVE file: " + std::string(path));
    }

    bool foundFormat = false;
    bool foundData = false;
    std::uint16_t audioFormat = 0;
    SoundFormat format;
    std::size_t dataOffset = 0;
    std::uint32_t dataSize = 0;

    std::size_t offset = 12;
    while (offset + 8 <= bytes.size()) {
        WavChunkHeader chunk {};
        std::memcpy(chunk.id, bytes.data() + offset, 4);
        chunk.size = readU32(bytes, offset + 4);
        offset += 8;

        if (offset + chunk.size > bytes.size()) {
            throw Error("Malformed WAV chunk in: " + std::string(path));
        }

        if (std::memcmp(chunk.id, "fmt ", 4) == 0) {
            if (chunk.size < 16) {
                throw Error("Invalid WAV fmt chunk: " + std::string(path));
            }
            audioFormat = readU16(bytes, offset);
            format.channels = readU16(bytes, offset + 2);
            format.sampleRate = readU32(bytes, offset + 4);
            format.bitsPerSample = readU16(bytes, offset + 14);
            foundFormat = true;
        } else if (std::memcmp(chunk.id, "data", 4) == 0) {
            dataOffset = offset;
            dataSize = chunk.size;
            foundData = true;
        }

        offset += chunk.size + (chunk.size % 2);
    }

    if (!foundFormat || !foundData) {
        throw Error("WAV file must contain fmt and data chunks: " + std::string(path));
    }
    if (audioFormat != 1 || format.bitsPerSample != 16) {
        throw Error("Only 16-bit PCM WAV files are supported: " + std::string(path));
    }
    if (format.channels == 0 || format.sampleRate == 0) {
        throw Error("Invalid WAV format values: " + std::string(path));
    }
    if (dataSize % sizeof(std::int16_t) != 0) {
        throw Error("WAV data is not aligned to 16-bit samples: " + std::string(path));
    }

    std::vector<std::int16_t> samples(dataSize / sizeof(std::int16_t));
    std::memcpy(samples.data(), bytes.data() + dataOffset, dataSize);
    return fromPcm16(format, std::move(samples));
}

SoundBuffer SoundBuffer::fromPcm16(SoundFormat format, std::vector<std::int16_t> samples)
{
    if (format.channels == 0 || format.sampleRate == 0 || format.bitsPerSample != 16) {
        throw Error("SoundBuffer requires 16-bit PCM format with a valid sample rate and channel count");
    }

    SoundBuffer sound;
    sound.format_ = format;
    sound.samples_ = std::move(samples);
    return sound;
}

const SoundFormat& SoundBuffer::format() const noexcept
{
    return format_;
}

std::span<const std::int16_t> SoundBuffer::samples() const noexcept
{
    return samples_;
}

double SoundBuffer::durationSeconds() const noexcept
{
    if (format_.channels == 0 || format_.sampleRate == 0) {
        return 0.0;
    }
    return static_cast<double>(samples_.size()) /
           static_cast<double>(format_.channels * format_.sampleRate);
}

bool SoundBuffer::empty() const noexcept
{
    return samples_.empty();
}

struct SoundPlayer::Impl {
    struct State {
        std::mutex mutex;
        std::unordered_set<Playback*> active;
        bool alive = true;
    };

    std::shared_ptr<State> state = std::make_shared<State>();

    ~Impl()
    {
        shutdown();
    }

    void play(const SoundBuffer& sound, float volume)
    {
        if (sound.empty()) {
            return;
        }

        const auto& format = sound.format();
        AudioStreamBasicDescription description {};
        description.mSampleRate = format.sampleRate;
        description.mFormatID = kAudioFormatLinearPCM;
        description.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
        description.mBytesPerPacket = format.channels * sizeof(std::int16_t);
        description.mFramesPerPacket = 1;
        description.mBytesPerFrame = format.channels * sizeof(std::int16_t);
        description.mChannelsPerFrame = format.channels;
        description.mBitsPerChannel = format.bitsPerSample;

        auto playback = std::make_shared<Playback>();

        try {
            checkAudio(AudioQueueNewOutput(&description, &Impl::onBufferPlayed, nullptr, nullptr,
                                           kCFRunLoopCommonModes, 0, &playback->queue),
                       "AudioQueueNewOutput");

            const auto byteCount = static_cast<UInt32>(sound.samples().size_bytes());
            checkAudio(AudioQueueAllocateBuffer(playback->queue, byteCount, &playback->buffer),
                       "AudioQueueAllocateBuffer");
            std::memcpy(playback->buffer->mAudioData, sound.samples().data(), byteCount);
            playback->buffer->mAudioDataByteSize = byteCount;

            volume = std::clamp(volume, 0.0f, 1.0f);
            checkAudio(AudioQueueSetParameter(playback->queue, kAudioQueueParam_Volume, volume),
                       "AudioQueueSetParameter");
            checkAudio(AudioQueueEnqueueBuffer(playback->queue, playback->buffer, 0, nullptr),
                       "AudioQueueEnqueueBuffer");

            {
                std::lock_guard lock(state->mutex);
                if (state->alive) {
                    state->active.insert(playback.get());
                }
            }

            checkAudio(AudioQueueStart(playback->queue, nullptr), "AudioQueueStart");

            const auto duration = std::chrono::duration<double>(sound.durationSeconds());
            auto sharedState = state;
            std::thread([playback, sharedState, duration] {
                std::this_thread::sleep_for(duration + std::chrono::milliseconds(100));
                {
                    std::lock_guard lock(sharedState->mutex);
                    sharedState->active.erase(playback.get());
                }
                disposePlayback(playback.get());
            }).detach();
        } catch (...) {
            disposePlayback(playback.get());
            throw;
        }
    }

    void stopAll()
    {
        std::vector<Playback*> playbacks;
        {
            std::lock_guard lock(state->mutex);
            playbacks.assign(state->active.begin(), state->active.end());
            state->active.clear();
        }

        for (auto* playback : playbacks) {
            disposePlayback(playback);
        }
    }

    void shutdown()
    {
        std::vector<Playback*> playbacks;
        {
            std::lock_guard lock(state->mutex);
            state->alive = false;
            playbacks.assign(state->active.begin(), state->active.end());
            state->active.clear();
        }

        for (auto* playback : playbacks) {
            disposePlayback(playback);
        }
    }

    static void disposePlayback(Playback* playback)
    {
        if (playback == nullptr) {
            return;
        }
        std::lock_guard lock(playback->disposeMutex);
        if (playback->disposed) {
            return;
        }
        playback->disposed = true;

        if (playback->queue != nullptr) {
            AudioQueueStop(playback->queue, true);
            if (playback->buffer != nullptr) {
                AudioQueueFreeBuffer(playback->queue, playback->buffer);
            }
            AudioQueueDispose(playback->queue, true);
        }
    }

    static void onBufferPlayed(void*, AudioQueueRef, AudioQueueBufferRef)
    {
    }
};

SoundPlayer::SoundPlayer()
    : impl_(std::make_unique<Impl>())
{
}

SoundPlayer::~SoundPlayer() = default;

SoundPlayer::SoundPlayer(SoundPlayer&&) noexcept = default;

SoundPlayer& SoundPlayer::operator=(SoundPlayer&&) noexcept = default;

void SoundPlayer::play(const SoundBuffer& sound, float volume)
{
    impl_->play(sound, volume);
}

void SoundPlayer::stopAll()
{
    impl_->stopAll();
}

} // namespace shotonse
