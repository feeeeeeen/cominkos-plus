/**
 * @file diag_ring.cc
 * @brief D2's log ring and record rules (see diag_ring.h).
 */

#include "diag_ring.h"

#include <cstdio>
#include <cstring>

namespace diag {

// ---- The lines that do not start a record ------------------------------
//
// Warnings and errors of every start (docs/storage-ja.md) and
// this module's own (a failed write would start a record that is written
// again). Tag, then the start of the text ("" = any text of the tag).
namespace {

struct Quiet {
    const char* tag;
    const char* text;
};

const Quiet kQuiet[] = {
    {"diag", ""},
    {"PowerHw", "boot reset"},        // the previous boot's reset reason, at every start
    {"PowerHw", "sleep regs replay"}, // the S31 sleep workaround's trace, at every start
    {"i2c.common", "GPIO "},          // "GPIO 0 is not usable, maybe conflict with others"
    {"Bh1098", "VCOM read failed"},   // BH1098 V1.03 has no VCOM record
    {"cominkos_plus", "panel VCOM record unavailable"},
    {"epd_dram", ""},                 // the vendor's memory notes, at every start
    {"gpio", "gpio_install_isr_service"}, // "GPIO isr service already installed"
    {"gpio", "conflict found for GPIO"},  // the SD pins, at every mount of the card (a wake, the USB disk)
    {"tusb_desc", "No Qualifier descriptor"}, // esp_tinyusb's default, at every start of the USB disk
};

bool StartsWith(const char* text, int len, const char* prefix) {
    const int n = static_cast<int>(std::strlen(prefix));
    return n <= len && std::memcmp(text, prefix, static_cast<size_t>(n)) == 0;
}

constexpr uint32_t kFnvBasis = 2166136261u;
constexpr uint32_t kFnvPrime = 16777619u;

uint32_t Mix(uint32_t h, char c) {
    return (h ^ static_cast<uint8_t>(c)) * kFnvPrime;
}

} // namespace

bool IsQuietLine(const char* tag, int tag_len, const char* text, int text_len) {
    for (const Quiet& q : kQuiet) {
        if (static_cast<int>(std::strlen(q.tag)) != tag_len || std::memcmp(tag, q.tag, static_cast<size_t>(tag_len)) != 0) {
            continue;
        }
        if (StartsWith(text, text_len, q.text)) return true;
    }
    return false;
}

// ---- The ring ----------------------------------------------------------

void LogRing::Init(char* storage, uint32_t* seqs, int lines) {
    storage_ = storage;
    seqs_ = seqs;
    lines_ = lines;
    newest_ = 0;
    for (int i = 0; i < lines; ++i) seqs_[i] = 0;
}

int WholeUtf8Length(const char* text, int len) {
    int lead = len - 1;
    while (lead >= 0 && len - lead <= 3 && (static_cast<uint8_t>(text[lead]) & 0xC0) == 0x80) --lead;
    if (lead < 0 || len - lead > 4) return len;
    const uint8_t b = static_cast<uint8_t>(text[lead]);
    const int need = b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : (b & 0xF8) == 0xF0 ? 4 : 0;
    if (need == 0 || (b < 0x80 && lead != len - 1)) return len;  // not a lead byte, or ASCII before stray bytes
    return len - lead < need ? lead : len;
}

uint32_t LogRing::Push(const char* text, int len) {
    if (storage_ == nullptr) return 0;
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r')) --len;
    if (len > kLineBytes - 1) len = kLineBytes - 1;
    if (len < 0) len = 0;
    // The caller's buffer may have cut the line inside a character (a
    // Japanese title): it ends at the last whole one.
    len = WholeUtf8Length(text, len);
    const uint32_t seq = ++newest_;
    const int slot = static_cast<int>(seq % static_cast<uint32_t>(lines_));
    char* line = storage_ + static_cast<size_t>(slot) * kLineBytes;
    std::memcpy(line, text, static_cast<size_t>(len));
    line[len] = '\0';
    seqs_[slot] = seq;
    return seq;
}

bool LogRing::Read(uint32_t seq, char* out) const {
    if (storage_ == nullptr || seq == 0 || seq > newest_) return false;
    const int slot = static_cast<int>(seq % static_cast<uint32_t>(lines_));
    if (seqs_[slot] != seq) return false;
    std::memcpy(out, storage_ + static_cast<size_t>(slot) * kLineBytes, kLineBytes);
    out[kLineBytes - 1] = '\0';
    return true;
}

// ---- Lines -------------------------------------------------------------

LineInfo Classify(const char* text, int len) {
    LineInfo info;
    // "W (12345) tag: text"
    if (len < 6 || text[1] != ' ' || text[2] != '(') return info;
    const char level = text[0];
    if (level != 'E' && level != 'W' && level != 'I' && level != 'D' && level != 'V') return info;
    int i = 3;
    while (i < len && text[i] >= '0' && text[i] <= '9') ++i;
    if (i + 1 >= len || text[i] != ')' || text[i + 1] != ' ') return info;
    info.level = level;
    const int tag = i + 2;
    int colon = tag;
    while (colon + 1 < len && !(text[colon] == ':' && text[colon + 1] == ' ')) ++colon;
    if (colon + 1 >= len) return info; // no "tag: "
    const int body = colon + 2;
    int body_len = len - body;
    while (body_len > 0 && (text[body + body_len - 1] == '\n' || text[body + body_len - 1] == '\r')) --body_len;
    if (level != 'E' && level != 'W') return info;
    if (IsQuietLine(text + tag, colon - tag, text + body, body_len)) return info;
    info.starts = true;
    // The key: tag and text, each run of digits as one '#'.
    uint32_t h = Mix(kFnvBasis, level);
    bool in_digits = false;
    for (int k = tag; k < body + body_len; ++k) {
        const char c = text[k];
        const bool digit = c >= '0' && c <= '9';
        if (digit) {
            if (!in_digits) h = Mix(h, '#');
        } else {
            h = Mix(h, c);
        }
        in_digits = digit;
    }
    info.key = h;
    return info;
}

// ---- Records -----------------------------------------------------------

bool Trigger::OnLine(uint32_t seq, const LineInfo& info, uint32_t now_ms) {
    if (!info.starts) return false;
    if (any_ && info.key == last_key_ && now_ms - last_ms_ < kRepeatMs) {
        ++repeats_;
        return false;
    }
    if (open_ || (any_ && now_ms - last_ms_ < kRecordGapMs)) {
        ++missed_;
        return false;
    }
    open_ = true;
    any_ = true;
    last_key_ = info.key;
    last_ms_ = now_ms;
    opened_ms_ = now_ms;
    rec_ = Record();
    rec_.trigger = seq;
    rec_.first = seq + 1 > static_cast<uint32_t>(kLinesBefore) ? seq + 1 - kLinesBefore : 1;
    rec_.last = seq + kLinesAfter;
    return true;
}

bool Trigger::Take(uint32_t newest, uint32_t now_ms, bool force, Record* out) {
    if (!open_) return false;
    if (!force && newest < rec_.last && now_ms - opened_ms_ < kRecordCloseMs) return false;
    if (rec_.last > newest) rec_.last = newest;
    rec_.repeats = repeats_;
    rec_.missed = missed_;
    repeats_ = 0;
    missed_ = 0;
    open_ = false;
    *out = rec_;
    return true;
}

void Trigger::Reset() {
    *this = Trigger();
}

std::string FormatRecordHeader(const std::string& time, int64_t uptime_ms, const std::string& fw, const Record& r,
                               int lost) {
    std::string out = "==== ";
    out.append(time.empty() ? "clock-not-set" : time);
    char buf[160];
    std::snprintf(buf, sizeof(buf), " up=%lld.%llds", static_cast<long long>(uptime_ms / 1000),
                  static_cast<long long>((uptime_ms % 1000) / 100));
    out.append(buf);
    std::string f = fw.empty() ? "?" : fw;
    for (char& c : f) {
        if (c == ' ') c = '_';
    }
    out.append(" fw=").append(f);
    std::snprintf(buf, sizeof(buf), " lines=%u lost=%d same_skipped=%u other_skipped=%u\n",
                  static_cast<unsigned>(r.last >= r.first ? r.last - r.first + 1 : 0), lost,
                  static_cast<unsigned>(r.repeats), static_cast<unsigned>(r.missed));
    out.append(buf);
    return out;
}

} // namespace diag
