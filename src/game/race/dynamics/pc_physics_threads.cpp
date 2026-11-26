/* pc_physics_threads.cpp - the cars' own part of the frame on native worker
 * threads (pc_physics_threads.h).  No original: new PC code. */
#include "game/race/dynamics/pc_physics_threads.h"
#include "libc.h"                               /* printf */
#include "platform/settings.h"                  /* settings::physics_threads */

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

#include <stdlib.h>                             /* getenv, atoi */
#ifdef __ANDROID__
#include <fenv.h>
#else
#include <float.h>                              /* __control87_2 */
#include <emmintrin.h>                          /* _mm_pause, _mm_getcsr, _mm_setcsr */
#endif

namespace {

enum { kMaxWorkers = 16 };

struct FpuMode {
#ifdef __ANDROID__
    fenv_t env{};

    void capture() { fegetenv(&env); }
    void apply() const {
        fesetenv(&env);
        feclearexcept(FE_ALL_EXCEPT);
    }
#else
    static constexpr unsigned kX87Mask = _MCW_EM | _MCW_RC | _MCW_PC;
    unsigned x87 = 0, csr = 0;

    void capture() {
        __control87_2(0, 0, &x87, nullptr);
        csr = _mm_getcsr() & ~0x3Fu; // do not propagate sticky exception flags
    }
    void apply() const {
        unsigned current;
        __control87_2(x87, kX87Mask, &current, nullptr);
        _mm_setcsr(csr);
    }
#endif
};

/* The pool's job (one at a time).  The plain fields are written under mtx
 * while no worker is inside a job; a worker copies them under mtx. */
struct Pool {
    std::mutex              mtx;
    std::condition_variable wake;
    unsigned                gen = 0;        /* +1 for every job */
    bool                    open = false;   /* workers may still join the job */
    PcCarJob                job = nullptr;
    void                   *ctx = nullptr;
    int                     last = 0;       /* the end of the cars */
    FpuMode                 fpu;            /* the caller's rounding and denormal mode */
    std::atomic<int>        next{0};        /* the next car to take */
    std::atomic<int>        left{0};        /* the cars not done */
    std::atomic<int>        inside{0};      /* the workers inside the job */
};

/* Never freed: the workers wait on it until the process ends (a static
 * object's destructor would run under them at exit). */
Pool *g_pool;
int   g_workers = -1;                       /* -1: GT3PC_PHYSICS_THREADS not read yet */

/* Takes the job's cars until none is left. */
void take_cars(Pool *p, PcCarJob job, void *ctx, int last)
{
    for (;;) {
        int i = p->next.fetch_add(1, std::memory_order_relaxed);

        if (i >= last)
            break;
        job(ctx, i);
        p->left.fetch_sub(1, std::memory_order_release);
    }
}

/* Until *n is 0: spinning a while (a job is short), then giving the OS
 * thread's time slice away - never the game's scheduler. */
void wait_zero(std::atomic<int> *n)
{
    int spins = 0;

    while (n->load(std::memory_order_acquire) != 0) {
        if (++spins < 4000) {
#ifdef __ANDROID__
            __asm__ volatile("yield");
#else
            _mm_pause();
#endif
        } else
            std::this_thread::yield();
    }
}

void worker_main(Pool *p)
{
    unsigned seen = 0;

    for (;;) {
        PcCarJob job;
        void *ctx;
        int last;
        FpuMode fpu;

        {
            std::unique_lock<std::mutex> lock(p->mtx);

            p->wake.wait(lock, [&] { return p->gen != seen; });
            seen = p->gen;
            if (!p->open)
                continue;                   /* done before this worker woke */
            job = p->job;
            ctx = p->ctx;
            last = p->last;
            fpu = p->fpu;
            p->inside.fetch_add(1, std::memory_order_relaxed);
        }
        fpu.apply();
        take_cars(p, job, ctx, last);
        p->inside.fetch_sub(1, std::memory_order_release);
    }
}

}  // namespace

int pc_physics_threads(void)
{
    if (g_workers < 0) {
        /* GT3PC_PHYSICS_THREADS, else [Debug] PhysicsThreads (the launcher's
         * Debug tab) */
        const char *e = getenv("GT3PC_PHYSICS_THREADS");
        int n = e != NULL ? atoi(e) : settings::physics_threads();
        const bool automatic = n == settings::kPhysicsThreadsAuto;
        if (automatic) {
            /* auto: every logical core but the one of the game thread,
             * which takes cars too */
            const int cores = (int)std::thread::hardware_concurrency();
            n = cores > 1 ? cores - 1 : 0;
        }

        if (n < 0)
            n = 0;
        if (n > kMaxWorkers)
            n = kMaxWorkers;
        g_workers = n;
        if (n > 0) {
            g_pool = new Pool;
            for (int i = 0; i < n; i++)
                std::thread(worker_main, g_pool).detach();
            printf("physics: %s: %d worker threads for the cars' own steps of a frame%s\n",
                   e != NULL ? "GT3PC_PHYSICS_THREADS" : "[Debug] PhysicsThreads", n,
                   automatic ? " (auto: the logical cores less one, at most 16)" : "");
        }
    }
    return g_workers;
}

void pc_physics_run(PcCarJob job, void *ctx, int first, int last)
{
    Pool *p = g_pool;

    if (p == nullptr || last - first < 2) {
        for (int i = first; i < last; i++)
            job(ctx, i);
        return;
    }
    FpuMode fpu;
    fpu.capture();
    {
        std::lock_guard<std::mutex> lock(p->mtx);

        p->job = job;
        p->ctx = ctx;
        p->last = last;
        p->fpu = fpu;
        p->next.store(first, std::memory_order_relaxed);
        p->left.store(last - first, std::memory_order_relaxed);
        p->open = true;
        p->gen++;
    }
    p->wake.notify_all();
    take_cars(p, job, ctx, last);
    wait_zero(&p->left);
    {
        std::lock_guard<std::mutex> lock(p->mtx);

        p->open = false;                    /* no worker joins any more */
    }
    wait_zero(&p->inside);                  /* and none is still taking cars */
}
