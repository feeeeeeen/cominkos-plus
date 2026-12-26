/**
 * @file diag_core.h
 * @brief The diagnostic records' contents (docs/storage-ja.md),
 *        without ESP-IDF: built on the PC as well (test/host/diag_test.cpp).
 *
 * D1, the panel power-ups: every power-up of the TPS65185 rails is counted
 * by how long the rails had been off before it (the buckets below), as on
 * at the first try (ok) or tried again (failed). The counts are added up in
 * a text file on the card, one section per firmware build:
 *
 *     # ComInkOS Plus: panel power-ups by how long the rails were off before
 *     [fw 268cd02 Nov 30 2026 12:00:00]
 *     off_ms       ok  failed  retries   fail%  ms_avg  ms_max      ms_sum
 *     boot          3       0        0     0.0     104     110         312
 *     200-249     140       2        2     1.4     106     421       15052
 *     # end
 *
 * A failed power-up also leaves one line in an appended file
 * (FormatFailRecord()). Files are replaced as ".tmp written -> the file
 * removed -> renamed" (a reader takes the .tmp when the file is missing),
 * and appended files are kept under a size limit by moving the file to
 * ".1" (one generation).
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace diag {

// ---- Buckets -----------------------------------------------------------

/**
 * @brief Buckets of the time off before a power-up: the first power-up
 *        after the start ("boot") and after a light sleep (the TPS65185 was
 *        asleep: "wake"), then ranges of ms, finer up to 500 ms (the
 *        failures seen were at about 210 ms).
 */
constexpr int kBucketBoot = 0;
constexpr int kBucketWake = 1;
constexpr int kBucketCount = 14;

/** @brief Upper bounds (exclusive) of the ms ranges, bucket 2 onwards; the last one has none. */
constexpr int kBucketUpperMs[] = {100, 150, 200, 250, 300, 400, 500, 750, 1000, 2000, 5000};

/** @brief The bucket of a power-up. `off_ms`: rails off before it (ignored for boot / wake). */
int BucketFor(bool boot, bool wake, int64_t off_ms);

/** @brief "boot", "wake", "<100", "100-149", ..., "5000-". */
const char* BucketLabel(int bucket);

/** @brief The bucket of a label (-1: none). */
int BucketOfLabel(const std::string& label);

// ---- The counts --------------------------------------------------------

struct Cell {
    uint32_t ok = 0;      // on at the first try
    uint32_t failed = 0;  // tried again (on at a later try, or not at all)
    uint32_t retries = 0; // the extra tries
    uint32_t ms_sum = 0;  // power-up times added up
    uint32_t ms_max = 0;
    uint32_t Count() const { return ok + failed; }
};

struct Table {
    Cell cells[kBucketCount];
    /** @brief One power-up: `tries` 1 = on at the first try; `ms` its time. */
    void Add(int bucket, int tries, int ms);
    void Merge(const Table& other);
    void Clear();
    bool Empty() const;
    uint32_t Failed() const;
    uint32_t Count() const;
};

/** @brief One firmware build's counts in the file. */
struct Section {
    std::string name; // "fw <version> <build date> <time>"
    Table table;
};

/** @brief Sections kept in the file (the oldest dropped). */
constexpr int kMaxSections = 8;

/**
 * @brief Read a counts file's text.
 * @return False when it is not one (no end mark, a broken row): the caller
 *         starts a new file then
 */
bool ParseCounts(const std::string& text, std::vector<Section>* out);

/** @brief The file's text for `sections`. */
std::string FormatCounts(const std::vector<Section>& sections);

/** @brief `add` added to the section `name` (a new one at the end; kMaxSections kept). */
void AddToSections(std::vector<Section>* sections, const std::string& name, const Table& add);

// ---- The firmware's name -----------------------------------------------

/** @brief Hex digits of the app ELF's SHA256 in the name. */
constexpr int kElfShaChars = 8;

/**
 * @brief "<version> <date> <time> elf <sha>" (the sections' name in the
 *        counts file, and `fw=` with '_' for the spaces in the others). The
 *        version and build time do not change at every build; the ELF's
 *        SHA256 does. `elf_sha` is cut to kElfShaChars ("?" when empty).
 */
std::string FirmwareName(const char* version, const char* date, const char* time, const char* elf_sha);

// ---- A failed power-up -------------------------------------------------

/** @brief Where a power-up came from (PanelPower_OnFrom()). */
enum class Source : uint8_t { Update, Touch, Retry, Count };
const char* SourceName(Source source);

struct FailRecord {
    std::string time;          // "2026-11-30 21:05:12", empty when the clock is not set
    int64_t uptime_ms = 0;     // since the start
    std::string fw;            // "<version> <build date> <time>"
    int bucket = 0;
    int64_t off_ms = -1;       // rails off before (-1: none since the start)
    int64_t on_before_ms = -1; // how long they were on the time before (-1: unknown)
    int64_t since_update_ms = -1; // since the last update ended (-1: none since the start)
    Source source = Source::Update;
    std::string screen;        // "bookshelf", "book page", ...
    int tries = 1;             // 2: on at the second try
    int ms = 0;                // the power-up's time (all tries)
    std::string failed_at;     // the first failed try's step (the driver's name)
    bool regs = false;         // the registers below were read at that failure
    uint8_t p0 = 0, revid = 0, enable = 0, int1 = 0, int2 = 0, pg = 0;
    int battery_mv = -1;       // last reading (-1: none)
    int battery_ma = 0;
};

/** @brief One line (ends with '\n'): `key=value` fields, the time first. */
std::string FormatFailRecord(const FailRecord& r);

// ---- Files (stdio) -----------------------------------------------------

/** @brief The whole file (at most `max_bytes`); false when it cannot be read. */
bool ReadFile(const std::string& path, std::string* out, size_t max_bytes);

/** @brief The file, or its ".tmp" when the file is missing (a replace cut short). */
bool ReadReplaced(const std::string& path, std::string* out, size_t max_bytes);

/** @brief `text` written to `path` + ".tmp", the file removed, the .tmp renamed. */
bool ReplaceFile(const std::string& path, const std::string& text);

/**
 * @brief The counts file with `add` added to the section `name`. A file
 *        that is not a counts file is started again (its text is lost).
 * @param restarted Set when the old file was broken (may be null)
 */
bool MergeCountsFile(const std::string& path, const std::string& name, const Table& add, bool* restarted);

/**
 * @brief `text` appended to `path`. When the file would pass `limit_bytes`,
 *        it becomes `path` + ".1" first (an older ".1" removed).
 */
bool AppendLimited(const std::string& path, const std::string& text, long limit_bytes);

/**
 * @brief The record text to write: `text`, then a note of `dropped` records
 *        lost while the card was away (none when 0). The caller keeps its
 *        own text and count until the write succeeds, so a failed write
 *        does not add the note twice.
 */
std::string WithDroppedNote(const std::string& text, uint32_t dropped);

} // namespace diag
