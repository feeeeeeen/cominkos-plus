/**
 * @file clock_fields.h
 * @brief Date and time as the settings screen sets them (docs/settings-ja.md):
 *        year, month, day, hour and minute, local time, no time zone.
 *
 * Plain calendar arithmetic, no ESP-IDF calls (the host test builds it). The
 * RTC and the system time are main/app/rtc_clock.
 */

#pragma once

namespace clock_fields {

constexpr int kMinYear = 2024;
constexpr int kMaxYear = 2099; // the PCF8563 holds 2000..2099

struct DateTime {
    int year = kMinYear;
    int month = 1;  // 1..12
    int day = 1;    // 1..DaysInMonth()
    int hour = 0;   // 0..23
    int minute = 0; // 0..59
};

enum class Field : int { Year, Month, Day, Hour, Minute, Count };

bool IsLeapYear(int year);
/** @brief Days in `month` (1..12) of `year`. */
int DaysInMonth(int year, int month);

/** @brief Whether every field is in its range (the year kMinYear..kMaxYear). */
bool IsValid(const DateTime& t);

/**
 * @brief One field moved by `delta`, wrapping at its ends without carrying
 *        (minute 59 + 1 -> 00 in the same hour; month 12 + 1 -> 1). The day
 *        is then cut to the month's last day (2-30 -> 2-28 / 29).
 */
DateTime Step(const DateTime& t, Field field, int delta);

/**
 * @brief The firmware's build time from __DATE__ / __TIME__ style text
 *        ("Nov 25 2026", "21:05:13"; esp_app_desc_t's date and time).
 * @return False when it cannot be read (out stays as it was)
 */
bool ParseBuildTime(const char* date, const char* time, DateTime* out);

/** @brief "2026-11-25 21:05". */
void FormatDateTime(const DateTime& t, char* text, int size);
/** @brief "21:05". */
void FormatClock(int hour, int minute, char* text, int size);

} // namespace clock_fields
