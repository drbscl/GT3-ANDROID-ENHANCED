#include "soundtrack_mp3.h"

#include "engine/sound/native/sound_native.h"

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

namespace android_soundtrack {
namespace {

constexpr int kPcm16 = 2;
constexpr int kPcmFloat = 4;
constexpr char kPcmEncoding[] = "pcm-encoding";

struct Mp3 {
    explicit Mp3(const char *file = "") : path(file) {}
    ~Mp3()
    {
        if (codec) {
            if (started)
                AMediaCodec_stop(codec);
            AMediaCodec_delete(codec);
        }
        if (extractor)
            AMediaExtractor_delete(extractor);
    }

    bool open(int fd, int64_t bytes)
    {
        extractor = AMediaExtractor_new();
        if (!extractor || AMediaExtractor_setDataSourceFd(extractor, fd, 0, bytes) != AMEDIA_OK)
            return false;

        const size_t tracks = AMediaExtractor_getTrackCount(extractor);
        for (size_t i = 0; i < tracks; ++i) {
            const std::unique_ptr<AMediaFormat, decltype(&AMediaFormat_delete)> format(
                AMediaExtractor_getTrackFormat(extractor, i), AMediaFormat_delete);
            const char *mime = nullptr;
            if (!format || !AMediaFormat_getString(format.get(), AMEDIAFORMAT_KEY_MIME, &mime) ||
                (std::strcmp(mime, "audio/mpeg") != 0 && std::strcmp(mime, "audio/mpeg-L1") != 0 &&
                 std::strcmp(mime, "audio/mpeg-L2") != 0))
                continue;

            if (!AMediaFormat_getInt32(format.get(), AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate) || rate <= 0 ||
                !AMediaFormat_getInt32(format.get(), AMEDIAFORMAT_KEY_CHANNEL_COUNT, &channels) ||
                channels < 1 || channels > 2 || AMediaExtractor_selectTrack(extractor, i) != AMEDIA_OK)
                return false;
            int64_t durationUs = 0;
            if (AMediaFormat_getInt64(format.get(), AMEDIAFORMAT_KEY_DURATION, &durationUs) && durationUs > 0)
                frames = static_cast<uint64_t>(durationUs / 1000000) * rate +
                         static_cast<uint64_t>(durationUs % 1000000) * rate / 1000000;
            codec = AMediaCodec_createDecoderByType(mime);
            AMediaFormat_setInt32(format.get(), kPcmEncoding, kPcm16);
            started = codec && AMediaCodec_configure(codec, format.get(), nullptr, nullptr, 0) == AMEDIA_OK &&
                      AMediaCodec_start(codec) == AMEDIA_OK;
            return started;
        }
        return false;
    }

    bool seek(uint64_t frame)
    {
        if (failed)
            return false;
        if (outputIndex >= 0)
            release_output();
        const int64_t timeUs = static_cast<int64_t>(frame * 1000000 / rate);
        if (AMediaExtractor_seekTo(extractor, timeUs, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC) != AMEDIA_OK ||
            AMediaCodec_flush(codec) != AMEDIA_OK)
            return false;
        targetUs = timeUs;
        inputEnded = outputEnded = false;
        return true;
    }

    int read(float *dst, int max)
    {
        int written = 0;
        while (written < max) {
            if (outputIndex < 0 && !next_output())
                break;
            const size_t samples = std::min(static_cast<size_t>(max - written) * channels, outputSamples);
            if (encoding == kPcm16) {
                for (size_t i = 0; i < samples; ++i) {
                    int16_t pcm;
                    std::memcpy(&pcm, output + i * sizeof(pcm), sizeof(pcm));
                    dst[i] = pcm * (1.0f / 32768.0f);
                }
            } else {
                std::memcpy(dst, output, samples * sizeof(float));
            }
            dst += samples;
            written += static_cast<int>(samples / channels);
            output += samples * sample_bytes();
            outputSamples -= samples;
            if (!outputSamples)
                release_output();
        }
        return written;
    }

    const std::string path;
    int32_t rate = 0, channels = 0;
    uint64_t frames = 0;

private:
    size_t sample_bytes() const { return encoding == kPcmFloat ? sizeof(float) : sizeof(int16_t); }

    void release_output()
    {
        AMediaCodec_releaseOutputBuffer(codec, outputIndex, false);
        outputIndex = -1;
        output = nullptr;
        outputSamples = 0;
    }

    bool feed_input()
    {
        if (inputEnded)
            return true;
        const ssize_t index = AMediaCodec_dequeueInputBuffer(codec, 0);
        if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER)
            return true;
        if (index < 0)
            return false;

