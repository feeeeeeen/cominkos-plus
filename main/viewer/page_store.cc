/**
 * @file page_store.cc
 * @brief Per-book file of prepared frames.
 */

#include "page_store.h"

#include "comic_reader.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <dirent.h>
#include <esp_log.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <sys/stat.h>
#include <unistd.h>

namespace viewer {
namespace page_store {

namespace {

constexpr const char* TAG = "page_store";
constexpr const char* kDir = READER_DATA_DIR "/pages";
constexpr const char* kRecent = READER_DATA_DIR "/pages/recent.txt";
constexpr char kMagic[4] = {'C', 'I', 'P', 'G'};
constexpr uint8_t kVersion = 1;
// Bump when the pipeline changes what a frame looks like for the same settings.
// 2: the curves of ToneSettings::autoTone changed.
constexpr uint32_t kPipelineVersion = 2;
constexpr size_t kHeader = 32;
int64_t s_limit_bytes = 2LL * 1024 * 1024 * 1024; // ComInkOS: 2 GB by default; 0 = no limit

std::mutex s_mutex;
bool s_enabled = true;
FILE* s_file = nullptr;
std::string s_path;              // the open book's store file
uint64_t s_book_key = 0;         // book file identity (path, size, time)
uint64_t s_settings_key = 0;     // current settings' key (KeyFor)
int s_page_count = 0;
int s_halves = 1;                // table entries a page: 2 with 見開きの分割 on
constexpr uint32_t kNotSplit = 1; // a second half's offset: the image is not split
std::vector<uint32_t> s_offset;  // 0 = not stored
std::vector<uint32_t> s_crc;
bool s_failed = false;           // a write failed (card full?): stop writing for this book

int64_t NowMs() {
    return esp_timer_get_time() / 1000;
}

uint64_t Fnv(uint64_t h, const void* data, size_t size) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

constexpr uint64_t kFnvBasis = 1469598103934665603ULL;

void PutU32(uint8_t* out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out[i] = static_cast<uint8_t>(v >> (8 * i));
}

uint32_t GetU32(const uint8_t* in) {
    return in[0] | (in[1] << 8) | (in[2] << 16) | (static_cast<uint32_t>(in[3]) << 24);
}

void PutU64(uint8_t* out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>(v >> (8 * i));
}

uint64_t GetU64(const uint8_t* in) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | in[i];
    return v;
}

std::string HashName(uint64_t h) {
    char name[24];
    std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(h));
    return name;
}

bool EnsureDir() {
    if (!ReaderEnsureDataDir()) return false;
    struct stat st;
    return stat(kDir, &st) == 0 || mkdir(kDir, 0775) == 0;
}

uint64_t FileKey() {
    return Fnv(s_book_key, &s_settings_key, sizeof(s_settings_key));
}

void CloseLocked() {
    if (s_file != nullptr) std::fclose(s_file);
    s_file = nullptr;
    s_offset.clear();
    s_crc.clear();
    s_page_count = 0;
    s_halves = 1;
    s_failed = false;
}

int Entries() {
    return s_page_count * s_halves;
}

// Start the book's file again: header and an empty table.
bool CreateLocked() {
    if (s_file != nullptr) std::fclose(s_file);
    s_file = std::fopen(s_path.c_str(), "w+b");
    if (s_file == nullptr) return false;
    uint8_t header[kHeader] = {};
    std::memcpy(header, kMagic, 4);
    header[4] = kVersion;
    PutU32(header + 8, static_cast<uint32_t>(Entries()));
    PutU32(header + 12, static_cast<uint32_t>(FrameBytes()));
    PutU64(header + 16, FileKey());
    std::vector<uint8_t> table(static_cast<size_t>(Entries()) * 8, 0);
    bool ok = std::fwrite(header, 1, kHeader, s_file) == kHeader &&
              std::fwrite(table.data(), 1, table.size(), s_file) == table.size() && std::fflush(s_file) == 0;
    if (ok) fsync(fileno(s_file));
    s_offset.assign(Entries(), 0);
    s_crc.assign(Entries(), 0);
    if (!ok) {
        std::fclose(s_file);
        s_file = nullptr;
    }
    return ok;
}

// Use the existing file when its header matches, else start again.
bool OpenFileLocked() {
    s_file = std::fopen(s_path.c_str(), "r+b");
    if (s_file != nullptr) {
        uint8_t header[kHeader];
        const bool header_ok = std::fread(header, 1, kHeader, s_file) == kHeader &&
                               std::memcmp(header, kMagic, 4) == 0 && header[4] == kVersion &&
                               GetU32(header + 8) == static_cast<uint32_t>(Entries()) &&
                               GetU32(header + 12) == static_cast<uint32_t>(FrameBytes()) &&
                               GetU64(header + 16) == FileKey();
        if (header_ok) {
            std::vector<uint8_t> table(static_cast<size_t>(Entries()) * 8);
            if (std::fread(table.data(), 1, table.size(), s_file) == table.size()) {
                s_offset.resize(Entries());
                s_crc.resize(Entries());
                int stored = 0;
                for (int i = 0; i < Entries(); ++i) {
                    s_offset[i] = GetU32(table.data() + i * 8);
                    s_crc[i] = GetU32(table.data() + i * 8 + 4);
                    stored += s_offset[i] > kNotSplit ? 1 : 0;
                }
                ESP_LOGI(TAG, "%s: %d/%d pages stored", s_path.c_str(), stored, s_page_count);
                return true;
            }
        }
        std::fclose(s_file);
        s_file = nullptr;
        ESP_LOGI(TAG, "%s: settings or book changed; starting again", s_path.c_str());
    }
    return CreateLocked();
}

// Book files by name (hash) in recent.txt order, most recent first.
std::vector<std::string> ReadRecent() {
    std::vector<std::string> names;
    FILE* f = std::fopen(kRecent, "r");
    if (f == nullptr) return names;
    char line[40];
    while (std::fgets(line, sizeof(line), f) != nullptr) {
        std::string name(line);
        while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) name.pop_back();
        if (!name.empty()) names.push_back(name);
    }
    std::fclose(f);
    return names;
}

