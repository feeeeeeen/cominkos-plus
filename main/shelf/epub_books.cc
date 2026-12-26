/**
 * @file epub_books.cc
 * @brief See epub_books.h.
 */

#include "epub_books.h"

#include <cstdlib>
#include <cstring>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <sys/stat.h>

#include "book.h"
#include "canvas.h"
#include "comic_reader.h"
#include "epd_highlevel.h"
#include "epdiy.h"
#include "library.h"
#include "memory.h"
#include "page_view.h"
#include "text_cover.h"
#include "thumb_worker.h"
#include "thumbs.h"

namespace shelf::epub_books {

namespace {

constexpr const char* TAG = "epub_books";
constexpr const char* kIndexFile = READER_DATA_DIR "/epub_index.txt";

// A whole file of the book (epub::MemoryHooks::can_alloc): the largest free
// PSRAM block, with 1 MB left (the cover is copied once more after it).
bool PsCanAlloc(size_t n) {
    return heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) >= n + 1024 * 1024;
}

void* PsAlloc(size_t n) {
    void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p != nullptr ? p : std::malloc(n);
}

void* PsRealloc(void* p, size_t n) {
    void* q = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return q != nullptr ? q : std::realloc(p, n);
}

void PsFree(void* p) {
    heap_caps_free(p);
}

// The cover picture's bytes (thumbs.h EpubCoverSource).
bool CoverBytes(const std::string& book, uint8_t** data, size_t* size) {
    epub::Book b;
    if (!b.Open(book) || b.CoverImage().empty()) return false;
    std::string bytes;
    if (!b.ReadFile(b.CoverImage(), &bytes) || bytes.empty()) return false;
    uint8_t* copy = static_cast<uint8_t*>(heap_caps_malloc(bytes.size(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (copy == nullptr) return false;
    std::memcpy(copy, bytes.data(), bytes.size());
    *data = copy;
    *size = bytes.size();
    return true;
}

}  // namespace

const char* IndexFile() {
    return kIndexFile;
}

void Init() {
    epub::MemoryHooks hooks;
    hooks.alloc = PsAlloc;
    hooks.realloc = PsRealloc;
    hooks.free = PsFree;
    hooks.can_alloc = PsCanAlloc;
    epub::SetMemoryHooks(hooks);
    SetEpubCoverSource(CoverBytes);
    thumb_worker::SetEpubReader(ReadInfo);
}

bool ReadInfo(const std::string& book, epub_index::Info* info) {
    struct stat st;
    if (stat(book.c_str(), &st) != 0) return false;
    epub::Book b;
    if (!b.Open(book)) return false;
    info->path = book;
    info->size = static_cast<int64_t>(st.st_size);
    info->mtime = static_cast<int64_t>(st.st_mtime);
    info->title = epub_index::Clean(b.Title());
    info->author = epub_index::Clean(b.Author());
    info->cover = !b.CoverImage().empty() && b.HasFile(b.CoverImage());
    return true;
}

void TitleOf(const std::string& book, std::string* title, std::string* author) {
    title->clear();
    author->clear();
    struct stat st;
    epub_index::Info info;
    if (stat(book.c_str(), &st) == 0) {
        const int64_t size = static_cast<int64_t>(st.st_size), mtime = static_cast<int64_t>(st.st_mtime);
        if (!epub_index::Find(book, size, mtime, &info) && ReadInfo(book, &info)) epub_index::Put(info);
        if (epub_index::Find(book, size, mtime, &info)) {
            *title = info.title;
            *author = info.author;
        }
    }
    if (title->empty()) *title = BookTitle(book);
}

bool ComposeCover(const std::string& book, uint8_t* frame) {
    const int64_t t0 = esp_timer_get_time();
    uint8_t* data = nullptr;
    size_t size = 0;
    bool ok = false;
    if (CoverBytes(book, &data, &size)) {
        viewer::ViewStats vs;
        ok = viewer::RenderImage(data, size, viewer::ViewSettings(), frame, &vs);
        heap_caps_free(data);
    }
    const bool picture = ok;
    if (!ok) {
        std::string title, author;
        TitleOf(book, &title, &author);
        ui::Canvas canvas(frame, epd_width(), epd_height());
        ui::DrawTextCover(canvas, {0, 0, canvas.Width(), canvas.Height()}, title, author);
        ok = true;
    }
    ESP_LOGI(TAG, "EPUB cover for the screen: %s (%lld ms)", picture ? "its picture" : "the text cover",
             static_cast<long long>((esp_timer_get_time() - t0) / 1000));
    return ok;
}

}  // namespace shelf::epub_books
