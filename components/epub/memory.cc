#include "memory.h"

#include <cstdlib>

namespace epub {

namespace {
MemoryHooks g_hooks;
}  // namespace

void SetMemoryHooks(const MemoryHooks& hooks) {
    if (hooks.alloc && hooks.realloc && hooks.free) {
        g_hooks = hooks;
    } else {
        g_hooks = MemoryHooks();
    }
}

bool CanAlloc(size_t bytes) {
    return g_hooks.can_alloc ? g_hooks.can_alloc(bytes) : true;
}

void* Alloc(size_t bytes) {
    return g_hooks.alloc ? g_hooks.alloc(bytes) : std::malloc(bytes);
}

void* Realloc(void* p, size_t bytes) {
    return g_hooks.realloc ? g_hooks.realloc(p, bytes) : std::realloc(p, bytes);
}

void Free(void* p) {
    if (g_hooks.free) {
        g_hooks.free(p);
    } else {
        std::free(p);
    }
}

}  // namespace epub