void WriteRecent(const std::vector<std::string>& names) {
    FILE* f = std::fopen(kRecent, "w");
    if (f == nullptr) return;
    for (const std::string& n : names) std::fprintf(f, "%s\n", n.c_str());
    std::fclose(f);
}

// Move `current` to the front of recent.txt and delete the files of the
// books read longest ago while the total is over the limit.
void MakeRoom(const std::string& current) {
    std::vector<std::string> recent = ReadRecent();
    recent.erase(std::remove(recent.begin(), recent.end(), current), recent.end());
    recent.insert(recent.begin(), current);

    // Every .pgs file: those missing from the list count as the oldest.
    std::vector<std::pair<std::string, int64_t>> files;
    int64_t total = 0;
    if (DIR* d = opendir(kDir)) {
        while (dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (name.size() != 20 || name.compare(16, 4, ".pgs") != 0) continue;
            struct stat st;
            const std::string path = std::string(kDir) + "/" + name;
            if (stat(path.c_str(), &st) != 0) continue;
            files.emplace_back(name.substr(0, 16), st.st_size);
            total += st.st_size;
        }
        closedir(d);
    }
    auto rank = [&recent](const std::string& n) {
        const auto it = std::find(recent.begin(), recent.end(), n);
        return it == recent.end() ? static_cast<long>(recent.size()) + 1 : static_cast<long>(it - recent.begin());
    };
    std::sort(files.begin(), files.end(), [&rank](const auto& a, const auto& b) { return rank(a.first) > rank(b.first); });
    for (const auto& [name, size] : files) {
        if (s_limit_bytes == 0 || total <= s_limit_bytes) break;
        if (name == current) continue;
        const std::string path = std::string(kDir) + "/" + name + ".pgs";
        if (std::remove(path.c_str()) == 0) {
            total -= size;
            recent.erase(std::remove(recent.begin(), recent.end(), name), recent.end());
            ESP_LOGI(TAG, "over %lld MB: removed %s (%lld MB)", static_cast<long long>(s_limit_bytes >> 20),
                     path.c_str(), static_cast<long long>(size >> 20));
        }
    }
    WriteRecent(recent);
}

} // namespace

void SetEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(s_mutex);
    s_enabled = enabled;
}

void SetLimitBytes(int64_t bytes) {
    std::lock_guard<std::mutex> lock(s_mutex);
    s_limit_bytes = bytes < 0 ? 0 : bytes;
}

bool Enabled() {
    std::lock_guard<std::mutex> lock(s_mutex);
    return s_enabled;
}

uint64_t KeyFor(const ViewSettings& s) {
    uint64_t h = kFnvBasis;
    // tone.contrast and tone.white are always "none" since the 2026-11-23
    // cleanup (docs/page-pipeline-ja.md): not in the key.
    const uint32_t fields[] = {kPipelineVersion,
                               s.tone.autoTone,
                               s.tone.darken,
                               static_cast<uint32_t>(s.tone.dither),
                               static_cast<uint32_t>(s.resample),
                               s.upscale ? 1u : 0u,
                               s.trim ? 1u : 0u,
                               static_cast<uint32_t>(s.sharpen),
                               s.gray8 ? 1u : 0u,
                               s.ppa ? 1u : 0u,
                               s.hw_jpeg ? 1u : 0u,
                               static_cast<uint32_t>(s.position)};
    h = Fnv(h, fields, sizeof(fields));
    // 見開きの分割 only when on: the keys (and stored files) of books read
    // without it stay as they were.
    if (s.split != 0) {
        const uint32_t split = s.split;
        h = Fnv(h, &split, sizeof(split));
    }
    return h;
}

void Open(const char* book_path, int page_count, const ViewSettings& settings) {
    std::lock_guard<std::mutex> lock(s_mutex);
    CloseLocked();
    if (!s_enabled || page_count <= 0 || !EnsureDir()) return;
    const int64_t t0 = NowMs();
    const uint64_t path_hash = Fnv(kFnvBasis, book_path, std::strlen(book_path));
    struct stat st;
    uint64_t identity[2] = {0, 0};
    if (stat(book_path, &st) == 0) {
        identity[0] = static_cast<uint64_t>(st.st_size);
        identity[1] = static_cast<uint64_t>(st.st_mtime);
    }
    s_book_key = Fnv(path_hash, identity, sizeof(identity));
    s_settings_key = KeyFor(settings);
    s_page_count = page_count;
    s_halves = SplitsSpreads(settings.split) ? 2 : 1;
    const std::string name = HashName(path_hash);
    s_path = std::string(kDir) + "/" + name + ".pgs";
    MakeRoom(name);
    if (!OpenFileLocked()) {
        ESP_LOGW(TAG, "cannot use %s", s_path.c_str());
        CloseLocked();
        return;
    }
    ESP_LOGI(TAG, "open (%lld ms)", static_cast<long long>(NowMs() - t0));
}

void Close() {
    std::lock_guard<std::mutex> lock(s_mutex);
    CloseLocked();
}

void SetSettings(const ViewSettings& settings) {
    std::lock_guard<std::mutex> lock(s_mutex);
    const uint64_t key = KeyFor(settings);
    if (key == s_settings_key) return;
    s_settings_key = key;
    if (s_file == nullptr) return;
    s_halves = SplitsSpreads(settings.split) ? 2 : 1; // the table's shape follows the setting
    s_failed = false;
    if (!CreateLocked()) ESP_LOGW(TAG, "cannot start %s again", s_path.c_str());
    ESP_LOGI(TAG, "settings changed: stored pages dropped");
}

