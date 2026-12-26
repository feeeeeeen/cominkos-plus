/**
 * @file thumb_worker.cc
 * @brief The thumbnail task.
 */

#include "thumb_worker.h"

#include "thumbs.h"

#include "comic_reader.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <iterator>
#include <set>

#include <esp_log.h>
#include <esp_timer.h>
#include <sys/stat.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace shelf {
namespace thumb_worker {

namespace {

constexpr const char* TAG = "thumb_worker";
// Same needs as the page cache worker: miniz and the decoders.
constexpr uint32_t kStack = 24 * 1024;
// Below the page cache worker (3): reading always comes first.
constexpr UBaseType_t kPriority = 2;
constexpr BaseType_t kCore = 1;
// Wait after a new list before starting (ComInkOS waits 1.5 s).
constexpr int64_t kStartDelayUs = 800 * 1000;
// Wait before a clean-up that failed (no card, no bookshelf folder) is tried again.
constexpr int64_t kPruneRetryUs = 5000 * 1000;

std::mutex s_mutex;                // Guards everything below but the atomics
std::vector<std::string> s_wanted;
std::set<std::string> s_failed;
// The home screen's large covers: the ones the screen wants
// (with its list, after its thumbnails), and the ones asked for when a book
// was opened (kept through Pause(): made once the reading is over and the
// task runs again).
std::vector<std::string> s_covers_wanted;
std::set<std::string> s_covers_pending;
std::set<std::string> s_covers_failed;
bool s_current_cover = false;      // the book being made is a large cover
std::atomic<int> s_covers_made{0};
bool s_cover_prune = false;        // large covers to clean up, keeping these books'
std::vector<std::string> s_cover_keep;
std::string s_current;             // Book being made ("" when idle)
int64_t s_not_before = 0;
volatile bool s_cancel = false;
std::atomic<int> s_made{0};
TaskHandle_t s_task = nullptr;
bool s_prune = false;              // stale thumbnails to clean up (guarded by s_mutex)
std::string s_prune_root;
// Set by Pause(): nothing starts (the clean-up included) until the next
// SetWanted() / RequestPrune().
bool s_paused = false;
constexpr const char* kPruneMark = "(prune)";
// EPUBs (stage E4): read for the index first; the ones that could not be read.
std::atomic<EpubReader> s_epub_reader{nullptr};
std::set<std::string> s_index_failed;
std::atomic<int> s_indexed{0};
bool s_current_index = false;      // the book being read is an index job
std::string s_prune_epub_root;

// An EPUB's state for the worker (caller holds s_mutex): `need_index` when
// the index has no line for it as it is now; `cover` whether it has a
// cover picture (when known). False: the file is not there.
bool EpubState(const std::string& book, bool* need_index, bool* cover) {
    struct stat st;
    if (stat(book.c_str(), &st) != 0) return false;
    epub_index::Info info;
    *need_index = !epub_index::Find(book, static_cast<int64_t>(st.st_size), static_cast<int64_t>(st.st_mtime), &info);
    *cover = !*need_index && info.cover;
    return true;
}

// Whether `book` wants an index job (an EPUB not in the index), or has no
// picture to make (an EPUB without a cover, or not readable).
enum class EpubNeed { None, Index, NoPicture };
EpubNeed EpubNeedLocked(const std::string& book) {
    if (!IsEpubBook(book)) return EpubNeed::None;
    bool need_index = false, cover = false;
    if (!EpubState(book, &need_index, &cover)) return EpubNeed::NoPicture;
    if (need_index) {
        return s_index_failed.count(book) != 0 || s_epub_reader.load() == nullptr ? EpubNeed::NoPicture
                                                                                   : EpubNeed::Index;
    }
    return cover ? EpubNeed::None : EpubNeed::NoPicture;
}

// Next book to make, or "" (caller holds s_mutex): the wanted thumbnails
// first, then the wanted large covers, then the ones asked for.
std::string PickLocked(bool* cover, bool* index) {
    *cover = false;
    *index = false;
    for (const std::string& book : s_wanted) {
        if (s_failed.count(book) != 0 || HasThumb(book)) continue;
        const EpubNeed need = EpubNeedLocked(book);
        if (need == EpubNeed::NoPicture) continue;
        *index = need == EpubNeed::Index;
        return book;
    }
    *cover = true;
    for (const std::string& book : s_covers_wanted) {
        if (s_covers_failed.count(book) != 0 || HasCover(book)) continue;
        const EpubNeed need = EpubNeedLocked(book);
        if (need == EpubNeed::NoPicture) continue;
        *index = need == EpubNeed::Index;
        if (*index) *cover = false;
        return book;
    }
    for (auto it = s_covers_pending.begin(); it != s_covers_pending.end();) {
        const std::string book = *it;
        const EpubNeed need = EpubNeedLocked(book);
        if (s_covers_failed.count(book) != 0 || HasCover(book) || need == EpubNeed::NoPicture) {
            it = s_covers_pending.erase(it);
            continue;
        }
        *index = need == EpubNeed::Index;
        if (*index) *cover = false;
        return book;
    }
    *cover = false;
    return {};
}

void Task(void*) {
    for (;;) {
        std::string book;
        bool cover = false;
        bool index = false;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (!s_paused && esp_timer_get_time() >= s_not_before) {
                book = PickLocked(&cover, &index);
                if (book.empty()) {
                    s_wanted.clear(); // all done
                    s_covers_wanted.clear();
                }
                s_current = book;
                s_current_cover = cover;
                s_current_index = index;
                s_cancel = false;
            }
        }
        if (!book.empty() && index) {
            // An EPUB's information for the index (the book opened: tens of ms).
            const int64_t t0 = esp_timer_get_time();
            epub_index::Info info;
            const EpubReader reader = s_epub_reader.load();
            const bool ok = reader != nullptr && reader(book, &info);
            if (ok) epub_index::Put(info);
            {
                std::lock_guard<std::mutex> lock(s_mutex);
                if (ok) {
                    s_indexed.fetch_add(1);
                } else {
                    s_index_failed.insert(book);
                }
                s_current.clear();
                s_current_index = false;
            }
            ESP_LOGI(TAG, "EPUB %s %s (%s, %lld ms)", ok ? "read for the index:" : "not readable:", book.c_str(),
                     ok ? (info.cover ? "a cover" : "no cover") : "-",
                     static_cast<long long>((esp_timer_get_time() - t0) / 1000));
            continue;
        }
        if (book.empty()) {
            // Idle: clean up stale thumbnails when asked (marked busy as
            // "prune" so Pause() cancels and waits for it).
            bool prune = false;
            std::string root;
            std::string epub_root;
            {
                std::lock_guard<std::mutex> lock(s_mutex);
                if (s_prune && !s_paused && s_wanted.empty() && esp_timer_get_time() >= s_not_before) {
                    s_current = kPruneMark;
                    s_cancel = false;
                    root = s_prune_root;
                    epub_root = s_prune_epub_root;
                    prune = true;
                }
            }
            bool cover_prune = false;
            std::vector<std::string> keep;
            if (!prune) {
                std::lock_guard<std::mutex> lock(s_mutex);
                if (s_cover_prune && !s_paused && s_wanted.empty() && esp_timer_get_time() >= s_not_before) {
                    s_current = kPruneMark;
                    s_cancel = false;
                    keep = s_cover_keep;
                    cover_prune = true;
                    s_cover_prune = false;
                }
            }
            if (cover_prune) {
                PruneCovers(keep, &s_cancel);
                std::lock_guard<std::mutex> lock(s_mutex);
                s_current.clear();
                continue;
            }
            if (prune) {
                // The reading places of before the 16 folders: once (a mark then).
                viewer::ReaderPruneOldPlaces(&s_cancel);
                int removed = s_cancel ? -1 : PruneThumbs(root, &s_cancel);
                // The EPUB thumbnails too (a missing EPUB folder is not a failure).
                if (removed >= 0 && !epub_root.empty() && !s_cancel) PruneEpubThumbs(epub_root, &s_cancel);
                if (s_cancel) removed = -1;
                std::lock_guard<std::mutex> lock(s_mutex);
                if (removed >= 0) {
                    s_prune = false;
                } else if (!s_cancel) {
                    // The folder cannot be read (no card, no bookshelf folder):
                    // again later, not at once. A cancelled one waits for
                    // whoever cancelled it (a new list's delay, or Pause()).
                    const int64_t retry = esp_timer_get_time() + kPruneRetryUs;
                    if (retry > s_not_before) s_not_before = retry;
                }
                s_current.clear();
                continue;
            }
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
            continue;
        }
        const bool ok = cover ? MakeCover(book, &s_cancel) : MakeThumb(book, &s_cancel);
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (ok) {
                (cover ? s_covers_made : s_made).fetch_add(1);
                if (cover) s_covers_pending.erase(book);
            } else if (!s_cancel) {
                (cover ? s_covers_failed : s_failed).insert(book);
                if (cover) s_covers_pending.erase(book);
                ESP_LOGW(TAG, "no %s for %s", cover ? "large cover" : "thumbnail", book.c_str());
            }
            s_current.clear();
            s_current_cover = false;
        }
    }
}

} // namespace

