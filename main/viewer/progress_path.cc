/**
 * @file progress_path.cc
 * @brief The reading places' file names and the clean-up of the flat ones.
 */

#include "progress_path.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>

namespace viewer {
namespace progress_path {

namespace {

constexpr const char* kMarkName = "split16";

std::string MarkPath(const char* dir) {
    return std::string(dir) + "/" + kMarkName;
}

} // namespace

uint64_t PathHash(const char* path) {
    uint64_t h = 1469598103934665603ULL;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(path); *p; ++p) {
        h ^= *p;
        h *= 1099511628211ULL;
    }
    return h;
}

void PathFor(const char* dir, const char* book_path, char* out, size_t size) {
    const uint64_t h = PathHash(book_path);
    std::snprintf(out, size, "%s/%x/%016llx.bin", dir, static_cast<unsigned>(h >> 60),
                  static_cast<unsigned long long>(h));
}

void FolderFor(const char* dir, const char* book_path, char* out, size_t size) {
    std::snprintf(out, size, "%s/%x", dir, static_cast<unsigned>(PathHash(book_path) >> 60));
}

bool IsFlatName(const char* name) {
    for (int i = 0; i < 16; ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(name[i]))) return false;
    }
    return std::strcmp(name + 16, ".bin") == 0 || std::strcmp(name + 16, ".bin.tmp") == 0;
}

bool FlatPruned(const char* dir) {
    struct stat st;
    return stat(MarkPath(dir).c_str(), &st) == 0;
}

bool PruneFlat(const char* dir, const volatile bool* cancel, int* removed, int* failed) {
    int gone = 0;
    int left = 0;
    std::vector<std::string> names;
    if (DIR* d = opendir(dir)) {
        while (dirent* e = readdir(d)) {
            if (IsFlatName(e->d_name)) names.push_back(e->d_name);
        }
        closedir(d);
    }
    bool stopped = false;
    for (const std::string& name : names) {
        if (cancel != nullptr && *cancel) {
            stopped = true;
            break;
        }
        if (std::remove((std::string(dir) + "/" + name).c_str()) == 0) {
            ++gone;
        } else {
            ++left;
        }
    }
    if (removed != nullptr) *removed = gone;
    if (failed != nullptr) *failed = left;
    if (stopped || left > 0) return false;
    // None left: the mark (the folder made when there was none yet).
    struct stat st;
    if (stat(dir, &st) != 0) mkdir(dir, 0775);
    if (FILE* f = std::fopen(MarkPath(dir).c_str(), "wb")) {
        std::fputs("places in <0-f>/\n", f);
        std::fclose(f);
    }
    return true;
}

} // namespace progress_path
} // namespace viewer
