/**
 * @file bench.h
 * @brief Boot-time comparison of the page pipeline choices (CIP_BENCH builds only).
 */

#pragma once

/** @brief Time and compare the resize / JPEG decode choices on a few pages; nothing in normal builds. */
void Bench_Run();
