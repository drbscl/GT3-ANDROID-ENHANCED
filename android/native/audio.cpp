#include "platform/audio.h"

#include "engine/sound/native/sound_native.h"
#include "platform/log.h"
#include "platform/scheduler.h"
#include "platform/settings.h"

#include <SLES/OpenSLES.h>
#include <SLES/OpenSLES_Android.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace audio {
namespace {

constexpr int kRate = 48000;
constexpr double kFramesPerMs = kRate / 1000.0;
constexpr int kMaxFrames = static_cast<int>(settings::kAudioBufferMax * kFramesPerMs);
constexpr int kChannels = 2;
constexpr unsigned kBuffers = 2;

SLuint32 buffer_bytes(int frames)
{
    return static_cast<SLuint32>(frames * kChannels * sizeof(int16_t));
}

struct Output {
    SLObjectItf engine = nullptr;
    SLObjectItf mix = nullptr;
    SLObjectItf player = nullptr;
    SLPlayItf play = nullptr;
    SLAndroidSimpleBufferQueueItf queue = nullptr;
    int16_t pcm[kBuffers][kMaxFrames * kChannels]{};
    float samples[kMaxFrames * kChannels];
    float previousInput[kChannels]{}, previousOutput[kChannels]{};
    float gain = 1.0f;
    unsigned next = 0;
    std::atomic<int> activeFrames{0}; // frames per buffer, or zero when stopped
    std::atomic<SLresult> enqueueError{SL_RESULT_SUCCESS};
    bool started = false;
};
Output output;

bool check(SLresult result, const char *operation)
{
    if (result == SL_RESULT_SUCCESS)
        return true;
    pclog::write("OpenSL ES: %s failed (%u)", operation, static_cast<unsigned>(result));
    return false;
}

void buffer_ready(SLAndroidSimpleBufferQueueItf queue, void *cookie)
{
    auto &s = *static_cast<Output *>(cookie);
    const int frames = s.activeFrames.load(std::memory_order_acquire);
    if (frames == 0)
        return;
    auto *out = s.pcm[s.next];
    s.next = (s.next + 1) % kBuffers;
    auto *samples = s.samples;
    snd_native_render(samples, frames, sched::now_seconds());
    for (auto *sample = samples, *end = samples + frames * kChannels; sample != end; ++sample)
        *sample *= 0.63f; // SPU2 analog level; file music retains its own level
    snd_native_render_music(samples, frames);
    for (int i = 0; i < frames; ++i) {
        float lr[kChannels];
        for (int c = 0; c < kChannels; ++c) {
            const float sample = samples[kChannels * i + c];
            lr[c] = sample - s.previousInput[c] + 0.9995f * s.previousOutput[c];
            s.previousInput[c] = sample;
            s.previousOutput[c] = lr[c];
        }
        const float peak = std::max(std::abs(lr[0]), std::abs(lr[1]));
        const float ceiling = peak > 1.0f ? 1.0f / peak : 1.0f;
        s.gain = ceiling < s.gain ? ceiling : s.gain + (ceiling - s.gain) * 2.08e-4f;
        for (int c = 0; c < kChannels; ++c)
            out[kChannels * i + c] =
                static_cast<int16_t>(std::clamp(lr[c] * s.gain * 32768.0f, -32768.0f, 32767.0f));
    }
    if (s.activeFrames.load(std::memory_order_acquire) != 0) {
        const SLresult result = (*queue)->Enqueue(queue, out, buffer_bytes(frames));
        if (result != SL_RESULT_SUCCESS) {
            s.enqueueError.store(result, std::memory_order_relaxed);
            s.activeFrames.store(0, std::memory_order_release);
        }
    }
}

bool create(Output &s, int frames)
{
    SLEngineItf engine;
    if (!check(slCreateEngine(&s.engine, 0, nullptr, 0, nullptr, nullptr), "create engine") ||
        !check((*s.engine)->Realize(s.engine, SL_BOOLEAN_FALSE), "realize engine") ||
        !check((*s.engine)->GetInterface(s.engine, SL_IID_ENGINE, &engine), "get engine") ||
        !check((*engine)->CreateOutputMix(engine, &s.mix, 0, nullptr, nullptr), "create output mix") ||
        !check((*s.mix)->Realize(s.mix, SL_BOOLEAN_FALSE), "realize output mix"))
        return false;

    SLDataLocator_AndroidSimpleBufferQueue buffers{SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE, kBuffers};
    SLDataFormat_PCM format{SL_DATAFORMAT_PCM, kChannels, SL_SAMPLINGRATE_48, SL_PCMSAMPLEFORMAT_FIXED_16,
                            SL_PCMSAMPLEFORMAT_FIXED_16, SL_SPEAKER_FRONT_LEFT | SL_SPEAKER_FRONT_RIGHT,
                            SL_BYTEORDER_LITTLEENDIAN};
    SLDataSource source{&buffers, &format};
    SLDataLocator_OutputMix mixer{SL_DATALOCATOR_OUTPUTMIX, s.mix};
    SLDataSink sink{&mixer, nullptr};
    const SLInterfaceID ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE};
    const SLboolean required[] = {SL_BOOLEAN_TRUE};
    if (!check((*engine)->CreateAudioPlayer(engine, &s.player, &source, &sink, 1, ids, required), "create player") ||
        !check((*s.player)->Realize(s.player, SL_BOOLEAN_FALSE), "realize player") ||
        !check((*s.player)->GetInterface(s.player, SL_IID_PLAY, &s.play), "get player") ||
        !check((*s.player)->GetInterface(s.player, ids[0], &s.queue), "get buffer queue") ||
        !check((*s.queue)->RegisterCallback(s.queue, buffer_ready, &s), "register buffer callback"))
        return false;
    const auto bytes = buffer_bytes(frames);
    for (auto &buffer : s.pcm) {
        std::memset(buffer, 0, bytes);
        if (!check((*s.queue)->Enqueue(s.queue, buffer, bytes), "prime buffer queue"))
            return false;
    }
    return true;
}

} // namespace

