/**
 * @file dma_copy.h
 * @brief Large PSRAM-to-PSRAM copies on the AXI GDMA (async memcpy).
 *
 * The CPU copies PSRAM at about 54 MB/s; the GDMA about twice as fast
 * (one 406 KB frame: 7.8 ms -> 4.3 ms, bench 2026-11-21). One copy at a time.
 * Not during a panel update: the update reads PSRAM all along, and a copy
 * running next to it made updates fail (line buffer underrun).
 *
 * Both buffers and the size must meet the GDMA's PSRAM alignment (cache
 * line; DmaCopyAlignment()); otherwise, or if the GDMA is not available,
 * the copy is done by the CPU before the call returns.
 *
 * C linkage: EPDiy's highlevel.c uses it.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Bench only: true makes every copy a CPU copy. */
extern volatile bool g_dma_copy_disable;

/** @brief Alignment (address and size) a buffer needs for the GDMA path. */
size_t DmaCopyAlignment(void);

/**
 * @brief Start copying `n` bytes; DmaCopyWait() before touching `dst` or
 *        writing `src`. Does the copy on the CPU (and returns false) when the
 *        GDMA cannot take it.
 */
bool DmaCopyStart(void* dst, const void* src, size_t n);

/** @brief Wait for the copy DmaCopyStart() started (no-op when none). */
void DmaCopyWait(void);

/** @brief DmaCopyStart() + DmaCopyWait(). */
void DmaCopy(void* dst, const void* src, size_t n);

#ifdef __cplusplus
}
#endif
