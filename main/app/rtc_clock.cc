/**
 * @file rtc_clock.cc
 * @brief The clock: system time and the PCF8563 (see rtc_clock.h).
 */

#include "rtc_clock.h"

#include "pcf8563.h"

#include <ctime>
#include <esp_app_desc.h>
#include <esp_log.h>
#include <sys/time.h>

namespace rtc_clock {

namespace {
constexpr const char* TAG = "clock";
} // namespace

bool Now(clock_fields::DateTime* out) {
    const time_t now = time(nullptr);
    struct tm tm = {};
    if (gmtime_r(&now, &tm) == nullptr) return false;
    const clock_fields::DateTime t{tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min};
    // Not set: the system time counts from 1970 at the start.
    if (!clock_fields::IsValid(t)) return false;
    if (out != nullptr) *out = t;
    return true;
}

bool Set(const clock_fields::DateTime& t) {
    if (!clock_fields::IsValid(t)) return false;
    struct tm tm = {};
    tm.tm_year = t.year - 1900;
    tm.tm_mon = t.month - 1;
    tm.tm_mday = t.day;
    tm.tm_hour = t.hour;
    tm.tm_min = t.minute;
    tm.tm_sec = 0;
    tm.tm_isdst = 0;
    // No time zone: mktime() takes the calendar as UTC and fills the weekday.
    const time_t ts = mktime(&tm);
    if (ts < 0) return false;
    auto& rtc = Pcf8563::GetInstance();
    // Writing the seconds register also clears the RTC's VL flag (time not trusted).
    if (!rtc.IsReady() || !rtc.SetTime(tm)) {
        ESP_LOGW(TAG, "RTC not written (ready=%d)", rtc.IsReady());
        return false;
    }
    const struct timeval tv = {.tv_sec = ts, .tv_usec = 0};
    settimeofday(&tv, nullptr);
    ESP_LOGI(TAG, "clock set: %04d-%02d-%02d %02d:%02d", t.year, t.month, t.day, t.hour, t.minute);
    return true;
}

clock_fields::DateTime BuildTime() {
    clock_fields::DateTime t;
    const esp_app_desc_t* desc = esp_app_get_description();
    if (desc == nullptr || !clock_fields::ParseBuildTime(desc->date, desc->time, &t)) {
        t = clock_fields::DateTime{2026, 1, 1, 0, 0};
    }
    return t;
}

} // namespace rtc_clock
