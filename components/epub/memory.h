/**
 * @file memory.h
 * @brief Where the EPUB component's C libraries take memory from.
 *
 * expat (XML_ParserCreate_MM) and miniz (the ZIP reader's m_pAlloc) take
 * their blocks through these hooks; the device points them at PSRAM
 * (main/viewer/epub_view.cc): its malloc puts blocks of 16 bytes or less
 * into internal RAM, of which reading has about 90 KB (stage E2:
 * the first chapter took it to 8 bytes). The containers of the component
 * avoid such blocks themselves (no per-word strings, no small vectors kept).
 * Default: malloc / realloc / free.
 */
#pragma once

#include <cstddef>

namespace epub {

struct MemoryHooks {
    void* (*alloc)(size_t bytes) = nullptr;
    void* (*realloc)(void* p, size_t bytes) = nullptr;
    void (*free)(void* p) = nullptr;
    // Optional: whether a block of `bytes` can be had now, with room to
    // spare. Asked before a whole file of the
    // book is read into memory: a failed std::string allocation is not a
    // false on the device (no exceptions: it restarts). Unset: always.
    bool (*can_alloc)(size_t bytes) = nullptr;
};

/** @brief Set before opening a book (all three, or none for the defaults; can_alloc optional). */
void SetMemoryHooks(const MemoryHooks& hooks);

/** @brief MemoryHooks::can_alloc (true when it is not set). */
bool CanAlloc(size_t bytes);

void* Alloc(size_t bytes);
void* Realloc(void* p, size_t bytes);
void Free(void* p);

}  // namespace epub
