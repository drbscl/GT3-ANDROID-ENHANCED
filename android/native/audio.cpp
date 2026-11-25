#include "platform/audio.h"

#include "engine/sound/native/sound_native.h"
#include "platform/log.h"
#include "platform/scheduler.h"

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
constexpr int kFrames = 256;
constexpr unsigned kBuffers = 2;

struct Output {
    SLObjectItf engine = nullptr;
    SLObjectItf mix = nullptr;
    SLObjectItf player = nullptr;
    SLPlayItf play = nullptr;
    SLAndroidSimpleBufferQueueItf queue = nullptr;
    int16_t pcm[kBuffers][kFrames * 2]{};
    float previousInput[2]{}, previousOutput[2]{};
    float gain = 1.0f;
    unsigned next = 0;
    std::atomic<bool> playing{false};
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
    if (!s.playing.load(std::memory_order_acquire))
        return;
    auto &out = s.pcm[s.next];
    s.next = (s.next + 1) % kBuffers;
    float samples[kFrames * 2];
    snd_native_render(samples, kFrames, sched::now_seconds());
    for (float &sample : samples)
        sample *= 0.63f; // SPU2 analog level; file music retains its own level
    snd_native_render_music(samples, kFrames);
    for (int i = 0; i < kFrames; ++i) {
        float lr[2];
        for (int c = 0; c < 2; ++c) {
            const float sample = samples[2 * i + c];
            lr[c] = sample - s.previousInput[c] + 0.9995f * s.previousOutput[c];
            s.previousInput[c] = sample;
            s.previousOutput[c] = lr[c];
        }
        const float peak = std::max(std::abs(lr[0]), std::abs(lr[1]));
        const float ceiling = peak > 1.0f ? 1.0f / peak : 1.0f;
        s.gain = ceiling < s.gain ? ceiling : s.gain + (ceiling - s.gain) * 2.08e-4f;
        for (int c = 0; c < 2; ++c)
            out[2 * i + c] = static_cast<int16_t>(std::clamp(lr[c] * s.gain * 32768.0f, -32768.0f, 32767.0f));
    }
    if (s.playing.load(std::memory_order_acquire) && (*queue)->Enqueue(queue, out, sizeof(out)) != SL_RESULT_SUCCESS)
        s.playing.store(false, std::memory_order_release);
}

bool create(Output &s)
{
    SLEngineItf engine;
    if (!check(slCreateEngine(&s.engine, 0, nullptr, 0, nullptr, nullptr), "create engine") ||
        !check((*s.engine)->Realize(s.engine, SL_BOOLEAN_FALSE), "realize engine") ||
        !check((*s.engine)->GetInterface(s.engine, SL_IID_ENGINE, &engine), "get engine") ||
        !check((*engine)->CreateOutputMix(engine, &s.mix, 0, nullptr, nullptr), "create output mix") ||
        !check((*s.mix)->Realize(s.mix, SL_BOOLEAN_FALSE), "realize output mix"))
        return false;

    SLDataLocator_AndroidSimpleBufferQueue buffers{SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE, kBuffers};
    SLDataFormat_PCM format{SL_DATAFORMAT_PCM, 2, SL_SAMPLINGRATE_48, SL_PCMSAMPLEFORMAT_FIXED_16,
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
    for (auto &buffer : s.pcm)
        if (!check((*s.queue)->Enqueue(s.queue, buffer, sizeof(buffer)), "prime buffer queue"))
            return false;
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
    std::memset(s.pcm, 0, sizeof(s.pcm));
    if (!create(s)) {
        shutdown();
        return;
    }
    snd_native_set_scheduled(1, sched::now_seconds);
    snd_native_set_output_latency(kFrames * kBuffers);
    s.playing.store(true, std::memory_order_release);
    if (!check((*s.play)->SetPlayState(s.play, SL_PLAYSTATE_PLAYING), "start playback"))
        shutdown();
}

void shutdown()
{
    auto &s = output;
    s.playing.store(false, std::memory_order_release);
    if (s.play)
        (*s.play)->SetPlayState(s.play, SL_PLAYSTATE_STOPPED);
    if (s.player)
        (*s.player)->Destroy(s.player); // joins outstanding callbacks before the mixer is reset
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
    if (!output.playing.load(std::memory_order_acquire)) {
        std::snprintf(out, n, "NONE");
        return;
    }
    SndNativeScheduleInfo info{};
    snd_native_schedule_info(&info);
    std::snprintf(out, n, "OPENSL ES %.1f + %.1f MS", 1000.0 * kFrames * kBuffers / kRate, info.delayMs);
}

} // namespace audio
