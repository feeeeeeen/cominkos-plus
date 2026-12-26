/**
 * @file diag.cc
 * @brief Diagnostic records on the card (see diag.h).
 */

#include "diag.h"

#include "comic_reader.h" // READER_DATA_DIR, ReaderEnsureDataDir()
#include "metalio_sd.h"
#include "rtc_clock.h"

#ifndef CIP_DIAG_LOG
#define CIP_DIAG_LOG 1 // D2 (the log around errors); -DCIP_DIAG_LOG=0 leaves it out
#endif
#if CIP_DIAG_LOG
#include "diag_log.h"
#endif

#include <atomic>
#include <cstdio>
#include <ctime>
#include <string>

#include <sys/stat.h>

#include <esp_app_desc.h>
#include <esp_log.h>
#include <esp_timer.h>

namespace diag {

namespace {

constexpr const char* TAG = "diag"; // quiet in diag_ring.cc: its own warnings start no record

constexpr const char* kDir = READER_DATA_DIR "/diag";
constexpr const char* kCountsFile = READER_DATA_DIR "/diag/poweron_counts.txt";
constexpr const char* kFailFile = READER_DATA_DIR "/diag/poweron_fail.txt";
constexpr const char* kLogFile = READER_DATA_DIR "/diag/log_errors.txt";
constexpr long kFailLimitBytes = 256 * 1024;
constexpr long kLogLimitBytes = 256 * 1024;

// The counts go to the card at most this often while awake (and before a
// sleep or a power off): they change at every update.
constexpr int64_t kCountsEveryUs = 10LL * 60 * 1000 * 1000;
// After a failed write, the next try waits this long.
constexpr int64_t kRetryWriteUs = 60LL * 1000 * 1000;
// Text held for the card at most (kept when the card is away for long).
constexpr size_t kMaxFailText = 16 * 1024;
constexpr size_t kMaxLogText = 64 * 1024;

bool s_enabled = true;
Table s_pending;              // counted, not yet on the card
int64_t s_counts_written_us = 0;
int64_t s_write_failed_us = 0;
bool s_write_failed = false;
std::string s_fail_text;      // failed power-ups' lines, not yet on the card
std::string s_log_text;       // D2 records, not yet on the card
uint32_t s_dropped_log = 0;   // records dropped (kMaxLogText)
std::atomic<uint32_t> s_boot_count{0};
std::atomic<uint32_t> s_boot_failed{0};
const char* s_screen = "?";
int s_battery_mv = -1;
int s_battery_ma = 0;

const std::string& Firmware() {
    // The version and build time stay as they were at the first build
    // (ESP-IDF keeps them): the ELF's SHA256 (as "ELF file SHA256" in the
    // start-up log) tells every build apart.
    static const std::string fw = [] {
        const esp_app_desc_t* app = esp_app_get_description();
        char sha[kElfShaChars + 1] = {};
        esp_app_get_elf_sha256(sha, sizeof(sha));
        return FirmwareName(app->version, app->date, app->time, sha);
    }();
    return fw;
}

// "2026-11-30 21:05:12", empty when the clock was never set.
std::string TimeNow() {
    if (!rtc_clock::Now(nullptr)) return {};
    const time_t now = time(nullptr);
    struct tm tm = {};
    if (gmtime_r(&now, &tm) == nullptr) return {};
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &tm);
    return text;
}

int64_t UptimeMs() {
    return esp_timer_get_time() / 1000;
}

void TakeLogRecords(bool force) {
#if CIP_DIAG_LOG
    std::string record;
    while (diag_log::TakeRecord(force, TimeNow(), UptimeMs(), Firmware(), &record)) {
        if (s_log_text.size() + record.size() > kMaxLogText) {
            ++s_dropped_log;
        } else {
            s_log_text.append(record);
        }
        force = false; // one open record at a time: the rest come later
    }
#else
    (void)force;
#endif
}

bool EnsureDir() {
    if (!MetalioSd_Ok() || !viewer::ReaderEnsureDataDir()) return false;
    struct stat st;
    if (stat(kDir, &st) == 0) return S_ISDIR(st.st_mode);
    return mkdir(kDir, 0775) == 0;
}

bool CountsDue(int64_t now_us, bool all) {
    if (s_pending.Empty()) return false;
    return all || s_counts_written_us == 0 || now_us - s_counts_written_us >= kCountsEveryUs;
}

// One file (`all`: every one due). False when nothing was written or a write failed.
bool WriteSome(bool all) {
    const int64_t now = esp_timer_get_time();
    const bool counts = CountsDue(now, all);
    if (s_fail_text.empty() && s_log_text.empty() && !counts) return false;
    if (!EnsureDir()) return false;
    const int64_t t0 = now;
    bool ok = true;
    int written = 0;
    if (!s_fail_text.empty()) {
        if (AppendLimited(kFailFile, s_fail_text, kFailLimitBytes)) {
            s_fail_text.clear();
            ++written;
        } else {
            ok = false;
        }
    }
    if (ok && (all || written == 0) && !s_log_text.empty()) {
        // The note of records lost goes with this write only; both are kept
        // as they were when it fails (the next try writes them once).
        if (AppendLimited(kLogFile, WithDroppedNote(s_log_text, s_dropped_log), kLogLimitBytes)) {
            s_log_text.clear();
            s_dropped_log = 0;
            ++written;
        } else {
            ok = false;
        }
    }
    if (ok && (all || written == 0) && CountsDue(now, all)) {
        bool restarted = false;
        if (MergeCountsFile(kCountsFile, "fw " + Firmware(), s_pending, &restarted)) {
            s_pending.Clear();
            s_counts_written_us = now;
            ++written;
            if (restarted) ESP_LOGW(TAG, "%s was not a counts file: started again", kCountsFile);
        } else {
            ok = false;
        }
    }
    s_write_failed = !ok;
    if (!ok) {
        s_write_failed_us = esp_timer_get_time();
        ESP_LOGW(TAG, "a record not written to the card (again in %lld s)",
                 static_cast<long long>(kRetryWriteUs / 1000000));
    } else {
        ESP_LOGI(TAG, "%d file(s) written in %lld ms", written,
                 static_cast<long long>((esp_timer_get_time() - t0) / 1000));
    }
    return ok && written > 0;
}

} // namespace