namespace {

// The table entry of a page's screen; -1 when there is none.
int EntryIndex(int page, int half) {
    if (page < 0 || page >= s_page_count || half < 0 || half >= s_halves) return -1;
    return page * s_halves + half;
}

// Write a table entry and sync (the frame it points at is already written).
bool WriteEntryLocked(int index, uint32_t offset, uint32_t crc) {
    uint8_t entry[8];
    PutU32(entry, offset);
    PutU32(entry + 4, crc);
    const bool ok = std::fseek(s_file, static_cast<long>(kHeader + static_cast<size_t>(index) * 8), SEEK_SET) == 0 &&
                    std::fwrite(entry, 1, sizeof(entry), s_file) == sizeof(entry) && std::fflush(s_file) == 0;
    if (ok) fsync(fileno(s_file));
    return ok;
}

} // namespace

bool Load(int page, uint64_t key, uint8_t* frame, int* ms, int half) {
    std::lock_guard<std::mutex> lock(s_mutex);
    const int i = EntryIndex(page, half);
    if (s_file == nullptr || key != s_settings_key || i < 0 || s_offset[i] <= kNotSplit) return false;
    const int64_t t0 = NowMs();
    const size_t bytes = FrameBytes();
    bool ok = std::fseek(s_file, static_cast<long>(s_offset[i]), SEEK_SET) == 0 &&
              std::fread(frame, 1, bytes, s_file) == bytes;
    if (ok && esp_rom_crc32_le(0, frame, bytes) != s_crc[i]) {
        ESP_LOGW(TAG, "page %d damaged; making it again", page + 1);
        ok = false;
    }
    if (!ok) s_offset[i] = 0; // made and stored again (appended)
    if (ms != nullptr) *ms = static_cast<int>(NowMs() - t0);
    return ok;
}

bool Save(int page, uint64_t key, const uint8_t* frame, int* ms, int half) {
    std::lock_guard<std::mutex> lock(s_mutex);
    const int i = EntryIndex(page, half);
    if (s_file == nullptr || s_failed || key != s_settings_key || i < 0 || s_offset[i] != 0) return false;
    const int64_t t0 = NowMs();
    const size_t bytes = FrameBytes();
    bool ok = std::fseek(s_file, 0, SEEK_END) == 0;
    const long offset = ok ? std::ftell(s_file) : -1;
    ok = ok && offset > 0 && std::fwrite(frame, 1, bytes, s_file) == bytes && std::fflush(s_file) == 0;
    const uint32_t crc = esp_rom_crc32_le(0, frame, bytes);
    ok = ok && WriteEntryLocked(i, static_cast<uint32_t>(offset), crc);
    if (!ok) {
        s_failed = true;
        ESP_LOGW(TAG, "cannot store page %d (card full?); not storing more for this book", page + 1);
        return false;
    }
    s_offset[i] = static_cast<uint32_t>(offset);
    s_crc[i] = crc;
    if (ms != nullptr) *ms = static_cast<int>(NowMs() - t0);
    return true;
}

bool MarkSingle(int page, uint64_t key) {
    std::lock_guard<std::mutex> lock(s_mutex);
    const int i = EntryIndex(page, 1);
    if (s_file == nullptr || s_failed || key != s_settings_key || i < 0 || s_offset[i] != 0) return false;
    if (!WriteEntryLocked(i, kNotSplit, 0)) {
        s_failed = true;
        return false;
    }
    s_offset[i] = kNotSplit;
    s_crc[i] = 0;
    return true;
}

int Halves(int page, uint64_t key) {
    std::lock_guard<std::mutex> lock(s_mutex);
    const int i = EntryIndex(page, 1);
    if (s_file == nullptr || key != s_settings_key || i < 0) return 0;
    if (s_offset[i] == kNotSplit) return 1;
    return s_offset[i] != 0 ? 2 : 0;
}

int DeleteAll() {
    std::lock_guard<std::mutex> lock(s_mutex);
    CloseLocked();
    int removed = 0;
    if (DIR* d = opendir(kDir)) {
        std::vector<std::string> names;
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] != '.') names.push_back(e->d_name);
        }
        closedir(d);
        for (const std::string& n : names) {
            if (std::remove((std::string(kDir) + "/" + n).c_str()) == 0) ++removed;
        }
    }
    ESP_LOGI(TAG, "deleted %d files", removed);
    return removed;
}

} // namespace page_store
} // namespace viewer
