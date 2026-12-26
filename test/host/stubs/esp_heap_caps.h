// Host stand-in for ESP-IDF heap_caps: plain malloc, one big heap.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#define MALLOC_CAP_SPIRAM (1u << 10)
#define MALLOC_CAP_8BIT (1u << 2)
#define MALLOC_CAP_INTERNAL (1u << 11)
#define MALLOC_CAP_DMA (1u << 3)
// PSRAM size reported to PageImage; build.cmd can override (/DHOST_PSRAM_BYTES=...).
#ifndef HOST_PSRAM_BYTES
#define HOST_PSRAM_BYTES (32u * 1024 * 1024)
#endif
inline void* heap_caps_malloc(size_t size, uint32_t) { return std::malloc(size); }
inline void* heap_caps_realloc(void* p, size_t size, uint32_t) { return std::realloc(p, size); }
inline void* heap_caps_calloc(size_t n, size_t size, uint32_t) { return std::calloc(n, size); }
inline void heap_caps_free(void* p) { std::free(p); }
inline size_t heap_caps_get_free_size(uint32_t) { return 64u * 1024 * 1024; }
inline size_t heap_caps_get_largest_free_block(uint32_t) { return 64u * 1024 * 1024; }
inline size_t heap_caps_get_total_size(uint32_t) { return HOST_PSRAM_BYTES; }
