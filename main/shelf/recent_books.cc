/**
 * @file recent_books.cc
 * @brief READER_DATA_DIR/recent.txt: the books read lately (see recent_books.h).
 */

#include "recent_books.h"

#include "comic_reader.h" // READER_DATA_DIR, ReaderEnsureDataDir()

#include <cstdio>
#include <sys/stat.h>

#include <esp_log.h>

namespace shelf::recent_books {

namespace {

constexpr const char* kTag = "recent_books";
constexpr const char* kPath = READER_DATA_DIR "/recent.txt";
constexpr const char* kTempPath = READER_DATA_DIR "/recent.tmp";
constexpr const char* kOldPath = READER_DATA_DIR "/last_book.txt"; // before 2026-11-28
constexpr size_t kMaxPath = 1024;
constexpr long kMaxFileBytes = 64 * 1024; // 24 lines of long paths fit many times over

bool StatExists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

ExistsFn s_exists = StatExists;

const char* KindName(Kind kind) {
    return kind == Kind::Epub ? "epub" : "comic";
}

bool PathOk(const std::string& path) {
    return !path.empty() && path.size() <= kMaxPath && path.find_first_of("\r\n\t") == std::string::npos;
}

bool ReadFile(const char* path, std::string* text) {
    std::FILE* f = std::fopen(path, "rb");
    if (f == nullptr) return false;
    char buf[1024];
    text->clear();
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0 && static_cast<long>(text->size()) < kMaxFileBytes) {
        text->append(buf, n);
    }
    std::fclose(f);
    return true;
}

// Written beside it, then put in place: a cut-off write leaves the old list.
bool WriteFile(const std::vector<Entry>& entries) {
    if (!viewer::ReaderEnsureDataDir()) return false;
    const std::string text = Format(entries);
    std::FILE* f = std::fopen(kTempPath, "wb");
    if (f == nullptr) {
        ESP_LOGW(kTag, "cannot write %s", kTempPath);
        return false;
    }
    const bool written = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    const bool closed = std::fclose(f) == 0;
    if (!written || !closed) {
        std::remove(kTempPath);
        ESP_LOGW(kTag, "cannot write %s", kTempPath);
        return false;
    }
    std::remove(kPath); // FAT's rename does not replace a file
    if (std::rename(kTempPath, kPath) != 0) {
        ESP_LOGW(kTag, "cannot rename %s", kTempPath);
        return false;
    }
    return true;
}

// The file as it is (books gone or not); last_book.txt taken over when
// there is no recent.txt yet.
std::vector<Entry> ReadAll() {
    std::string text;
    if (ReadFile(kPath, &text)) return Parse(text);
    // WriteFile() removes the file and then renames its temporary into place
    // (FAT does not rename over a file). Cut between the two, only the
    // temporary is left: taken when it is whole (every line ends with "\n";
    // a list of none is an empty file), and moved into place.
    if (ReadFile(kTempPath, &text) && (text.empty() || text.back() == '\n')) {
        const bool moved = std::rename(kTempPath, kPath) == 0;
        ESP_LOGW(kTag, "%s read (a save was cut short)%s", kTempPath, moved ? "; moved into place" : "");
        return Parse(text);
    }
    std::string old;
    if (!ReadFile(kOldPath, &old)) return {};
    const size_t end = old.find_first_of("\r\n");
    if (end != std::string::npos) old.erase(end);
    std::vector<Entry> entries;
    if (PathOk(old)) entries.push_back(Entry{Kind::Comic, "-", old});
    if (WriteFile(entries)) {
        std::remove(kOldPath);
        ESP_LOGI(kTag, "last_book.txt taken over (%d book)", static_cast<int>(entries.size()));
    }
    return entries;
}

std::vector<Entry> WithoutGone(std::vector<Entry> entries) {
    std::vector<Entry> kept;
    for (Entry& e : entries) {
        if (s_exists(e.path)) kept.push_back(std::move(e));
    }
    return kept;
}

} // namespace

std::vector<Entry> Parse(const std::string& text) {
    std::vector<Entry> entries;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t t1 = line.find('\t');
        const size_t t2 = t1 == std::string::npos ? std::string::npos : line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue; // not three fields
        Entry e;
        const std::string kind = line.substr(0, t1);
        if (kind == "comic") {
            e.kind = Kind::Comic;
        } else if (kind == "epub") {
            e.kind = Kind::Epub;
        } else {
            continue;
        }
        e.when = line.substr(t1 + 1, t2 - t1 - 1);
        if (e.when.empty()) e.when = "-";
        e.path = line.substr(t2 + 1);
        if (!PathOk(e.path)) continue;
        bool repeated = false;
        for (const Entry& seen : entries) repeated = repeated || seen.path == e.path;
        if (!repeated) entries.push_back(std::move(e));
    }
    return entries;
}

std::string Format(const std::vector<Entry>& entries) {
    std::string text;
    for (const Entry& e : entries) {
        text += KindName(e.kind);
        text += '\t';
        text += e.when.empty() ? "-" : e.when;
        text += '\t';
        text += e.path;
        text += '\n';
    }
    return text;
}

std::vector<Entry> MoveToFront(std::vector<Entry> entries, const Entry& entry, int max) {
    std::vector<Entry> out;
    out.push_back(entry);
    for (Entry& e : entries) {
        if (static_cast<int>(out.size()) >= max) break;
        if (e.path != entry.path) out.push_back(std::move(e));
    }
    if (max < 1) out.clear();
    return out;
}

std::vector<Entry> Load() {
    return WithoutGone(ReadAll());
}

bool Touch(const std::string& path, const std::string& when, Kind kind, int max) {
    if (!PathOk(path)) return false;
    const std::vector<Entry> before = ReadAll();
    const std::vector<Entry> after = MoveToFront(WithoutGone(before), Entry{kind, when, path}, max);
    if (!WriteFile(after)) return false;
    ESP_LOGI(kTag, "opened: %s (%d in the history)", path.c_str(), static_cast<int>(after.size()));
    return true;
}

bool Remove(const std::string& path) {
    std::vector<Entry> entries = WithoutGone(ReadAll());
    std::vector<Entry> kept;
    for (Entry& e : entries) {
        if (e.path != path) kept.push_back(std::move(e));
    }
    return WriteFile(kept);
}

bool Clear() {
    std::remove(kOldPath);
    std::remove(kTempPath);
    return std::remove(kPath) == 0 || !StatExists(kPath);
}

std::string Newest() {
    for (const Entry& e : ReadAll()) {
        if (s_exists(e.path)) return e.path;
    }
    return "";
}

std::string NewestOf(Kind kind) {
    for (const Entry& e : ReadAll()) {
        if (e.kind == kind && s_exists(e.path)) return e.path;
    }
    return "";
}

void SetExistsForTest(ExistsFn exists) {
    s_exists = exists != nullptr ? exists : StatExists;
}

} // namespace shelf::recent_books
