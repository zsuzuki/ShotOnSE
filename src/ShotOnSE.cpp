#include "ShotOnSE/Mixer.hpp"

#include <AudioToolbox/AudioToolbox.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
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

    file.seekg(0, std::ios::end);
    if (file.tellg() < 0 || file.tellg() > 64 * 1024 * 1024) throw Error("WAV exceeds 64 MiB limit");
    file.seekg(0);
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
    if ((format.channels != 1 && format.channels != 2) || format.sampleRate < 8000 ||
        format.sampleRate > 192000 || format.bitsPerSample != 16 || samples.size() % format.channels != 0) {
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
    SoundMixer mixer;
    AudioQueueRef queue = nullptr;
    std::atomic<bool> failed{false};
    std::mutex cleanupMutex;
    std::condition_variable cleanupWake;
    bool stopping = false;
    std::thread cleanupThread;
    Impl() {
        AudioStreamBasicDescription format{};
        format.mSampleRate = SoundMixer::sampleRate;
        format.mFormatID = kAudioFormatLinearPCM;
        format.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
        format.mBytesPerPacket = format.mBytesPerFrame = 4;
        format.mFramesPerPacket = 1;
        format.mChannelsPerFrame = 2;
        format.mBitsPerChannel = 16;
        try {
            checkAudio(AudioQueueNewOutput(&format, &Impl::onBufferPlayed, this, nullptr,
                                          nullptr, 0, &queue), "AudioQueueNewOutput");
            for (int i = 0; i < 3; ++i) {
                AudioQueueBufferRef buffer = nullptr;
                checkAudio(AudioQueueAllocateBuffer(queue, 512 * 4, &buffer), "AudioQueueAllocateBuffer");
                std::memset(buffer->mAudioData, 0, 512 * 4);
                buffer->mAudioDataByteSize = 512 * 4;
                checkAudio(AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr), "AudioQueueEnqueueBuffer");
            }
            checkAudio(AudioQueueStart(queue, nullptr), "AudioQueueStart");
            cleanupThread = std::thread([this] {
                std::unique_lock lock(cleanupMutex);
                while (!cleanupWake.wait_for(lock, std::chrono::milliseconds(10),
                                             [this] { return stopping; })) {
                    lock.unlock();
                    mixer.collectFinished();
                    lock.lock();
                }
            });
        } catch (...) {
            if (queue) AudioQueueDispose(queue, true);
            throw;
        }
    }
    ~Impl() {
        if (queue) AudioQueueDispose(queue, true);
        {
            std::lock_guard lock(cleanupMutex);
            stopping = true;
        }
        cleanupWake.notify_one();
        if (cleanupThread.joinable()) cleanupThread.join();
        mixer.stopAll();
    }
    static void onBufferPlayed(void* data, AudioQueueRef queue, AudioQueueBufferRef buffer) noexcept {
        auto &self = *static_cast<Impl*>(data);
        try {
            self.mixer.render({static_cast<std::int16_t*>(buffer->mAudioData), 512 * 2});
            buffer->mAudioDataByteSize = 512 * 4;
            if (AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr) != noErr) self.failed = true;
        } catch (...) { self.failed = true; }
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
    playVoice(std::make_shared<SoundBuffer>(sound), {volume, 1, false});
}
VoiceId SoundPlayer::playVoice(std::shared_ptr<const SoundBuffer> sound, const PlayOptions& options)
{
    if (!impl_ || impl_->failed) throw Error("SoundPlayer output unavailable");
    return impl_->mixer.play(std::move(sound), options);
}
void SoundPlayer::setVolume(VoiceId id, float volume) { if (impl_) impl_->mixer.setVolume(id, volume); }
void SoundPlayer::stop(VoiceId id) { if (impl_) impl_->mixer.stop(id); }
void SoundPlayer::stopAll() { if (impl_) impl_->mixer.stopAll(); }
std::size_t SoundPlayer::activeVoiceCount() const { return impl_ ? impl_->mixer.activeVoiceCount() : 0; }
bool SoundPlayer::healthy() const noexcept { return impl_ && !impl_->failed; }
} // namespace shotonse
