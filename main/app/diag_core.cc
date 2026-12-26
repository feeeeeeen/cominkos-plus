/**
 * @file diag_core.cc
 * @brief The diagnostic records' contents (see diag_core.h).
 */

#include "diag_core.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace diag {

namespace {

constexpr int kRanges = static_cast<int>(sizeof(kBucketUpperMs) / sizeof(kBucketUpperMs[0]));
static_assert(2 + kRanges + 1 == kBucketCount, "buckets: boot, wake, the ranges, the last one");

const char* const kLabels[kBucketCount] = {
    "boot",    "wake",    "<100",    "100-149",  "150-199",   "200-249",   "250-299",
    "300-399", "400-499", "500-749", "750-999",  "1000-1999", "2000-4999", "5000-",
};

constexpr const char* kSectionStart = "[";
constexpr const char* kEndMark = "# end";
constexpr const char* kColumns = "off_ms";
constexpr const char* kTotal = "total";

// Splits a line into its space-separated words.
std::vector<std::string> Words(const std::string& line) {
    std::vector<std::string> words;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        const size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t') ++i;
        if (i > start) words.push_back(line.substr(start, i - start));
    }
    return words;
}

bool ParseU32(const std::string& word, uint32_t* out) {
    if (word.empty() || word.size() > 10) return false;
    uint64_t v = 0;
    for (char c : word) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + static_cast<uint64_t>(c - '0');
    }
    if (v > 0xFFFFFFFFull) return false;
    *out = static_cast<uint32_t>(v);
    return true;
}

// "12.5": per mille as a percent with one decimal, in integers.
std::string Percent(uint32_t part, uint32_t whole) {
    if (whole == 0) return "-";
    const uint64_t permille = (static_cast<uint64_t>(part) * 1000 + whole / 2) / whole;
    char text[24];
    std::snprintf(text, sizeof(text), "%u.%u", static_cast<unsigned>(permille / 10),
                  static_cast<unsigned>(permille % 10));
    return text;
}

void AppendRow(std::string* out, const char* label, const Cell& c) {
    const uint32_t n = c.Count();
    char line[160];
    std::snprintf(line, sizeof(line), "%-10s %6u  %6u  %7u  %6s  %6u  %6u  %10u\n", label,
                  static_cast<unsigned>(c.ok), static_cast<unsigned>(c.failed), static_cast<unsigned>(c.retries),
                  Percent(c.failed, n).c_str(), static_cast<unsigned>(n > 0 ? c.ms_sum / n : 0),
                  static_cast<unsigned>(c.ms_max), static_cast<unsigned>(c.ms_sum));
    out->append(line);
}

uint32_t AddSat(uint32_t a, uint32_t b) {
    const uint64_t s = static_cast<uint64_t>(a) + b;
    return s > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(s);
}

} // namespace

// ---- Buckets -----------------------------------------------------------

int BucketFor(bool boot, bool wake, int64_t off_ms) {
    if (boot) return kBucketBoot;
    if (wake) return kBucketWake;
    for (int i = 0; i < kRanges; ++i) {
        if (off_ms < kBucketUpperMs[i]) return 2 + i;
    }
    return kBucketCount - 1;
}

const char* BucketLabel(int bucket) {
    return bucket >= 0 && bucket < kBucketCount ? kLabels[bucket] : "?";
}

int BucketOfLabel(const std::string& label) {
    for (int i = 0; i < kBucketCount; ++i) {
        if (label == kLabels[i]) return i;
    }
    return -1;
}

// ---- The counts --------------------------------------------------------

void Table::Add(int bucket, int tries, int ms) {
    if (bucket < 0 || bucket >= kBucketCount) return;
    Cell& c = cells[bucket];
    if (tries <= 1) {
        c.ok = AddSat(c.ok, 1);
    } else {
        c.failed = AddSat(c.failed, 1);
        c.retries = AddSat(c.retries, static_cast<uint32_t>(tries - 1));
    }
    const uint32_t t = ms > 0 ? static_cast<uint32_t>(ms) : 0;
    c.ms_sum = AddSat(c.ms_sum, t);
    if (t > c.ms_max) c.ms_max = t;
}

void Table::Merge(const Table& other) {
    for (int i = 0; i < kBucketCount; ++i) {
        Cell& c = cells[i];
        const Cell& o = other.cells[i];
        c.ok = AddSat(c.ok, o.ok);
        c.failed = AddSat(c.failed, o.failed);
        c.retries = AddSat(c.retries, o.retries);
        c.ms_sum = AddSat(c.ms_sum, o.ms_sum);
        if (o.ms_max > c.ms_max) c.ms_max = o.ms_max;
    }
}

