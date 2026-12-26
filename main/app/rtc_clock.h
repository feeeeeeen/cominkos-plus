/**
 * @file rtc_clock.h
 * @brief The clock (docs/settings-ja.md): the system time, which
 *        MetalioRtc_Init() sets from the RTC (PCF8563) at every start, and
 *        setting both.
 *
 * Local time throughout: the RTC holds the local calendar and no time zone
 * is set, so the system time's "UTC" is the local time.
 */

#pragma once

#include "clock_fields.h"

namespace rtc_clock {

/**
 * @brief The time now from the system time (no I2C; any task).
 * @return False when it was never set (the RTC's time was not trusted at
 *         the start and none was set since): show no time then
 */
bool Now(clock_fields::DateTime* out);

/**
 * @brief Set the RTC and the system time to `t` (seconds 0). I2C: main task only.
 * @return False when the RTC could not be written (the system time is then not changed)
 */
bool Set(const clock_fields::DateTime& t);

/** @brief The firmware's build time (a start for setting a clock that never was). */
clock_fields::DateTime BuildTime();

} // namespace rtc_clock
