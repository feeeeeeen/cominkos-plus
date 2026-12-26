/**
 * @file sleep_test.h
 * @brief Light sleep test build (-DCIP_SLEEPTEST=1; docs/development-ja.md
 *        2.5): with a book open, sleep (light sleep, a few seconds,
 *        the power key wakes too) -> wake -> put the board back -> check,
 *        over and over, with the vendor's S31 workarounds
 *        (boards/common/power_policy/s31_sleep).
 *
 * Each wake checks: a 4 MB PSRAM pattern and the framebuffer (both kept
 * through the sleep), reading the card (a page of the book), the battery
 * gauge and the RTC on I2C, the heap; every 5th wake also a panel update
 * (the book opened again and a page turned). A line every 5 cycles (and on
 * each failure) goes to the log and to READER_DATA_DIR/sleeptest_log.txt;
 * the count is kept in READER_DATA_DIR/sleeptest_state.txt, so after a
 * reset the test goes on from there (and the vendor's sleep trace tells the
 * step the reset came in). Stops after kMaxCycles, or when the power key
 * is held (1.5 s) at a wake; the result is drawn on the panel.
 *
 * The sleep itself is light_sleep::Sleep(), the one the normal sleep uses.
 * Normal builds have none of this test.
 */

#pragma once

#ifdef CIP_SLEEPTEST

namespace sleep_test {

/**
 * @brief The test, after the board, the settings and the reading settings
 *        are up. Returns when it ends and the power key was clicked on the
 *        result screen (the app then starts as usual).
 */
void Run();

} // namespace sleep_test

#endif