void EarlyStart() {
#if CIP_DIAG_LOG
    if (!diag_log::Start()) ESP_LOGW(TAG, "log ring: no memory");
#endif
}

void SetEnabled(bool on) {
    if (on == s_enabled) return;
    s_enabled = on;
#if CIP_DIAG_LOG
    if (on) {
        if (!diag_log::Start()) ESP_LOGW(TAG, "log ring: no memory");
    } else {
        diag_log::Stop();
    }
#endif
    if (!on) {
        // Nothing more from this boot: what was not written is dropped.
        s_pending.Clear();
        s_fail_text.clear();
        s_log_text.clear();
        s_dropped_log = 0;
    }
    ESP_LOGI(TAG, "records %s", on ? "on" : "off");
}

bool Enabled() {
    return s_enabled;
}

void NotePowerOn(const PowerOnNote& note) {
    if (!s_enabled) return;
    const int bucket = BucketFor(note.boot, note.wake, note.off_ms);
    s_pending.Add(bucket, note.tries, note.ms);
    s_boot_count.fetch_add(1);
    if (note.tries <= 1) return;
    s_boot_failed.fetch_add(1);
    FailRecord r;
    r.time = TimeNow();
    r.uptime_ms = UptimeMs();
    r.fw = Firmware();
    r.bucket = bucket;
    r.off_ms = note.off_ms;
    r.on_before_ms = note.on_before_ms;
    r.since_update_ms = note.since_update_ms;
    r.source = note.source;
    r.screen = s_screen;
    r.tries = note.tries;
    r.ms = note.ms;
    r.failed_at = note.failed_at != nullptr ? note.failed_at : "";
    r.regs = note.regs;
    r.p0 = note.p0;
    r.revid = note.revid;
    r.enable = note.enable;
    r.int1 = note.int1;
    r.int2 = note.int2;
    r.pg = note.pg;
    r.battery_mv = s_battery_mv;
    r.battery_ma = s_battery_ma;
    const std::string line = FormatFailRecord(r);
    if (s_fail_text.size() + line.size() <= kMaxFailText) s_fail_text.append(line);
    ESP_LOGI(TAG, "power-up tried again noted: off %s (%lld ms), from %s, %s, %d tries", BucketLabel(bucket),
             static_cast<long long>(note.off_ms), SourceName(note.source), s_screen, note.tries);
}

void SetScreen(const char* name) {
    s_screen = name != nullptr ? name : "?";
}

void SetBattery(int mv, int ma) {
    s_battery_mv = mv;
    s_battery_ma = ma;
}

void Poll(bool quiet) {
    if (!s_enabled) return;
    TakeLogRecords(false);
    if (!quiet) return;
    if (s_write_failed && esp_timer_get_time() - s_write_failed_us < kRetryWriteUs) return;
    WriteSome(false);
}

void Flush(const char* why) {
    if (!s_enabled) return;
    TakeLogRecords(true);
    if (s_pending.Empty() && s_fail_text.empty() && s_log_text.empty()) return;
    ESP_LOGI(TAG, "writing the records (%s)", why);
    WriteSome(true);
}

void SinceBoot(uint32_t* count, uint32_t* failed) {
    *count = s_boot_count.load();
    *failed = s_boot_failed.load();
}

} // namespace diag