void Table::Clear() {
    for (Cell& c : cells) c = Cell();
}

bool Table::Empty() const {
    return Count() == 0;
}

uint32_t Table::Failed() const {
    uint32_t n = 0;
    for (const Cell& c : cells) n = AddSat(n, c.failed);
    return n;
}

uint32_t Table::Count() const {
    uint32_t n = 0;
    for (const Cell& c : cells) n = AddSat(n, c.Count());
    return n;
}

bool ParseCounts(const std::string& text, std::vector<Section>* out) {
    out->clear();
    bool ended = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (ended) return false; // something after the end mark
        if (line == kEndMark) {
            ended = true;
            continue;
        }
        if (line[0] == '#') continue;
        if (line.compare(0, 1, kSectionStart) == 0) {
            if (line.size() < 3 || line.back() != ']') return false;
            out->push_back({line.substr(1, line.size() - 2), Table()});
            continue;
        }
        const std::vector<std::string> w = Words(line);
        if (w.empty()) continue;
        if (w[0] == kColumns || w[0] == kTotal) continue;
        // label ok failed retries fail% ms_avg ms_max ms_sum
        if (out->empty() || w.size() != 8) return false;
        const int bucket = BucketOfLabel(w[0]);
        Cell c;
        if (!ParseU32(w[1], &c.ok) || !ParseU32(w[2], &c.failed) || !ParseU32(w[3], &c.retries) ||
            !ParseU32(w[6], &c.ms_max) || !ParseU32(w[7], &c.ms_sum)) {
            return false;
        }
        if (bucket < 0) continue; // a bucket of another build: left out
        out->back().table.cells[bucket] = c;
    }
    return ended;
}

std::string FormatCounts(const std::vector<Section>& sections) {
    std::string out;
    out.append("# ComInkOS Plus: panel power-ups by how long the rails were off before (docs/storage-ja.md)\n");
    out.append("# ok: on at the first try; failed: tried again; retries: the extra tries; ms: the power-up's time\n");
    out.append("# boot: the first after a start; wake: the first after a light sleep\n");
    for (const Section& s : sections) {
        out.append("\n[").append(s.name).append("]\n");
        char head[160];
        std::snprintf(head, sizeof(head), "%-10s %6s  %6s  %7s  %6s  %6s  %6s  %10s\n", kColumns, "ok", "failed",
                      "retries", "fail%", "ms_avg", "ms_max", "ms_sum");
        out.append(head);
        Cell total;
        for (int i = 0; i < kBucketCount; ++i) {
            const Cell& c = s.table.cells[i];
            if (c.Count() == 0) continue;
            AppendRow(&out, kLabels[i], c);
            total.ok = AddSat(total.ok, c.ok);
            total.failed = AddSat(total.failed, c.failed);
            total.retries = AddSat(total.retries, c.retries);
            total.ms_sum = AddSat(total.ms_sum, c.ms_sum);
            if (c.ms_max > total.ms_max) total.ms_max = c.ms_max;
        }
        AppendRow(&out, kTotal, total);
    }
    out.append(kEndMark).append("\n");
    return out;
}

void AddToSections(std::vector<Section>* sections, const std::string& name, const Table& add) {
    for (Section& s : *sections) {
        if (s.name == name) {
            s.table.Merge(add);
            return;
        }
    }
    sections->push_back({name, add});
    while (static_cast<int>(sections->size()) > kMaxSections) sections->erase(sections->begin());
}

// ---- The firmware's name -----------------------------------------------

std::string FirmwareName(const char* version, const char* date, const char* time, const char* elf_sha) {
    std::string sha = elf_sha != nullptr ? elf_sha : "";
    if (sha.size() > static_cast<size_t>(kElfShaChars)) sha.resize(kElfShaChars);
    if (sha.empty()) sha = "?";
    std::string out = version != nullptr ? version : "?";
    out.append(" ").append(date != nullptr ? date : "?");
    out.append(" ").append(time != nullptr ? time : "?");
    out.append(" elf ").append(sha);
    return out;
}

// ---- A failed power-up -------------------------------------------------

const char* SourceName(Source source) {
    switch (source) {
        case Source::Touch: return "touch";
        case Source::Retry: return "retry";
        case Source::Update:
        case Source::Count: break;
    }
    return "update";
}

