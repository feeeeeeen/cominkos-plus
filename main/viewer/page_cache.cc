/**
 * @file page_cache.cc
 * @brief One worker task filling a window of prepared page frames.
 */

#include "dma_copy.h"
#include "page_cache.h"

#include "cbz_book.h"
#include "page_render.h"
#include "page_store.h"
#ifdef CIP_VERIFY
#include "epdiy.h"
#include "psram_gate.h"
#include "simd.h"
#endif

#include <cstdio>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

namespace viewer {
namespace page_cache {

namespace {

constexpr const char* TAG = "page_cache";

// The worker runs miniz (an ~11 KB inflater on the stack) and the
// decoders: same need as the main task's reader path (13.6 KB measured).
constexpr uint32_t kWorkerStack = 24 * 1024;
// Above the main loop (2) so read-ahead keeps up while the user waits;
// far below the EPDiy line feeder (configMAX_PRIORITIES - 1), so panel
// updates are not disturbed. Core 1: the main loop and panel updates run
// on core 0.
constexpr UBaseType_t kWorkerPriority = 3;
constexpr BaseType_t kWorkerCore = 1;

// Order in which the window around the current page is filled.
constexpr int kOrder[kSlots] = {0, 1, 2, -1, 3, 4, -2, -3, -4};

enum class State : uint8_t { Empty, Loading, Ready, Failed };

struct Slot {
    int page = -1;
    int half = 0;  // 1: the second screen of a split image (見開きの分割)
    State state = State::Empty;
    uint8_t* frame = nullptr;
    PageInfo info;
};

std::mutex s_mutex;   // Guards s_slots (state, page, info; frame contents when Ready)
Slot s_slots[kSlots];
CbzBook* s_book = nullptr;
int s_page_count = 0;
ViewSettings s_settings;          // Guarded by s_mutex; the worker copies it per page
unsigned s_generation = 0;        // Guarded by s_mutex; bumped when s_settings changes
std::atomic<int> s_current{0};
std::atomic<int> s_loading_page{-1};
volatile bool s_cancel = false;   // Read by PageImage while it works
std::atomic<bool> s_stop{false};
std::atomic<bool> s_focus_only{false}; // only the current page (page slider)
// The page whose pictures are kept (SetMemoPage()); -1 = none. The memo is
// the worker's: it follows s_memo_page at the top of its loop.
std::atomic<int> s_memo_page{-1};
RenderMemo s_memo;
int s_memo_owner = -1; // the page s_memo holds (worker only)
int s_memo_prepared = -1; // the page PrepareMemo() was tried for (once per opening; worker only)
std::atomic<bool> s_preparing{false}; // the worker is in PrepareMemo()
TaskHandle_t s_worker = nullptr;
// The worker's stack is in PSRAM (no 24 KB piece of internal RAM was left).
bool s_worker_psram = false;
SemaphoreHandle_t s_exited = nullptr;

bool InWindow(int page, int current) {
    return page >= current - kBehind && page <= current + kAhead;
}

Slot* FindSlot(int page, int half = 0) {
    for (Slot& slot : s_slots) {
        if (slot.state != State::Empty && slot.page == page && slot.half == half) return &slot;
    }
    return nullptr;
}

// Where a page comes in the filling order around `current` (its kOrder
// index); kSlots when it is outside the window.
int Rank(int page, int current) {
    for (int i = 0; i < kSlots; ++i) {
        if (current + kOrder[i] == page) return i;
    }
    return kSlots;
}

// A slot for a page of rank `rank`: a free one, else the one ranked last
// (outside the window first, the farthest of those), if it ranks after
// `rank`. Without split every page of the window has its slot, so an
// out-of-window or free one is always there (as before 2026-11-25); with
// split a near page may take a far one's place. Caller holds s_mutex.
Slot* PickVictim(int rank, int current, const Slot* except) {
    for (Slot& slot : s_slots) {
        if (slot.state == State::Empty && &slot != except) return &slot;
    }
    Slot* victim = nullptr;
    int victim_rank = rank;
    int victim_distance = -1;
    for (Slot& slot : s_slots) {
        if (slot.state == State::Loading || &slot == except) continue;
        const int r = Rank(slot.page, current);
        const int distance = std::abs(slot.page - current);
        if (r > victim_rank || (victim != nullptr && r == victim_rank && distance > victim_distance)) {
            victim = &slot;
            victim_rank = r;
            victim_distance = distance;
        }
    }
    return victim;
}

// Next page to prepare and the slot for it (and, with split, a second one
// for its other half); caller holds s_mutex.
Slot* PickWork(int current, int* page_out, Slot** second_out) {
    const bool two = SplitsSpreads(s_settings.split);
    // kOrder[0] is the current page; only it with the slider's focus, and
    // while its pictures are kept (the quality panel).
    const int offsets = s_focus_only.load() || s_memo_page.load() >= 0 ? 1 : kSlots;
    for (int i = 0; i < offsets; ++i) {
        const int page = current + kOrder[i];
        if (page < 0 || page >= s_page_count) continue;
        Slot* first = FindSlot(page, 0);
        Slot* second = two ? FindSlot(page, 1) : nullptr;
        // Made already; with split, a split image whose second half was
        // given to a nearer page is made again.
        const bool needed = first == nullptr ||
                            (two && first->state == State::Ready && first->info.split && second == nullptr);
        if (!needed) continue;
        Slot* a = first != nullptr ? first : PickVictim(i, current, nullptr);
        if (a == nullptr) return nullptr;
        Slot* b = nullptr;
        if (two) {
            b = second != nullptr ? second : PickVictim(i, current, a);
            if (b == nullptr) return nullptr;
        }
        *page_out = page;
        *second_out = b;
        return a;
    }
    return nullptr;
}

#ifdef CIP_VERIFY
// Check builds (-DCIP_VERIFY=1): every page is prepared a second time with
// the C versions of the SIMD kernels and the two frames are compared. A page
// came out striped once, with a resize that had taken seven times as long
//, and no bench reproduced it. When the frames differ, a third
// one (C again) tells the SIMD path from hardware that does not repeat (the
// JPEG decoder, the PPA); the log gets where they differ, and the page keeps
// the C frame. Read-ahead takes twice as long in these builds.
int s_verified = 0;
int s_verify_bad = 0;

// Where a render's time went: counters since boot, and the difference of two.
struct Counters {
    unsigned gate_us = 0;
    unsigned simd_us = 0;
    unsigned simd_calls = 0;
    unsigned helper_rows = 0;
    static Counters Now() {
        Counters c;
        c.gate_us = PsramGate_HeavyWaitUs();
        c.simd_us = g_simd_run_us;
        c.simd_calls = g_simd_run_calls;
        c.helper_rows = page_image::g_helperRows;
        return c;
    }
    Counters Since(const Counters& a) const {
        Counters c;
        c.gate_us = gate_us - a.gate_us;
        c.simd_us = simd_us - a.simd_us;
        c.simd_calls = simd_calls - a.simd_calls;
        c.helper_rows = helper_rows - a.helper_rows;
        return c;
    }
};
Counters s_render_begin;
Counters s_render_used;
page_image::ResizeDebug s_render_resize;

void LogRender(const char* what, int page, const ViewStats& st, const Counters& c, const page_image::ResizeDebug& r) {
    ESP_LOGW(TAG,
             "verify: page %d %s: resize %d ms | lanczos %dx%d -> %dx%d taps %d/%d passes %u + %u ms lines %s | "
             "src %p narrow %p result %p weights %p line %p | "
             "gate wait %u ms, simd_run %u calls %u ms, helper rows %u | heap internal %u KB largest %u KB",
             page + 1, what, st.resize_ms, r.srcWidth, r.srcHeight, r.dstWidth, r.dstHeight, r.tapsColumns, r.tapsRows,
             static_cast<unsigned>(r.passUs[0] / 1000), static_cast<unsigned>(r.passUs[1] / 1000),
             r.linesInternal ? "internal" : "PSRAM", r.src, r.narrow, r.result, r.weights, r.line, c.gate_us / 1000,
             c.simd_calls, c.simd_us / 1000, c.helper_rows,
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
}

struct FrameDiff {
    int bytes = 0;      // differing bytes (two pixels each)
    int rows = 0;       // native rows with a difference
    int first_row = -1;
    int last_row = -1;
    int longest_run = 0; // rows in a row with a difference
};

FrameDiff CompareFrames(const uint8_t* a, const uint8_t* b) {
    FrameDiff d;
    const int row_bytes = epd_width() / 2;
    const int rows = epd_height();
    int run = 0;
    for (int y = 0; y < rows; ++y) {
        int in_row = 0;
        const uint8_t* pa = a + static_cast<size_t>(y) * row_bytes;
        const uint8_t* pb = b + static_cast<size_t>(y) * row_bytes;
        for (int x = 0; x < row_bytes; ++x) in_row += pa[x] != pb[x];
        if (in_row != 0) {
            d.bytes += in_row;
            ++d.rows;
            if (d.first_row < 0) d.first_row = y;
            d.last_row = y;
            if (++run > d.longest_run) d.longest_run = run;
        } else {
            run = 0;
        }
    }
    return d;
}

void VerifyFrame(int page, const uint8_t* data, size_t bytes, const ViewSettings& settings, uint8_t* frame,
                 const ViewStats& stats) {
    const size_t frame_bytes = FrameBytes();
    uint8_t* check = static_cast<uint8_t*>(heap_caps_malloc(frame_bytes, MALLOC_CAP_SPIRAM));
    if (check == nullptr) return;
    ViewStats check_stats;
    const Counters check_begin = Counters::Now();
    g_simd_disable = 1;
    const bool ok = RenderImage(data, bytes, settings, check, &check_stats, &s_cancel);
    g_simd_disable = 0;
    const Counters check_used = Counters::Now().Since(check_begin);
    const page_image::ResizeDebug check_resize = page_image::g_resizeDebug;
    if (ok && !s_cancel) {
        ++s_verified;
        const FrameDiff d = CompareFrames(frame, check);
        const bool slow = stats.resize_ms > 2 * check_stats.resize_ms + 300 || stats.resize_ms > 1200 ||
                          check_stats.resize_ms > 2500;
        if (slow) {
            LogRender("with SIMD", page, stats, s_render_used, s_render_resize);
            LogRender("C versions", page, check_stats, check_used, check_resize);
        }
        if (d.bytes != 0) {
            ++s_verify_bad;
            // Once more with C: the same as the first C frame, or not?
            uint8_t* again = static_cast<uint8_t*>(heap_caps_malloc(frame_bytes, MALLOC_CAP_SPIRAM));
            FrameDiff repeat;
            repeat.bytes = -1;
            if (again != nullptr) {
                ViewStats again_stats;
                g_simd_disable = 1;
                if (RenderImage(data, bytes, settings, again, &again_stats, &s_cancel) && !s_cancel) {
                    repeat = CompareFrames(check, again);
                }
                g_simd_disable = 0;
                heap_caps_free(again);
            }
            ESP_LOGE(TAG,
                     "verify: page %d DIFFERENT from its C frame: %d bytes in %d rows (rows %d..%d, longest run %d) | "
                     "resize %d ms (C %d), decode %d (C %d), quantize %d (C %d) | C twice: %s (%d bytes) | %d of %d pages bad",
                     page + 1, d.bytes, d.rows, d.first_row, d.last_row, d.longest_run, stats.resize_ms,
                     check_stats.resize_ms, stats.decode_ms, check_stats.decode_ms, stats.quantize_ms,
                     check_stats.quantize_ms, repeat.bytes == 0 ? "the same" : repeat.bytes < 0 ? "not done" : "DIFFERENT",
                     repeat.bytes, s_verify_bad, s_verified);
            std::memcpy(frame, check, frame_bytes); // the page keeps the C frame
        } else if (slow) {
            ESP_LOGW(TAG, "verify: page %d the same as its C frame, but resize %d ms (C %d ms)", page + 1,
                     stats.resize_ms, check_stats.resize_ms);
        } else if (s_verified % 4 == 0) {
            // Usual pages too, to compare where their buffers were.
            LogRender("with SIMD (usual)", page, stats, s_render_used, s_render_resize);
        } else if (s_verified % 20 == 1) {
            ESP_LOGI(TAG, "verify: %d pages checked against their C frames, %d different", s_verified, s_verify_bad);
        }
    }
    heap_caps_free(check);
}
#endif

bool PrepareKept(); // below

void Worker(void*) {
    while (!s_stop.load()) {
        // The kept pictures follow SetMemoPage(): freed as soon as it changes.
        if (s_memo_page.load() != s_memo_owner) {
            s_memo.Clear();
            s_memo_owner = s_memo_page.load();
            s_memo_prepared = -1;
        }
        int page = -1;
        Slot* slot = nullptr;
        Slot* second = nullptr; // with split: the slot for the image's second half
        ViewSettings settings;
        unsigned generation = 0;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            // Stop() sets s_stop and its cancel under this mutex: looked at
            // here, the `s_cancel = false` below cannot wipe that cancel.
            if (!s_stop.load()) slot = PickWork(s_current.load(), &page, &second);
            if (slot != nullptr) {
                slot->page = page;
                slot->half = 0;
                slot->state = State::Loading;
                slot->info = PageInfo{};
                if (second != nullptr) {
                    second->page = page;
                    second->half = 1;
                    second->state = State::Loading;
                    second->info = PageInfo{};
                }
                settings = s_settings;
                generation = s_generation;
                s_cancel = false;
                s_loading_page.store(page);
            }
        }
        if (slot == nullptr) {
            if (PrepareKept()) continue; // nothing else to do: the quality panel's pictures
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
            continue;
        }

        PageInfo info;
        const uint64_t store_key = page_store::KeyFor(settings);
        SetBackgroundStage("store read");
        bool ok = page_store::Load(page, store_key, slot->frame, &info.store_ms);
        if (ok && second != nullptr) {
            // Split on: the store also knows whether the image is split.
            int second_ms = 0;
            const int halves = page_store::Halves(page, store_key);
            info.split = halves == 2;
            ok = halves == 1 || (halves == 2 && page_store::Load(page, store_key, second->frame, &second_ms, 1));
            info.store_ms += second_ms;
            if (!ok) info.split = false; // made below, both halves at once
        }
        if (ok) {
            info.stored = true;
            info.made = "stored";
            std::snprintf(info.name, sizeof(info.name), "(stored)");
        }
        const bool memo = page == s_memo_owner && page >= 0;
        bool made_from_memo = false; // done (or cancelled) from the kept pictures
        if (!ok && memo) {
            // From the pictures kept since the last change (Q1 / Q2).
            const int64_t t0 = esp_timer_get_time();
            const MemoRender r = RenderFromMemo(s_memo, settings, slot->frame, &info.stats, &s_cancel,
                                                second != nullptr ? second->frame : nullptr, &info.split);
            if (r != MemoRender::Miss) {
                ok = r == MemoRender::Done;
                info.made = s_memo.last;
                std::snprintf(info.name, sizeof(info.name), "(kept: %s, %d ms)", s_memo.last,
                              static_cast<int>((esp_timer_get_time() - t0) / 1000));
#ifdef CIP_VERIFY
                // The check builds: the frame against one made from the start.
                uint8_t* data = nullptr;
                size_t bytes = 0;
                char name[8];
                if (ok && !s_cancel && second == nullptr && s_book->Extract(page, &data, &bytes, name, sizeof(name))) {
                    VerifyFrame(page, data, bytes, settings, slot->frame, info.stats);
                    std::free(data);
                }
#endif
                made_from_memo = ok || s_cancel; // failed otherwise: from the book below
            }
        }
        if (!ok && !made_from_memo) {
            const int64_t t0 = esp_timer_get_time();
            uint8_t* data = nullptr;
            SetBackgroundStage("extract");
            ok = s_book->Extract(page, &data, &info.bytes, info.name, sizeof(info.name));
            info.extract_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
            info.deflated = s_book->LastExtractDeflated();
            if (ok) {
#ifdef CIP_VERIFY
                s_render_begin = Counters::Now();
#endif
                ok = RenderImage(data, info.bytes, settings, slot->frame, &info.stats, &s_cancel,
                                 second != nullptr ? second->frame : nullptr, &info.split,
                                 memo ? &s_memo : nullptr);
                info.made = "full";
#ifdef CIP_VERIFY
                s_render_used = Counters::Now().Since(s_render_begin);
                s_render_resize = page_image::g_resizeDebug;
                // Without split only: the check renders the whole image.
                if (ok && !s_cancel && second == nullptr) {
                    VerifyFrame(page, data, info.bytes, settings, slot->frame, info.stats);
                }
#endif
                std::free(data);
            }
        }
        SetBackgroundStage("idle");
        bool cancelled = s_cancel;

        {
            std::lock_guard<std::mutex> lock(s_mutex);
            // Settings changed while this page was prepared: its frame is stale.
            if (generation != s_generation) cancelled = true;
            s_loading_page.store(-1);
            if (cancelled) {
                slot->state = State::Empty;
                slot->page = -1;
            } else {
                slot->state = ok ? State::Ready : State::Failed;
                slot->info = info;
            }
            if (second != nullptr) {
                if (!cancelled && ok && info.split) {
                    second->state = State::Ready;
                    second->info = info;
                } else {
                    second->state = State::Empty; // not wide (or failed): the slot is free again
                    second->page = -1;
                    second->half = 0;
                }
            }
        }
        if (cancelled) {
            ESP_LOGI(TAG, "page %d cancelled (left the window)", page + 1);
        } else if (ok && info.stored) {
            ESP_LOGI(TAG, "page %d%s ready: read from the store in %d ms", page + 1, info.split ? " (split)" : "",
                     info.store_ms);
        } else if (ok) {
            // Keep it for next time (after it is ready: a waiting reader comes first).
            int save_ms = 0;
            SetBackgroundStage("store write");
            bool saved = page_store::Save(page, store_key, slot->frame, &save_ms);
            if (second != nullptr) {
                // Split on: the second half, or the note that there is none.
                int second_ms = 0;
                // Also when the first half was stored already (only this was missing).
                const bool saved_second = info.split ? page_store::Save(page, store_key, second->frame, &second_ms, 1)
                                                     : page_store::MarkSingle(page, store_key);
                saved = saved || saved_second;
                save_ms += second_ms;
            }
            SetBackgroundStage("idle");
            ESP_LOGI(TAG,
                     "page %d%s ready (%s): extract %d decode %d trim %d resize %d sharpen %d quantize %d layout %d ms%s"
                     " (%d ms) | %u KB zip %s | jpeg %s hw %d + y %d ms | ppa %d ms",
                     page + 1, info.split ? " (split)" : info.stats.landscape ? " (landscape)" : "", info.made, info.extract_ms, info.stats.decode_ms, info.stats.trim_ms, info.stats.resize_ms,
                     info.stats.sharpen_ms, info.stats.quantize_ms, info.stats.blit_ms,
                     saved ? " | stored" : " | not stored", save_ms, static_cast<unsigned>(info.bytes / 1024),
                     info.deflated ? "deflated" : "stored", JpegPathName(info.stats),
                     info.stats.hw_decode_ms, info.stats.hw_y_ms, info.stats.ppa_ms);
        } else {
            ESP_LOGE(TAG, "page %d (%s) failed", page + 1, info.name);
        }
    }
    xSemaphoreGive(s_exited);
    // Not deleted here: Stop() deletes it once it has taken s_exited. Until
    // then s_worker stays a live task, so the notifications that Stop() timing
    // out leaves possible (SetCurrent(), Retry(), ...) never reach a freed one.
    for (;;) vTaskSuspend(nullptr);
}

// The quality panel was opened over a page that is ready: make it once
// more in the background, keeping its decoded and shrunk pictures, so the
// first change is applied from them too. Once per opening; a
// change before it ends cancels it (what was kept by then is used). Not
// while the reader waits for any page: only when there is nothing else to do.
bool PrepareKept() {
    const int page = s_memo_owner;
    if (page < 0 || s_memo_prepared == page) return false;
    if (s_memo.decoded_valid || s_memo.shaped_valid) {
        s_memo_prepared = page; // a render kept them already
        return false;
    }
    ViewSettings settings;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        const Slot* first = FindSlot(page, 0);
        if (s_stop.load() || first == nullptr || first->state != State::Ready) return false;
        settings = s_settings;
        s_cancel = false;
        s_loading_page.store(page);
        s_preparing.store(true);
    }
    s_memo_prepared = page;
    const int64_t t0 = esp_timer_get_time();
    uint8_t* data = nullptr;
    size_t bytes = 0;
    char name[128] = "";
    SetBackgroundStage("extract");
    bool ok = s_book->Extract(page, &data, &bytes, name, sizeof(name));
    const int extract_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
    ViewStats st;
    if (ok) {
        ok = PrepareMemo(data, bytes, settings, SplitsSpreads(settings.split), s_memo, &st, &s_cancel);
        std::free(data);
    }
    SetBackgroundStage("idle");
    const bool cancelled = s_cancel;
    s_preparing.store(false);
    s_loading_page.store(-1);
    ESP_LOGI(TAG,
             "page %d kept pictures %s in %d ms (extract %d decode %d trim %d resize %d): decoded %s, shrunk %s",
             page + 1, cancelled ? "cut short" : ok ? "prepared" : "not prepared",
             static_cast<int>((esp_timer_get_time() - t0) / 1000), extract_ms, st.decode_ms, st.trim_ms,
             st.resize_ms, s_memo.decoded_valid ? (s_memo.decoded_packed ? "Y only" : "kept") : "no",
             s_memo.shaped_valid ? "kept" : "no");
    return true;
}

void FreeFrames() {
    for (Slot& slot : s_slots) {
        heap_caps_free(slot.frame);
        slot = Slot{};
    }
}

} // namespace

bool Start(CbzBook* book, int page_count, const ViewSettings& settings, int first) {
    // A worker that is still running keeps its frames and its book: no
    // second worker next to it.
    if (!Stop()) return false;
    const size_t bytes = FrameBytes();
    for (Slot& slot : s_slots) {
        slot = Slot{};
        // Aligned for the GDMA copy in Take() (dma_copy.h).
        slot.frame = static_cast<uint8_t*>(
            heap_caps_aligned_alloc(DmaCopyAlignment(), bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (slot.frame == nullptr) {
            ESP_LOGE(TAG, "OOM: %d frames of %u B", kSlots, static_cast<unsigned>(bytes));
            FreeFrames();
            return false;
        }
    }
    s_book = book;
    s_page_count = page_count;
    s_settings = settings;
    s_current.store(first);
    s_loading_page.store(-1);
    s_cancel = false;
    s_stop.store(false);
    s_focus_only.store(false);
    if (s_exited == nullptr) s_exited = xSemaphoreCreateBinary();
    if (s_exited == nullptr) {
        ESP_LOGE(TAG, "worker task not started (no semaphore)");
        FreeFrames();
        return false;
    }
    // The stack: one piece of internal RAM (fast). Internal RAM in pieces too
    // small for it would keep every book shut until a restart, so the stack
    // goes to PSRAM then: pages are made slower, but the book opens.
    s_worker_psram = false;
    if (xTaskCreatePinnedToCore(Worker, "page_cache", kWorkerStack, nullptr, kWorkerPriority, &s_worker,
                                kWorkerCore) != pdPASS) {
        s_worker = nullptr;
        ESP_LOGW(TAG, "no %u B piece of internal RAM for the worker's stack (free %u, largest %u, lowest %u): in PSRAM",
                 static_cast<unsigned>(kWorkerStack),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                 static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
        if (xTaskCreatePinnedToCoreWithCaps(Worker, "page_cache", kWorkerStack, nullptr, kWorkerPriority, &s_worker,
                                            kWorkerCore, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
            ESP_LOGE(TAG, "worker task not started");
            s_worker = nullptr;
            FreeFrames();
            return false;
        }
        s_worker_psram = true;
    }
    ESP_LOGI(TAG, "started: %d frames (%u KB PSRAM), window -%d..+%d", kSlots,
             static_cast<unsigned>(kSlots * bytes / 1024), kBehind, kAhead);
    return true;
}

bool Stop() {
    if (s_worker == nullptr) return true;
    {
        // Under the mutex: see the worker's look at s_stop.
        std::lock_guard<std::mutex> lock(s_mutex);
        s_stop.store(true);
        s_cancel = true;
    }
    xTaskNotifyGive(s_worker);
    // The worker finishes or cancels its page; decoding checks the flag
    // often, extraction of one page takes well under a second.
    if (xSemaphoreTake(s_exited, pdMS_TO_TICKS(10000)) != pdTRUE) {
        // Still in its page: it uses the frames, the store and the book.
        // s_stop stays set, so it ends after that page; calling Stop()
        // again waits for it again.
        ESP_LOGE(TAG, "worker did not stop; frames and book kept");
        return false;
    }
    // It has given s_exited and touches nothing after it (Worker()'s end).
    if (s_worker_psram) {
        vTaskDeleteWithCaps(s_worker); // frees the PSRAM stack and the task's block
    } else {
        vTaskDelete(s_worker);
    }
    s_worker = nullptr;
    s_worker_psram = false;
    s_book = nullptr;
    FreeFrames();
    s_memo.Clear(); // the worker has ended: nothing uses it
    s_memo_owner = -1;
    s_memo_prepared = -1;
    s_memo_page.store(-1);
    ESP_LOGI(TAG, "stopped");
    return true;
}

void SetSettings(const ViewSettings& settings) {
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_settings = settings;
        ++s_generation;
        for (Slot& slot : s_slots) {
            // The page in progress is cancelled below and emptied by the worker.
            if (slot.state == State::Ready || slot.state == State::Failed) {
                slot.state = State::Empty;
                slot.page = -1;
                slot.half = 0;
            }
        }
    }
    if (s_loading_page.load() >= 0) s_cancel = true;
    if (s_worker != nullptr) xTaskNotifyGive(s_worker);
    ESP_LOGI(TAG, "settings changed; preparing pages again");
}

void SetCurrent(int page) {
    s_current.store(page);
    const int loading = s_loading_page.load();
    if (loading >= 0 && (!InWindow(loading, page) || (s_focus_only.load() && loading != page))) s_cancel = true;
    if (s_worker != nullptr) xTaskNotifyGive(s_worker);
}

void SetFocusOnly(bool on) {
    if (s_focus_only.exchange(on) == on) return;
    if (on) {
        const int loading = s_loading_page.load();
        if (loading >= 0 && loading != s_current.load()) s_cancel = true;
    }
    if (s_worker != nullptr) xTaskNotifyGive(s_worker);
    ESP_LOGI(TAG, "focus only %s", on ? "on" : "off");
}

bool Take(int page, uint8_t* dest, PageInfo* info, bool* was_ready, int timeout_ms, int half) {
    const int64_t deadline = esp_timer_get_time() + static_cast<int64_t>(timeout_ms) * 1000;
    bool first_look = true;
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (half != 0) {
                // A second half only of an image that was split.
                const Slot* first = FindSlot(page, 0);
                if (first != nullptr && (first->state == State::Failed ||
                                         (first->state == State::Ready && !first->info.split))) {
                    return false;
                }
            }
            Slot* slot = FindSlot(page, half);
            if (slot != nullptr && slot->state == State::Ready) {
                DmaCopy(dest, slot->frame, FrameBytes()); // GDMA, or the CPU if it cannot
                if (info != nullptr) *info = slot->info;
                if (was_ready != nullptr) *was_ready = first_look;
                return true;
            }
            if (slot != nullptr && slot->state == State::Failed) {
                if (info != nullptr) *info = slot->info;
                return false;
            }
        }
        first_look = false;
        // No worker, or one that is ending (Stop() timed out): nothing more comes.
        if (s_worker == nullptr || s_stop.load() || esp_timer_get_time() >= deadline) return false;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

PageState Look(int page, int half) {
    std::lock_guard<std::mutex> lock(s_mutex);
    const Slot* slot = FindSlot(page, half);
    if (slot != nullptr && slot->state == State::Ready) return PageState::Ready;
    if (slot != nullptr && slot->state == State::Failed) return PageState::Failed;
    return PageState::Pending;
}

bool Retry(int page) {
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        Slot* slot = FindSlot(page);
        if (slot == nullptr || slot->state != State::Failed) return false;
        slot->state = State::Empty;
        slot->page = -1;
        slot->half = 0;
    }
    if (s_worker != nullptr) xTaskNotifyGive(s_worker);
    return true;
}

void SetMemoPage(int page) {
    if (s_memo_page.exchange(page) == page) return;
    // Only that page now: a neighbour in progress is left; the kept
    // pictures being prepared for another page (or none) are given up.
    const int loading = s_loading_page.load();
    if (s_preparing.load() || (page >= 0 && loading >= 0 && loading != page)) s_cancel = true;
    if (s_worker != nullptr) xTaskNotifyGive(s_worker);
    ESP_LOGI(TAG, "kept pictures: %s", page >= 0 ? "on" : "off");
}

int ReadyCount() {
    std::lock_guard<std::mutex> lock(s_mutex);
    int count = 0;
    for (const Slot& slot : s_slots) count += slot.state == State::Ready ? 1 : 0;
    return count;
}

} // namespace page_cache
} // namespace viewer
