/**
 * @file simd.h
 * @brief SIMD kernels (ESP32-S31 PIE), each
 *        with a plain C version that gives exactly the same bytes.
 *
 * simd_*() picks the PIE version when it can take the arguments (alignment,
 * sizes) and the C one otherwise; simd_*_c() is always the C one (the bench
 * compares the two on the device, test/host runs the C ones).
 *
 * Buffers for the PIE versions: main RAM or PSRAM, never the ESP32-S31's LP
 * RAM (0x2E000000: what MALLOC_CAP_INTERNAL may return without
 * MALLOC_CAP_DMA while that RAM is in the heap). Weights read from there by
 * the PIE came out wrong.
 *
 * The PIE versions run on one task of this component only, pinned to core 1
 * (the ESP32-S31 has the PIE on that core only, and FreeRTOS re-pins any task
 * that uses it there for good). Hand the work to it with simd_run(); called
 * from any other task, simd_*() uses the C version.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Bench only: non-zero makes simd_run() run its job on the caller (so the C versions). */
extern volatile int g_simd_disable;

/** @brief For the log: microseconds spent in simd_run() and its calls, since boot. */
extern volatile uint32_t g_simd_run_us;
extern volatile uint32_t g_simd_run_calls;

typedef void (*simd_job_fn)(void* arg);

/**
 * @brief Run fn(arg) on the SIMD task and wait for it to return; inside it,
 *        simd_*() use the PIE versions. One job at a time (others wait).
 *
 * Runs fn(arg) on the caller instead (C versions) when there is no PIE, the
 * task could not be started, or the caller is the SIMD task or an interrupt.
 * `fn` gets a 6 KB stack. It must be short (a millisecond or so: the panel
 * update's difference pass waits behind it) and must not block: take locks
 * and gates before simd_run(), never inside `fn`.
 */
void simd_run(simd_job_fn fn, void* arg);

/** @brief True on the SIMD task (simd_*() use the PIE versions). */
bool simd_active(void);

/**
 * @brief Starts the SIMD task now instead of at the first simd_run().
 *
 * The task and its stack stay for the session. Started at boot, they sit
 * in internal RAM before the stacks that come and go (docs/overview-ja.md 2.2).
 * @return true when the task runs
 */
bool simd_start(void);

/**
 * @brief EPDiy's line interlace (epd_interlace_4bpp_line_VE): for each byte p
 *        of two 4 bpp lines, interlaced[2p] = to_lo << 4 | from_lo,
 *        interlaced[2p + 1] = to_hi << 4 | from_hi, col_dirtyness[p] |= to ^ from.
 * @param bytes Bytes per line (pixels / 2)
 * @return Non-zero when the lines differ
 * PIE: all four pointers 16-byte aligned and `bytes` a multiple of 16.
 */
uint32_t simd_interlace_4bpp(const uint8_t* to, const uint8_t* from, uint8_t* interlaced, uint8_t* col_dirtyness,
                             int bytes);
uint32_t simd_interlace_4bpp_c(const uint8_t* to, const uint8_t* from, uint8_t* interlaced, uint8_t* col_dirtyness,
                               int bytes);

/**
 * @brief One output row of the area-average shrink along columns (PageImage
 *        AxisTaps): dst[x] = (128 + sum_k rows[k][x] * weights[k]) >> 8 in
 *        16-bit arithmetic (the weights add up to 256, so it never overflows).
 *
 * PIE: any row alignment; reads up to 31 bytes past the end of each row
 * (keep that much slack after the image: page_image::GrayImage does). When
 * `dst` is not 16-byte aligned (or width not a multiple of 16) the row goes
 * through `line` (16-byte aligned, width rounded up to 16 bytes; nullptr =
 * the C version).
 */
void simd_area_rows(const uint8_t* const* rows, const uint16_t* weights, int taps, uint8_t* dst, int width,
                    uint8_t* line);
void simd_area_rows_c(const uint8_t* const* rows, const uint16_t* weights, int taps, uint8_t* dst, int width);

/**
 * @brief One output row of the Lanczos pass along columns (PageImage
 *        LanczosAxis): dst[x] = clamp((8192 + sum_k rows[k][x] * weights[k])
 *        >> 14, 0, 255), the sum in 32 bits (weights signed, adding up to
 *        1 << 14).
 *
 * PIE: rows and `line` as simd_area_rows(); 8 pixels per accumulator pass.
 */
void simd_lanczos_rows(const uint8_t* const* rows, const int16_t* weights, int taps, uint8_t* dst, int width,
                       uint8_t* line);
void simd_lanczos_rows_c(const uint8_t* const* rows, const int16_t* weights, int taps, uint8_t* dst, int width);

#ifdef __cplusplus
}
#endif
