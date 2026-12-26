/**
 * @file deep_sleep.h
 * @brief Sleep as in ComInkOS: deep sleep with the sleep screen left on the
 *        panel; the power key wakes the device, which then starts again and
 *        reopens the book that was open.
 *
 * The board's sleep steps follow the vendor's light sleep
 * (power_policy/power_hw.cc: SD parked, TPS65185 asleep, display bus held
 * low, accelerometer INT released, expander keys masked so only the power
 * key (P1.7) drives the shared INT on GPIO2, P5 cut), ending in deep sleep
 * instead: the S31's light sleep needs the vendor's clock workarounds,
 * while a deep sleep wakes through a normal boot. The pin holds are
 * released at boot (epd_board_metalio_eink4_plus_boot_release_holds()).
 *
 * A timer wake ends the sleep when the auto power-off time runs out: the
 * caller powers off then (or sleeps again on external power).
 *
 * What to resume is kept in RTC memory, which a deep sleep keeps.
 */

#pragma once

#include <cstdint>
#include <string>

namespace deep_sleep {

enum class Wake : uint8_t {
    None,   // a normal start (power on, reset, flashing)
    Button, // the power key woke the device
    Timer,  // the auto power-off time ran out while asleep
};

struct Note {
    Wake wake = Wake::None;
    std::string book;         // the book that was open ("" = the bookshelf)
    int power_off_minutes = 0; // auto power-off time when the sleep began (0 = never)
    bool cover = false;        // the panel shows the cover sleep screen (its sleep mark)
    bool home = false;         // slept from the home screen: back there (no book)
    bool books = false;        // slept from the EPUB bookshelf (stage E4): back there (no book)
};

/** @brief Why this start happened, and what to resume; call once at boot (clears the note). */
Note TakeWake();

/**
 * @brief Sleep now. The caller has drawn the sleep screen and saved
 *        everything (progress, light, settings) and closed the book.
 * @param book The book to reopen on wake ("" for the bookshelf).
 * @param power_off_after_us Timer wake after this long (0 = none).
 * @param power_off_minutes Kept for the timer wake (sleep again on external power).
 * @param cover The panel shows the cover sleep screen (kept for the timer
 *        wake: its mark becomes the power off's then).
 * @param home The sleep began on the home screen (a wake without a book goes back there).
 * @note Does not return. If the wake cannot be armed, powers off instead.
 */
[[noreturn]] void Enter(const std::string& book, uint64_t power_off_after_us, int power_off_minutes,
                        bool cover = false, bool home = false, bool books = false);

} // namespace deep_sleep
