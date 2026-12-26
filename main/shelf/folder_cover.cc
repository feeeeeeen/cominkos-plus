/**
 * @file folder_cover.cc
 * @brief READER_DATA_DIR/folder_covers.txt: books chosen as folder covers.
 */

#include "folder_cover.h"

#include "comic_reader.h" // READER_DATA_DIR, ReaderEnsureDataDir()

#include <algorithm>
#include <cstdio>
#include <utility>
#include <vector>

#include <esp_log.h>
#include <sys/stat.h>

namespace shelf::folder_cover {

namespace {

constexpr const char* kTag = "folder_cover";
constexpr const char* kPath = READER_DATA_DIR "/folder_covers.txt";
constexpr const char* kTempPath = READER_DATA_DIR "/folder_covers.tmp";
constexpr size_t kMaxLine = 2048;

struct Row {
    std::string folder;
    std::string name; // the book's file name in `folder`
};

std::vector<Row> s_rows; // the file's lines, oldest first
bool s_loaded = false;

// A text file written to its end: empty (no rows), or its last line ends with "\n".
bool WholeText(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    if (f == nullptr) return false;
    bool whole = std::fseek(f, 0, SEEK_END) == 0;
    const long size = whole ? std::ftell(f) : -1;
    whole = size == 0 || (size > 0 && std::fseek(f, size - 1, SEEK_SET) == 0 && std::fgetc(f) == '\n');
    std::fclose(f);
    return whole;
}

void EnsureLoaded() {
    if (s_loaded) return;
    s_loaded = true;
    s_rows.clear();
    std::FILE* f = std::fopen(kPath, "rb");
    // WriteRows() removes the file and then renames its temporary into place
    // (FAT does not rename over a file). Cut between the two, only the
    // temporary is left: taken when it is whole, and moved into place.
    if (f == nullptr && WholeText(kTempPath)) {
        const bool moved = std::rename(kTempPath, kPath) == 0;
        ESP_LOGW(kTag, "%s read (a save was cut short)%s", kTempPath, moved ? "; moved into place" : "");
        f = std::fopen(moved ? kPath : kTempPath, "rb");
    }
    if (f == nullptr) return;
    char line[kMaxLine];
    while (std::fgets(line, sizeof(line), f) != nullptr) {
        std::string text(line);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
        const size_t tab = text.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 >= text.size()) continue;
        Row row{text.substr(0, tab), text.substr(tab + 1)};
        // One line a folder: a later line wins.
        s_rows.erase(std::remove_if(s_rows.begin(), s_rows.end(), [&](const Row& r) { return r.folder == row.folder; }),
                     s_rows.end());
        s_rows.push_back(std::move(row));
    }
    std::fclose(f);
}

bool Exists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

// Drop the lines whose book is gone and the oldest ones over kMaxRows, then
// write the file (beside it, then put in place).
bool WriteRows() {
    s_rows.erase(std::remove_if(s_rows.begin(), s_rows.end(),
                                [](const Row& r) { return !Exists(r.folder + "/" + r.name); }),
                 s_rows.end());
    if (s_rows.size() > static_cast<size_t>(kMaxRows)) s_rows.erase(s_rows.begin(), s_rows.end() - kMaxRows);
    if (!viewer::ReaderEnsureDataDir()) return false;
    std::FILE* f = std::fopen(kTempPath, "wb");
    if (f == nullptr) {
        ESP_LOGW(kTag, "cannot write %s", kTempPath);
        return false;
    }
    bool written = true;
    for (const Row& r : s_rows) written = written && std::fprintf(f, "%s\t%s\n", r.folder.c_str(), r.name.c_str()) > 0;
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

bool Writable(const std::string& s) {
    return !s.empty() && s.find_first_of("\t\r\n") == std::string::npos && s.size() < kMaxLine / 2;
}

} // namespace

std::string FolderOf(const std::string& book) {
    const size_t slash = book.find_last_of('/');
    return slash == std::string::npos ? "" : book.substr(0, slash);
}

std::string Get(const std::string& folder) {
    EnsureLoaded();
    for (const Row& r : s_rows) {
        if (r.folder == folder) return r.folder + "/" + r.name;
    }
    return "";
}

bool Set(const std::string& book) {
    const std::string folder = FolderOf(book);
    const std::string name = book.substr(folder.size() + 1 <= book.size() ? folder.size() + 1 : book.size());
    if (!Writable(folder) || !Writable(name)) return false;
    EnsureLoaded();
    s_rows.erase(std::remove_if(s_rows.begin(), s_rows.end(), [&](const Row& r) { return r.folder == folder; }),
                 s_rows.end());
    s_rows.push_back({folder, name}); // newest last
    if (!WriteRows()) return false;
    ESP_LOGI(kTag, "cover of %s: %s", folder.c_str(), name.c_str());
    return true;
}

bool Clear(const std::string& folder) {
    EnsureLoaded();
    s_rows.erase(std::remove_if(s_rows.begin(), s_rows.end(), [&](const Row& r) { return r.folder == folder; }),
                 s_rows.end());
    if (!WriteRows()) return false;
    ESP_LOGI(kTag, "cover of %s: automatic", folder.c_str());
    return true;
}

bool IsChosen(const std::string& book) {
    return !book.empty() && Get(FolderOf(book)) == book;
}

void Invalidate() {
    s_loaded = false;
}

} // namespace shelf::folder_cover
