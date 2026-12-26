/**
 * @file diag_ring.h
 * @brief docs/storage-ja.md without ESP-IDF (built on the PC as
 *        well, test/host/diag_test.cpp): the last log lines in a ring, which
 *        lines start a record (an error or a warning, not one of the
 *        start-up's known ones), and when a record is complete.
 *
 * Nothing here locks: the caller (diag_log.cc) holds its spinlock around
 * LogRing::Push() + Trigger::OnLine() (a copy of one line), and reads lines
 * back one at a time (LogRing::Read()) under the same lock. Classify() works
 * on the caller's own copy, outside the lock.
 */

#pragma once

#include <cstdint>
#include <string>

namespace diag {

/** @brief Bytes kept of a line (with its terminating 0); longer lines are cut. */
constexpr int kLineBytes = 160;

/** @brief Lines of the ring. */
constexpr int kRingLines = 128;

/** @brief Lines kept before the line that starts a record (with it), and after it. */
constexpr int kLinesBefore = 40;
constexpr int kLinesAfter = 10;

/** @brief A record whose later lines do not come is closed after this, ms. */
constexpr uint32_t kRecordCloseMs = 2000;

/** @brief The same line (digits aside) again within this does not start a record, ms. */
constexpr uint32_t kRepeatMs = 10u * 60u * 1000u;

/** @brief Records start this far apart at least, ms. */
constexpr uint32_t kRecordGapMs = 5000;

/** @brief A ring of lines in a caller's buffer of `lines` * kLineBytes bytes. */
class LogRing {
public:
    void Init(char* storage, uint32_t* seqs, int lines);
    bool Ready() const { return storage_ != nullptr; }
    /**
     * @brief One line (a trailing "\n" / "\r\n" dropped, cut to kLineBytes - 1,
     *        a character cut at its end dropped: WholeUtf8Length()).
     * @return Its number (1, 2, ...)
     */
    uint32_t Push(const char* text, int len);
    /** @brief Line `seq` into `out` (kLineBytes); false when it was overwritten or never came. */
    bool Read(uint32_t seq, char* out) const;
    /** @brief The newest line's number (0: none yet). */
    uint32_t Newest() const { return newest_; }
    int Lines() const { return lines_; }

private:
    char* storage_ = nullptr;
    uint32_t* seqs_ = nullptr; // the number of the line in each slot
    int lines_ = 0;
    uint32_t newest_ = 0;
};

/**
 * @brief `len` less a UTF-8 character cut at the end (a lead byte whose
 *        sequence is not complete, with its continuation bytes): a line cut
 *        to kLineBytes - 1 ends at a whole character. Looks back 3 bytes at
 *        most; anything else is left as it is.
 */
int WholeUtf8Length(const char* text, int len);

/** @brief What a log line is. */
struct LineInfo {
    char level = 0;       // 'E', 'W', 'I', ... (0: not an ESP_LOG line)
    bool starts = false;  // an error or a warning that starts a record
    uint32_t key = 0;     // the tag and the text with digits left out (a line again, other numbers)
};

/**
 * @brief The line's level, tag and whether it starts a record. ESP_LOG's
 *        text form: "W (12345) tag: text".
 */
LineInfo Classify(const char* text, int len);

/**
 * @brief Lines that do not start a record: warnings of every start, and this
 *        module's own (diag). The one list, in diag_ring.cc.
 */
bool IsQuietLine(const char* tag, int tag_len, const char* text, int text_len);

/** @brief The lines of a finished record. */
struct Record {
    uint32_t first = 0;   // first line number (inclusive)
    uint32_t last = 0;    // last line number (inclusive)
    uint32_t trigger = 0; // the line that started it
    uint32_t repeats = 0; // lines like a recent record's that did not start one (since the last record)
    uint32_t missed = 0;  // other errors that did not start one (a record open, too soon)
};

/** @brief When records start and end. */
class Trigger {
public:
    /** @brief Line `seq` was pushed at `now_ms`; true when it starts a record. */
    bool OnLine(uint32_t seq, const LineInfo& info, uint32_t now_ms);
    /** @brief A record is open (its later lines may still come). */
    bool Open() const { return open_; }
    /**
     * @brief The open record when its later lines are in, or its time is
     *        up (or `force`): taken, and a new one may start.
     */
    bool Take(uint32_t newest, uint32_t now_ms, bool force, Record* out);
    /** @brief Back to nothing open, nothing counted (the setting off). */
    void Reset();

private:
    bool open_ = false;
    Record rec_;
    uint32_t opened_ms_ = 0;
    bool any_ = false;          // a record was started since the reset
    uint32_t last_key_ = 0;     // the last record's line
    uint32_t last_ms_ = 0;      // when it started
    uint32_t repeats_ = 0;
    uint32_t missed_ = 0;
};

/**
 * @brief A record's first line (ends with '\n'): "==== <time> up=..s fw=..
 *        lines=N lost=N same_skipped=N other_skipped=N".
 */
std::string FormatRecordHeader(const std::string& time, int64_t uptime_ms, const std::string& fw,
                               const Record& r, int lost);

} // namespace diag
