#include "platform/heap_arena.h"
#include "platform/log.h"

#include <sys/mman.h>

namespace {

struct Arena {
    void *base;
    uint32_t size;
};

Arena reserve_arena()
{
    // Anonymous pages are zeroed and backed only as the game touches them.
    constexpr uint32_t sizes[] = {512u << 20, 256u << 20, 128u << 20};
    for (uint32_t bytes : sizes) {
        void *base = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (base != MAP_FAILED) {
            pclog::write("heap: %u MiB at %p", bytes >> 20, base);
            return {base, bytes};
        }
    }
    pclog::fatal("could not reserve the game heap (128 MiB minimum)");
}

} // namespace

void *heap_arena(uint32_t *size)
{
    static const Arena arena = reserve_arena();
    *size = arena.size;
    return arena.base;
}
