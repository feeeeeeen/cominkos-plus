/**
 * @file cbz_book.cc
 * @brief CBZ reader (miniz over stdio on the FAT-mounted SD card).
 */

#include "cbz_book.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <new>

#include <esp_heap_caps.h>
#include <esp_log.h>

extern "C" {
// Full miniz copy under include/local/ (esp_rom ships a stripped miniz.h).
#include "local/miniz.h"
}

namespace viewer {

namespace {

constexpr const char* TAG = "cbz";

bool HasExtension(const char* name, size_t len, const char* ext) {
    const size_t ext_len = std::strlen(ext);
    if (len < ext_len) return false;
    for (size_t i = 0; i < ext_len; ++i) {
        if (std::tolower(static_cast<unsigned char>(name[len - ext_len + i])) != ext[i]) return false;
    }
    return true;
}

bool IsPageName(const char* name, size_t len) {
    return HasExtension(name, len, ".jpg") || HasExtension(name, len, ".jpeg") ||
           HasExtension(name, len, ".png") || HasExtension(name, len, ".webp");
}

// Ordinary file entry with a page image name. Many Japanese Windows zip tools
// set the DOS directory attribute on real files, so only a trailing '/'
// marks a directory (PaperS3BookReader).
bool IsPageEntry(const mz_zip_archive_file_stat& st) {
    if (st.m_uncomp_size == 0 || st.m_is_encrypted || !st.m_is_supported) return false;
    const char* path = st.m_filename;
    const size_t len = std::strlen(path);
    if (len == 0 || path[len - 1] == '/') return false;
    if (std::strstr(path, "__MACOSX/") != nullptr) return false;
    const char* slash = std::strrchr(path, '/');
    const char* name = slash ? slash + 1 : path;
    if (*name == '\0' || *name == '.') return false; // hidden files, macOS "._name"
    return IsPageName(name, std::strlen(name));
}

} // namespace

bool NaturalLess(const char* s1, const char* s2) {
    const auto is_digit = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; };
    while (*s1 && *s2) {
        if (is_digit(*s1) && is_digit(*s2)) {
            while (*s1 == '0') s1++;
            while (*s2 == '0') s2++;
            int len1 = 0;
            int len2 = 0;
            while (is_digit(s1[len1])) len1++;
            while (is_digit(s2[len2])) len2++;
            if (len1 != len2) return len1 < len2;
            for (int i = 0; i < len1; i++) {
                if (s1[i] != s2[i]) return s1[i] < s2[i];
            }
            s1 += len1;
            s2 += len2;
        } else {
            const int c1 = std::tolower(static_cast<unsigned char>(*s1));
            const int c2 = std::tolower(static_cast<unsigned char>(*s2));
            if (c1 != c2) return c1 < c2;
            s1++;
            s2++;
        }
    }
    return *s1 == '\0' && *s2 != '\0';
}

CbzBook::~CbzBook() {
    Close();
}

bool CbzBook::Open(const char* path) {
    Close();
    auto* zip = static_cast<mz_zip_archive*>(std::calloc(1, sizeof(mz_zip_archive)));
    if (zip == nullptr) {
        ESP_LOGE(TAG, "OOM: zip archive");
        return false;
    }
    if (!mz_zip_reader_init_file(zip, path, 0)) {
        ESP_LOGE(TAG, "cannot open %s (%s)", path, mz_zip_get_error_string(mz_zip_get_last_error(zip)));
        std::free(zip);
        return false;
    }

    const int entries = static_cast<int>(mz_zip_reader_get_num_files(zip));
    int* pages = static_cast<int*>(std::malloc(sizeof(int) * (entries > 0 ? entries : 1)));
    // Entry paths, kept while sorting (an index pair would need two stat calls
    // per comparison).
    char** names = static_cast<char**>(std::calloc(entries > 0 ? entries : 1, sizeof(char*)));
    if (pages == nullptr || names == nullptr) {
        ESP_LOGE(TAG, "OOM: page list (%d entries)", entries);
        std::free(pages);
        std::free(names);
        mz_zip_reader_end(zip);
        std::free(zip);
        return false;
    }
    int count = 0;
    bool oom = false;
    for (int i = 0; i < entries && !oom; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(zip, i, &st) || !IsPageEntry(st)) continue;
        names[i] = strdup(st.m_filename);
        if (names[i] == nullptr) {
            oom = true;
            break;
        }
        pages[count++] = i;
    }
    if (!oom) {
        std::sort(pages, pages + count, [names](int a, int b) { return NaturalLess(names[a], names[b]); });
    }
    for (int i = 0; i < entries; ++i) std::free(names[i]);
    std::free(names);

    if (oom || count == 0) {
        if (oom) {
            ESP_LOGE(TAG, "OOM: page names in %s", path);
        } else {
            ESP_LOGE(TAG, "no JPEG / PNG / WebP pages in %s (%d entries)", path, entries);
        }
        std::free(pages);
        mz_zip_reader_end(zip);
        std::free(zip);
        return false;
    }

    zip_ = zip;
    page_entries_ = pages;
    page_count_ = count;
    ESP_LOGI(TAG, "opened %s: %d pages (%d entries)", path, count, entries);
    return true;
}

void CbzBook::Close() {
    if (zip_ != nullptr) {
        mz_zip_reader_end(static_cast<mz_zip_archive*>(zip_));
        std::free(zip_);
        zip_ = nullptr;
    }
    std::free(page_entries_);
    page_entries_ = nullptr;
    page_count_ = 0;
}

bool CbzBook::Extract(int index, uint8_t** out_data, size_t* out_size, char* name, size_t name_size) {
    if (zip_ == nullptr || index < 0 || index >= page_count_) return false;
    auto* zip = static_cast<mz_zip_archive*>(zip_);
    const int entry = page_entries_[index];
    // Into a buffer that starts on a cache line (with slack after it), so
    // the hardware JPEG decoder can read it in place (its 2D-DMA wants 16
    // bytes; hw_image.cc copied the page otherwise). Freed with free().
    mz_zip_archive_file_stat info;
    if (!mz_zip_reader_file_stat(zip, entry, &info) || info.m_uncomp_size > 256u * 1024 * 1024) {
        ESP_LOGE(TAG, "page %d: no entry info", index);
        return false;
    }
    const size_t size = static_cast<size_t>(info.m_uncomp_size);
    last_deflated_ = info.m_method != 0;
#ifdef ESP_PLATFORM
    void* data = heap_caps_aligned_alloc(64, (size + 63) / 64 * 64 + 64, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    void* data = std::malloc(size + 64);
#endif
    if (data == nullptr || !mz_zip_reader_extract_to_mem(zip, entry, data, size, 0)) {
        ESP_LOGE(TAG, "extract page %d failed (%s)", index,
                 data == nullptr ? "no memory" : mz_zip_get_error_string(mz_zip_get_last_error(zip)));
        std::free(data);
        return false;
    }
    *out_data = static_cast<uint8_t*>(data);
    *out_size = size;
    if (name != nullptr && name_size > 0) {
        mz_zip_archive_file_stat st;
        if (mz_zip_reader_file_stat(zip, entry, &st)) {
            std::strncpy(name, st.m_filename, name_size - 1);
            name[name_size - 1] = '\0';
        } else {
            name[0] = '\0';
        }
    }
    return true;
}

} // namespace viewer