void init()
{
    auto &s = output;
    if (s.started)
        return;
    snd_native_init();
    s.started = true;
    s.next = 0;
    s.gain = 1.0f;
    std::memset(s.previousInput, 0, sizeof(s.previousInput));
    std::memset(s.previousOutput, 0, sizeof(s.previousOutput));
    const int frames = static_cast<int>(std::lround(settings::audio_buffer_ms() * kFramesPerMs));
    if (!create(s, frames)) {
        shutdown();
        return;
    }
    snd_native_set_scheduled(1, sched::now_seconds);
    snd_native_set_output_latency(frames * kBuffers);
    s.activeFrames.store(frames, std::memory_order_release);
    if (!check((*s.play)->SetPlayState(s.play, SL_PLAYSTATE_PLAYING), "start playback")) {
        shutdown();
        return;
    }
    pclog::write("OpenSL ES: %u x %d frames at %d Hz (%.1f ms queued)",
                 kBuffers, frames, kRate, frames * kBuffers / kFramesPerMs);
}

void shutdown()
{
    auto &s = output;
    s.activeFrames.store(0, std::memory_order_release);
    if (s.play)
        (*s.play)->SetPlayState(s.play, SL_PLAYSTATE_STOPPED);
    if (s.player)
        (*s.player)->Destroy(s.player); // joins outstanding callbacks before the mixer is reset
    check(s.enqueueError.exchange(SL_RESULT_SUCCESS, std::memory_order_relaxed), "enqueue buffer");
    if (s.mix)
        (*s.mix)->Destroy(s.mix);
    if (s.engine)
        (*s.engine)->Destroy(s.engine);
    s.engine = s.mix = s.player = nullptr;
    s.queue = nullptr;
    s.play = nullptr;
    if (s.started) {
        snd_native_shutdown();
        s.started = false;
    }
}

void describe(char *out, size_t n)
{
    const int frames = output.activeFrames.load(std::memory_order_acquire);
    if (frames == 0) {
        std::snprintf(out, n, "NONE");
        return;
    }
    SndNativeScheduleInfo info{};
    snd_native_schedule_info(&info);
    std::snprintf(out, n, "OPENSL ES %.1f + %.1f MS", frames * kBuffers / kFramesPerMs, info.delayMs);
}

} // namespace audio
