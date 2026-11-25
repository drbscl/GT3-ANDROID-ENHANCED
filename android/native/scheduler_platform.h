#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <pthread.h>

namespace sched_android {

using Clock = std::chrono::steady_clock;
inline Clock::time_point epoch;
inline std::mutex wakeMutex;
inline std::condition_variable wakeEvent;
inline bool pendingWake;

inline double now_seconds()
{
    return std::chrono::duration<double>(Clock::now() - epoch).count();
}

inline void wake_timer()
{
    {
        std::lock_guard<std::mutex> lock(wakeMutex);
        pendingWake = true;
    }
    wakeEvent.notify_one();
}

inline void wait_until(double seconds)
{
    const auto deadline = epoch + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
    std::unique_lock<std::mutex> lock(wakeMutex);
    wakeEvent.wait_until(lock, deadline, [] { return pendingWake; });
    pendingWake = false;
}

inline int start_thread(void *(*entry)(void *), void *arg, size_t stack)
{
    pthread_attr_t attr;
    int error = pthread_attr_init(&attr);
    if (error)
        return error;
    error = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (!error)
        error = pthread_attr_setstacksize(&attr, stack);
    if (!error) {
        pthread_t thread;
        error = pthread_create(&thread, &attr, entry, arg);
    }
    pthread_attr_destroy(&attr);
    return error;
}

[[noreturn]] inline void exit_thread() { pthread_exit(nullptr); }

inline void spin_pause() { __asm__ volatile("yield"); }

// FPCR/FPSCR: RMode=11 (toward zero), FZ=1 (flush subnormals).
inline void set_game_fpu_mode()
{
#if defined(__aarch64__)
    uint64_t fp;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fp));
    fp |= 7u << 22;
    __asm__ volatile("msr fpcr, %0" :: "r"(fp) : "memory");
#elif defined(__arm__)
    uint32_t fp;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(fp));
    fp |= 7u << 22;
    __asm__ volatile("vmsr fpscr, %0" :: "r"(fp) : "memory");
#else
#error Android scheduler floating point mode needs an ARM target
#endif
}

} // namespace sched_android