void Start() {
    if (s_task != nullptr) return;
    if (xTaskCreatePinnedToCore(Task, "thumb_worker", kStack, nullptr, kPriority, &s_task, kCore) != pdPASS) {
        ESP_LOGE(TAG, "task not started");
        s_task = nullptr;
    }
}

void SetWanted(const std::vector<std::string>& books, const std::vector<std::string>& covers) {
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_wanted = books;
        s_covers_wanted = covers;
        s_paused = false;
        s_not_before = esp_timer_get_time() + kStartDelayUs;
        const std::vector<std::string>& list = s_current_cover ? covers : books;
        const bool pending = s_current_cover && s_covers_pending.count(s_current) != 0;
        if (!s_current.empty() && !pending && std::find(list.begin(), list.end(), s_current) == list.end()) {
            s_cancel = true;
        }
    }
    if (s_task != nullptr) xTaskNotifyGive(s_task);
}

void Pause() {
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_wanted.clear();
        s_covers_wanted.clear(); // (the pending ones stay)
        s_paused = true; // nothing starts again, the clean-up included
        if (!s_current.empty()) s_cancel = true;
    }
    // A cancelled decode stops within a row or so; extracting a page from the
    // archive cannot be cancelled but takes well under a second. A cancelled
    // clean-up stops at the next file and, paused, does not start again.
    const int64_t deadline = esp_timer_get_time() + 3000 * 1000;
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (s_current.empty()) return;
        }
        if (esp_timer_get_time() >= deadline) {
            ESP_LOGW(TAG, "still making a thumbnail; continuing");
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

int TakeMade() {
    return s_made.exchange(0);
}

int TakeCoversMade() {
    return s_covers_made.exchange(0);
}

void RequestCover(const std::string& book) {
    std::lock_guard<std::mutex> lock(s_mutex);
    s_covers_pending.insert(book);
}

void RequestCoverPrune(const std::vector<std::string>& keep) {
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_cover_prune = true;
        s_cover_keep = keep;
        for (auto it = s_covers_pending.begin(); it != s_covers_pending.end();) {
            it = std::find(keep.begin(), keep.end(), *it) == keep.end() ? s_covers_pending.erase(it) : std::next(it);
        }
    }
    if (s_task != nullptr) xTaskNotifyGive(s_task);
}

bool Busy() {
    std::lock_guard<std::mutex> lock(s_mutex);
    return !s_current.empty() || !s_wanted.empty();
}

bool Failed(const std::string& book) {
    std::lock_guard<std::mutex> lock(s_mutex);
    return s_failed.count(book) != 0;
}

void Forget() {
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_failed.clear();
        s_covers_failed.clear();
        s_index_failed.clear();
    }
    ForgetBookStamps(); // the books' sizes and times in the thumbnail names
}

void SetEpubReader(EpubReader reader) {
    s_epub_reader = reader;
}

int TakeIndexed() {
    return s_indexed.exchange(0);
}

void RequestPrune(const std::string& root, const std::string& epub_root) {
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_prune = true;
        s_prune_root = root;
        s_prune_epub_root = epub_root;
        s_paused = false;
        // After the screen's own work (the same delay as a new list).
        s_not_before = esp_timer_get_time() + kStartDelayUs;
    }
    if (s_task != nullptr) xTaskNotifyGive(s_task);
}

} // namespace thumb_worker
} // namespace shelf
