/**
 * @file clock_fields.cc
 * @brief Calendar arithmetic for setting the clock (see clock_fields.h).
 */

#include "clock_fields.h"

#include <cstdio>
#include <cstring>

namespace clock_fields {

bool IsLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

int DaysInMonth(int year, int month) {
    static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 31;
    return month == 2 && IsLeapYear(year) ? 29 : kDays[month - 1];
}

bool IsValid(const DateTime& t) {
    return t.year >= kMinYear && t.year <= kMaxYear && t.month >= 1 && t.month <= 12 && t.day >= 1 &&
           t.day <= DaysInMonth(t.year, t.month) && t.hour >= 0 && t.hour <= 23 && t.minute >= 0 && t.minute <= 59;
}

namespace {

// `value` moved by `delta` in first..last, wrapping.
int Wrap(int value, int delta, int first, int last) {
    const int n = last - first + 1;
    int v = (value - first + delta) % n;
    if (v < 0) v += n;
    return first + v;
}

} // namespace

DateTime Step(const DateTime& t, Field field, int delta) {
    DateTime r = t;
    switch (field) {
        case Field::Year: r.year = Wrap(t.year, delta, kMinYear, kMaxYear); break;
        case Field::Month: r.month = Wrap(t.month, delta, 1, 12); break;
        case Field::Day: r.day = Wrap(t.day, delta, 1, DaysInMonth(t.year, t.month)); break;
        case Field::Hour: r.hour = Wrap(t.hour, delta, 0, 23); break;
        case Field::Minute: r.minute = Wrap(t.minute, delta, 0, 59); break;
        case Field::Count: break;
    }
    const int last = DaysInMonth(r.year, r.month);
    if (r.day > last) r.day = last;
    if (r.day < 1) r.day = 1;
    return r;
}

bool ParseBuildTime(const char* date, const char* time, DateTime* out) {
    if (date == nullptr || time == nullptr || out == nullptr) return false;
    static constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                              "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char month_name[4] = {};
    int day = 0;
    int year = 0;
    if (std::sscanf(date, "%3s %d %d", month_name, &day, &year) != 3) return false;
    int month = 0;
    for (int i = 0; i < 12; ++i) {
        if (std::strcmp(month_name, kMonths[i]) == 0) month = i + 1;
    }
    int hour = 0;
    int minute = 0;
    if (std::sscanf(time, "%d:%d", &hour, &minute) != 2) return false;
    const DateTime t{year, month, day, hour, minute};
    if (!IsValid(t)) return false;
    *out = t;
    return true;
}

void FormatDateTime(const DateTime& t, char* text, int size) {
    std::snprintf(text, static_cast<size_t>(size), "%04d-%02d-%02d %02d:%02d", t.year, t.month, t.day, t.hour,
                  t.minute);
}

void FormatClock(int hour, int minute, char* text, int size) {
    std::snprintf(text, static_cast<size_t>(size), "%02d:%02d", hour, minute);
}

} // namespace clock_fields
