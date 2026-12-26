/**
 * @file resume_book.cc
 * @brief READER_DATA_DIR/resume.txt: the book to open at the next start.
 */

#include "resume_book.h"

#include "comic_reader.h" // READER_DATA_DIR, ReaderEnsureDataDir()

#include <cstdio>

#include <esp_log.h>

namespace resume_book {

namespace {

constexpr const char* kTag = "resume_book";
constexpr const char* kPath = READER_DATA_DIR "/resume.txt";
constexpr const char* kTempPath = READER_DATA_DIR "/resume.tmp";
constexpr size_t kMaxPath = 1024;

// The file's line, or false when there is no file. `whole`: "" unless the
// line ends with its "\n" (a write cut off).
bool ReadLine(const char* path, bool whole, std::string* line) {
    std::FILE* f = std::fopen(path, "rb");
    if (f == nullptr) return false;
    char buf[kMaxPath + 2];
    const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    line->assign(buf, n);
    const size_t end = line->find_first_of("\r\n");
    if (end != std::string::npos) {
        line->erase(end);
    } else if (whole) {
        line->clear();
    }
    return true;
}

// Record() removes the file and then renames its temporary into place (FAT
// does not rename over a file). Cut between the two, only the temporary is
// left: its line counts when it is whole.
std::string Load() {
    std::string line;
    if (ReadLine(kPath, false, &line)) return line;
    if (ReadLine(kTempPath, true, &line) && !line.empty()) {
        ESP_LOGW(kTag, "%s read (a save was cut short)", kTempPath);
    }
    return line;
}

} // namespace

bool Record(const std::string& path) {
    if (path.empty() || path.size() > kMaxPath || path.find_first_of("\r\n") != std::string::npos) return false;
    if (!viewer::ReaderEnsureDataDir()) return false;
    // Written beside it, then put in place: a cut-off write leaves the old record.
    std::FILE* f = std::fopen(kTempPath, "wb");
    if (f == nullptr) {
        ESP_LOGW(kTag, "cannot write %s", kTempPath);
        return false;
    }
    const bool written = std::fwrite(path.data(), 1, path.size(), f) == path.size() && std::fputc('\n', f) != EOF;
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
    ESP_LOGI(kTag, "resume at the next start: %s", path.c_str());
    return true;
}

bool Clear() {
    std::remove(kTempPath);
    if (std::remove(kPath) == 0) {
        ESP_LOGI(kTag, "no book at the next start");
        return true;
    }
    // Nothing to remove is fine; a file that stays is not.
    std::FILE* f = std::fopen(kPath, "rb");
    if (f == nullptr) return true;
    std::fclose(f);
    ESP_LOGW(kTag, "cannot remove %s", kPath);
    return false;
}

std::string Take() {
    const std::string book = Load();
    // The file goes before the book is opened (an empty or broken one too).
    // So does a temporary a cut-off save left (read above when it was alone).
    std::FILE* t = std::fopen(kTempPath, "rb");
    if (t != nullptr) {
        std::fclose(t);
        if (std::remove(kTempPath) != 0) {
            ESP_LOGW(kTag, "cannot remove %s: not resuming", kTempPath);
            return "";
        }
    }
    std::FILE* f = std::fopen(kPath, "rb");
    if (f != nullptr) {
        std::fclose(f);
        if (std::remove(kPath) != 0) {
            // Not opened: the same book would come back at every start.
            ESP_LOGW(kTag, "cannot remove %s: not resuming", kPath);
            return "";
        }
    }
    if (!book.empty()) ESP_LOGI(kTag, "resuming %s", book.c_str());
    return book;
}

} // namespace resume_book