        size_t capacity = 0;
        auto *buffer = AMediaCodec_getInputBuffer(codec, index, &capacity);
        if (!buffer)
            return false;
        const int64_t timeUs = AMediaExtractor_getSampleTime(extractor);
        const ssize_t size = timeUs < 0 ? -1 : AMediaExtractor_readSampleData(extractor, buffer, capacity);
        if (size < 0) {
            inputEnded = true;
            return AMediaCodec_queueInputBuffer(codec, index, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) == AMEDIA_OK;
        }
        if (static_cast<size_t>(size) > capacity ||
            AMediaCodec_queueInputBuffer(codec, index, 0, size, timeUs, 0) != AMEDIA_OK)
            return false;
        AMediaExtractor_advance(extractor);
        return true;
    }

    bool read_format()
    {
        const std::unique_ptr<AMediaFormat, decltype(&AMediaFormat_delete)> format(
            AMediaCodec_getOutputFormat(codec), AMediaFormat_delete);
        int32_t outputRate = 0, outputChannels = 0;
        encoding = kPcm16;
        return format && AMediaFormat_getInt32(format.get(), AMEDIAFORMAT_KEY_SAMPLE_RATE, &outputRate) &&
               AMediaFormat_getInt32(format.get(), AMEDIAFORMAT_KEY_CHANNEL_COUNT, &outputChannels) &&
               outputRate == rate && outputChannels == channels &&
               (!AMediaFormat_getInt32(format.get(), kPcmEncoding, &encoding) ||
                encoding == kPcm16 || encoding == kPcmFloat);
    }

    bool next_output()
    {
        // A broken decoder must not keep the game waiting indefinitely for the feeder to stop.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!outputEnded && std::chrono::steady_clock::now() < deadline && feed_input()) {
            AMediaCodecBufferInfo info{};
            const ssize_t index = AMediaCodec_dequeueOutputBuffer(codec, &info, 2000);
            if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                if (!read_format())
                    break;
                continue;
            }
            if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER || index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED)
                continue;
            if (index < 0)
                break;

            outputIndex = index;
            outputEnded = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
            if (info.size > 0 && !(info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG)) {
                size_t capacity = 0;
                const auto *buffer = AMediaCodec_getOutputBuffer(codec, index, &capacity);
                const size_t frameBytes = sample_bytes() * channels;
                if (!buffer || info.offset < 0 || static_cast<size_t>(info.offset) > capacity ||
                    static_cast<size_t>(info.size) > capacity - info.offset || info.size % frameBytes) {
                    release_output();
                    failed = true;
                    break;
                }
                const size_t count = static_cast<size_t>(info.size) / frameBytes;
                const int64_t deltaUs = targetUs - info.presentationTimeUs;
                const size_t skip = deltaUs > 0 ? std::min<uint64_t>(count, (deltaUs * rate + 999999) / 1000000) : 0;
                if (skip < count) {
                    targetUs = 0;
                    output = buffer + info.offset + skip * frameBytes;
                    outputSamples = (count - skip) * channels;
                    return true;
                }
            }
            release_output();
        }
        failed = failed || !outputEnded;
        return false;
    }

    AMediaExtractor *extractor = nullptr;
    AMediaCodec *codec = nullptr;
    const uint8_t *output = nullptr;
    size_t outputSamples = 0;
    ssize_t outputIndex = -1;
    int64_t targetUs = 0;
    bool failed = false;
    int32_t encoding = kPcm16;
    bool started = false, inputEnded = false, outputEnded = false;
};

std::unique_ptr<Mp3> playing;

} // namespace

bool probe_mp3(int fd, int64_t bytes)
{
    Mp3 decoder;
    float pcm[2];
    return decoder.open(fd, bytes) && decoder.read(pcm, 1) == 1;
}

int start_mp3(const char *path, int loop, const SndNativeBgmFrom *from)
{
    auto mp3 = std::make_unique<Mp3>(path);
    SndNativeBgmDecoder callbacks{};
    callbacks.user = mp3.get();
    callbacks.open = [](void *user, int *rate, int *channels, uint64_t *frames) {
        auto &d = *static_cast<Mp3 *>(user);
        const int fd = ::open(d.path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0)
            return 0;
        struct stat st{};
        const bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && d.open(fd, st.st_size);
        close(fd);
        if (!ok)
            return 0;
        *rate = d.rate;
        *channels = d.channels;
        *frames = d.frames;
        return 1;
    };
    callbacks.read = [](void *user, float *out, int max) { return static_cast<Mp3 *>(user)->read(out, max); };
    callbacks.seek = [](void *user, uint64_t frame) -> int { return static_cast<Mp3 *>(user)->seek(frame); };
    callbacks.rewind = [](void *user) -> int { return static_cast<Mp3 *>(user)->seek(0); };
    const int result = snd_native_bgm_start_decoded_from(&callbacks, loop, from);
    if (result == 0)
        playing = std::move(mp3);
    return result;
}

void release_mp3()
{
    playing.reset();
}

} // namespace android_soundtrack