std::string FormatFailRecord(const FailRecord& r) {
    std::string out;
    out.append(r.time.empty() ? "clock-not-set" : r.time);
    char buf[96];
    std::snprintf(buf, sizeof(buf), " up=%lld.%llds", static_cast<long long>(r.uptime_ms / 1000),
                  static_cast<long long>((r.uptime_ms % 1000) / 100));
    out.append(buf);
    out.append(" off=").append(BucketLabel(r.bucket));
    auto ms = [&](const char* key, int64_t v) {
        if (v < 0) {
            std::snprintf(buf, sizeof(buf), " %s=-", key);
        } else {
            std::snprintf(buf, sizeof(buf), " %s=%lld", key, static_cast<long long>(v));
        }
        out.append(buf);
    };
    ms("off_ms", r.off_ms);
    ms("on_before_ms", r.on_before_ms);
    ms("since_update_ms", r.since_update_ms);
    out.append(" from=").append(SourceName(r.source));
    // Screen names have spaces ("book page"): joined with '_'.
    std::string screen = r.screen.empty() ? "?" : r.screen;
    for (char& c : screen) {
        if (c == ' ') c = '_';
    }
    out.append(" screen=").append(screen);
    std::snprintf(buf, sizeof(buf), " tries=%d ms=%d", r.tries, r.ms);
    out.append(buf);
    out.append(" failed_at=").append(r.failed_at.empty() ? "-" : r.failed_at);
    if (r.regs) {
        std::snprintf(buf, sizeof(buf), " p0=0x%02X revid=0x%02X enable=0x%02X int1=0x%02X int2=0x%02X pg=0x%02X",
                      r.p0, r.revid, r.enable, r.int1, r.int2, r.pg);
        out.append(buf);
    }
    if (r.battery_mv >= 0) {
        std::snprintf(buf, sizeof(buf), " battery_mv=%d battery_ma=%d", r.battery_mv, r.battery_ma);
        out.append(buf);
    }
    out.append(" fw=");
    std::string fw = r.fw.empty() ? "?" : r.fw;
    for (char& c : fw) {
        if (c == ' ') c = '_';
    }
    out.append(fw).append("\n");
    return out;
}

// ---- Files -------------------------------------------------------------

bool ReadFile(const std::string& path, std::string* out, size_t max_bytes) {
    out->clear();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return false;
    char buf[512];
    bool ok = true;
    for (;;) {
        const size_t n = std::fread(buf, 1, sizeof(buf), f);
        if (n == 0) break;
        if (out->size() + n > max_bytes) {
            ok = false;
            break;
        }
        out->append(buf, n);
    }
    if (std::ferror(f)) ok = false;
    std::fclose(f);
    return ok;
}

bool ReadReplaced(const std::string& path, std::string* out, size_t max_bytes) {
    if (ReadFile(path, out, max_bytes)) return true;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f != nullptr) {
        std::fclose(f);
        return false; // there, but not readable (too big): not the .tmp
    }
    return ReadFile(path + ".tmp", out, max_bytes);
}

bool ReplaceFile(const std::string& path, const std::string& text) {
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (f == nullptr) return false;
    const bool written = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    const bool closed = std::fclose(f) == 0;
    if (!written || !closed) {
        std::remove(tmp.c_str());
        return false;
    }
    std::remove(path.c_str());
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

bool MergeCountsFile(const std::string& path, const std::string& name, const Table& add, bool* restarted) {
    if (restarted != nullptr) *restarted = false;
    std::string text;
    std::vector<Section> sections;
    constexpr size_t kMaxBytes = 64 * 1024;
    const bool read = ReadReplaced(path, &text, kMaxBytes);
    if (!read) {
        // Missing: a new file. There but not readable (too big): started again.
        FILE* f = std::fopen(path.c_str(), "rb");
        if (f != nullptr) {
            std::fclose(f);
            if (restarted != nullptr) *restarted = true;
        }
    } else if (!ParseCounts(text, &sections)) {
        sections.clear();
        if (restarted != nullptr) *restarted = true;
    }
    AddToSections(&sections, name, add);
    return ReplaceFile(path, FormatCounts(sections));
}

std::string WithDroppedNote(const std::string& text, uint32_t dropped) {
    if (dropped == 0) return text;
    char note[96];
    std::snprintf(note, sizeof(note), "==== %u record(s) dropped: the card was away too long\n\n",
                  static_cast<unsigned>(dropped));
    return text + note;
}

bool AppendLimited(const std::string& path, const std::string& text, long limit_bytes) {
    long size = 0;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f != nullptr) {
        if (std::fseek(f, 0, SEEK_END) == 0) size = std::ftell(f);
        std::fclose(f);
    }
    if (size > 0 && size + static_cast<long>(text.size()) > limit_bytes) {
        const std::string old = path + ".1";
        std::remove(old.c_str());
        if (std::rename(path.c_str(), old.c_str()) != 0) std::remove(path.c_str());
    }
    f = std::fopen(path.c_str(), "ab");
    if (f == nullptr) return false;
    const bool written = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    const bool closed = std::fclose(f) == 0;
    return written && closed;
}

} // namespace diag
