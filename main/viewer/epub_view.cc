/**
 * @file epub_view.cc
 * @brief See epub_view.h. The worker (one task, its stack in PSRAM) owns
 *        the book, the fonts, the laid-out chapters and the page frames;
 *        the main task hands it one request at a time and waits for the
 *        answer: a frame ready in a slot, which the worker then leaves
 *        alone until the next answer.
 */

#include "epub_view.h"
#include "epub_status_notice.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <sys/stat.h>
#include <vector>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "book.h"
#include "canvas.h"
#include "cbz_book.h"
#include "chapter.h"
#include "image_sniff.h"
#include "comic_reader.h"
#include "epd_highlevel.h"
#include "epd_logical.h"
#include "epdiy.h"
#include "frame.h"
#include "ft_font.h"
#include "PageImage.h"
#include "library.h"
#include "memory.h"
#include "metalio_epd.h"
#include "metalio_sd.h"
#include "page_draw.h"
#include "book_position.h"
#include "font_catalog.h"
#include "position.h"
#include "text_settings.h"
#include "toc_list.h"
#include "psram_gate.h"
#include "utf8.h"

#define TAG "EpubView"

namespace epub_view {

namespace {

// ---- Settings (docs/epub-ja.md: the middle of the samples) ----------

constexpr const char* kFontsDir = METALIO_SD_MOUNT_POINT "/fonts/";
constexpr const char* kPositionsFile = READER_DATA_DIR "/epub_positions.txt";
constexpr const char* kSettingsFile = READER_DATA_DIR "/epub_settings.txt";
// Families in order of preference when the chosen one is not on the card
// (docs/epub-ja.md: Noto Sans JP first), and for the fallback face
// (characters the main face lacks: the first other family found).
constexpr const char* kFamilyOrder[] = {"NotoSansJP", "LINESeedJP_A_TTF", "NotoSerifJP", "BIZUDGothic"};
constexpr const char* kFallbackOrder[] = {"BIZUDGothic", "NotoSansJP", "NotoSerifJP", "LINESeedJP_A_TTF"};

constexpr uint32_t kStackBytes = 64 * 1024;  // FreeType used 18.8 KB of 48 KB in the test
constexpr UBaseType_t kWorkerPriority = 1;   // below the main task (2) and the page cache (3)
constexpr int kSlots = 3;                    // the page on screen, the next, the previous
constexpr size_t kMinPsram = 6 * 1024 * 1024;
constexpr int kGc16Every = 10;               // a clean update every so many turns
constexpr int kSaveEvery = 20;               // the place saved every so many turns
constexpr int64_t kBusyNoteUs = 400 * 1000;  // a wait longer than this: "読み込み中" on the screen
constexpr int64_t kGiveUpUs = 120 * 1000 * 1000;
// Laying out a chapter waits while the panel updates (in steps of a page,
// psram_gate.h): its PSRAM traffic made an update fail once.
constexpr bool kGateLayout = true;

int64_t NowUs() {
    return esp_timer_get_time();
}

// A whole file of the book (epub::MemoryHooks::can_alloc): the largest free
// PSRAM block, with 1 MB left for the pages, the glyphs and the decoders.
bool PsCanAlloc(size_t n) {
    return heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) >= n + 1024 * 1024;
}

void* PsAlloc(size_t n) {
    void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}

void* PsRealloc(void* p, size_t n) {
    void* q = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return q ? q : heap_caps_realloc(p, n, MALLOC_CAP_8BIT);
}

void PsFree(void* p) {
    heap_caps_free(p);
}

// Internal RAM free when the book was opened: what the book took since then.
size_t s_internal_at_open = 0;

void StartWatch() {
    if (s_internal_at_open != 0) return;
    s_internal_at_open = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    heap_caps_monitor_local_minimum_free_size_start();
}

void EndWatch() {
    if (s_internal_at_open == 0) return;
    heap_caps_monitor_local_minimum_free_size_stop();
    s_internal_at_open = 0;
}

void HeavyBegin() {
    PsramGate_HeavyBegin();
}

void HeavyEnd() {
    PsramGate_HeavyEnd();
}

// Internal RAM: free now, and the lowest since the book opened (the heap's
// local minimum, heap_caps_monitor_local_minimum_free_size_start() at Open);
// "taken": below the free at the open, now and at the lowest.
void LogMemory(const char* when) {
    const size_t free_now = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t low = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    const long taken_now = s_internal_at_open ? static_cast<long>(s_internal_at_open) - static_cast<long>(free_now) : 0;
    const long taken_most = s_internal_at_open ? static_cast<long>(s_internal_at_open) - static_cast<long>(low) : 0;
    ESP_LOGI(TAG,
             "memory %s: internal free %u B (lowest %u since the open, largest %u; taken %ld B, at most %ld B), "
             "PSRAM free %u KB (largest %u KB)",
             when, unsigned(free_now), unsigned(low), unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
             taken_now, taken_most, unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024));
}

// ---- Requests and answers (main task <-> worker) --------------------------------

enum class Kind : uint8_t { None, Open, Goto, Step, Settings, Quit };

struct Request {
    Kind kind = Kind::None;
    int seq = 0;
    int spine = 0;
    int chr = 0;
    int delta = 0;
    std::string path;
    // Goto: a share of the item (0..1000; needs it laid out) or an anchor
    // (an element id), instead of the character.
    int within = -1;
    std::string fragment;
    bool target = false;  // Goto: a table of contents entry (epub::PageForTarget())
    // Open / Settings: where the status bar is (its band kept free of text).
    epub::TextSettings::StatusPlace place = epub::TextSettings::StatusPlace::Bottom;
    // Open / Settings: the settings and the font files (full paths).
    epub::TextSettings settings;
    std::string regular, bold, fallback;
    bool reopen_fonts = false;
    bool relayout = false;
};

struct Answer {
    int seq = 0;
    bool ok = false;
    bool at_end = false;  // a Step past the book's first or last page: nothing moved
    OpenResult open = OpenResult::Ok;
    std::string message;
    int slot = -1;
    int spine = 0;
    int page = 0;
    int page_count = -1;  // -1: the chapter is still being laid out
    int first_char = 0;
    int spine_count = 0;
    bool vertical = true;
    int permille = 0;       // the share of the book before this page (0..1000)
    int chapter = 0;        // the table of contents' entry (1-based; 0: before the first)
    int chapter_count = 0;
};

// What the main task knows of the book (written by the worker before it
// answers the open, read by the main task after it).
struct Info {
    std::string title;
    int spine_count = 0;
    bool book_vertical = true;
    std::vector<ui::TocList::Entry> toc;
    std::vector<int> toc_spine;  // each entry's spine item (-1: not in the spine)
    std::vector<std::string> toc_fragment;
    epub::BookMap map;
};
Info s_info;

SemaphoreHandle_t s_lock = nullptr;  // s_req, s_pending, s_answer, the slots' pins
SemaphoreHandle_t s_done = nullptr;  // given with each answer
TaskHandle_t s_task = nullptr;
Request s_req;
bool s_pending = false;
Answer s_answer;
int s_seq = 0;
// The numbers of the worker's current page once its chapter is laid out
// (epub_status_notice.h): a count, the main task's last seen one.
Answer s_notice;
unsigned s_notice_gen = 0;
unsigned s_notice_seen = 0;

struct Slot {
    uint8_t* frame = nullptr;
    int spine = -1;
    int page = -1;
    bool pinned = false;  // the main task's (the last answer's)
    uint32_t used = 0;
};
Slot s_slots[kSlots];

// ---- The worker's own state ---------------------------------------------------------

struct Chapter {
    int spine = -1;
    bool complete = false;
    int chars = 0;  // when complete
    std::vector<epub::Page> pages;
    std::vector<std::pair<std::string, int>> anchors;  // element ids and their characters
};

struct Loc {
    int spine = 0;
    int page = 0;
};

struct Work {
    epub::Book book;
    std::unique_ptr<epub::StyleCache> styles;
    std::unique_ptr<text_font::FtFontProvider> fonts;
    epub::LayoutParams params;
    std::vector<std::unique_ptr<Chapter>> chapters;
    Loc cur;
    bool have_cur = false;
    Request active;
    bool active_done = true;
    uint32_t clock = 0;
    int laying_out = -1;  // the spine being laid out (-1: none)
    epub::TextSettings settings;
    epub::DrawOptions draw;  // ruby, darkness (the gate hooks set when drawing)
    epub::BookMap map;
    std::vector<epub::TocPoint> toc_points;
};
Work* s_work = nullptr;  // the worker's (made and freed by it)

bool TakeRequest(Request* r, bool only_moves) {
    bool got = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_pending && (!only_moves || s_req.kind == Kind::Goto || s_req.kind == Kind::Step)) {
        *r = s_req;
        s_pending = false;
        got = true;
    }
    xSemaphoreGive(s_lock);
    return got;
}

bool PendingOther() {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool other = s_pending && s_req.kind != Kind::Goto && s_req.kind != Kind::Step;
    xSemaphoreGive(s_lock);
    return other;
}

void Deliver(const Answer& a) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    // A page answered: it is the main task's now (the one before is free);
    // no page (a failure): the page on screen stays the main task's.
    if (a.slot >= 0) {
        for (Slot& s : s_slots) s.pinned = false;
        s_slots[a.slot].pinned = true;
    }
    s_answer = a;
    xSemaphoreGive(s_lock);
    xSemaphoreGive(s_done);
}

Chapter* FindChapter(int spine) {
    for (auto& c : s_work->chapters) {
        if (c->spine == spine) return c.get();
    }
    return nullptr;
}

// What the book holds in PSRAM, by part (KB), for the log.
void LogHeld() {
    size_t chapters = 0;
    int pages = 0;
    for (const auto& c : s_work->chapters) {
        chapters += sizeof(Chapter) + c->pages.capacity() * sizeof(epub::Page);
        for (const epub::Page& pg : c->pages) chapters += pg.Bytes() - sizeof(epub::Page);
        pages += static_cast<int>(c->pages.size());
    }
    const text_font::Stats& st = s_work->fonts->GetStats();
    ESP_LOGI(TAG,
             "held: chapters %u KB (%d laid out, %d pages), page frames %u KB, glyphs %u KB (%u), font read caches %u "
             "KB, font tables %u KB, FreeType %u KB (peak %u KB)",
             unsigned(chapters / 1024), static_cast<int>(s_work->chapters.size()), pages,
             unsigned(kSlots * viewer::FrameBytes() / 1024), unsigned(st.glyph_bytes / 1024), unsigned(st.glyphs_kept),
             unsigned(st.read_cache_bytes / 1024), unsigned(st.table_bytes / 1024),
             unsigned(st.freetype_bytes / 1024), unsigned(st.freetype_peak / 1024));
}

// Chapters far from the page on screen go (at most its neighbours stay).
void DropFarChapters(int keep) {
    auto& v = s_work->chapters;
    v.erase(std::remove_if(v.begin(), v.end(),
                           [&](const std::unique_ptr<Chapter>& c) {
                               return std::abs(c->spine - s_work->cur.spine) > 1 && c->spine != keep &&
                                      c->spine != s_work->laying_out;
                           }),
            v.end());
}

// ---- Resolving a request against the chapters laid out -----------------------------

enum class State { Ready, Need, End };

struct Resolved {
    State state = State::Need;
    int spine = 0;  // Ready: the page's; Need: the chapter to lay out
    int page = 0;
};

Resolved Resolve(Request& r) {
    const int count = static_cast<int>(s_work->book.Spine().size());
    if (r.kind == Kind::Goto) {
        for (int guard = 0; guard < count + 1; ++guard) {
            r.spine = std::clamp(r.spine, 0, count - 1);
            const Chapter* ch = FindChapter(r.spine);
            if (!ch) return {State::Need, r.spine, 0};
            if (ch->pages.empty()) {
                if (!ch->complete) return {State::Need, r.spine, 0};
                if (r.spine + 1 >= count) return {State::End, r.spine, 0};
                ++r.spine;  // an empty chapter: the next one's start
                r.chr = 0;
                r.within = -1;
                r.fragment.clear();
                continue;
            }
            if (!r.fragment.empty()) {
                // An anchor: its character once it is laid out (the start when there is none).
                bool found = false;
                for (const auto& a : ch->anchors) {
                    if (a.first == r.fragment) {
                        r.chr = a.second;
                        found = true;
                        break;
                    }
                }
                if (!found && !ch->complete) return {State::Need, r.spine, 0};
                if (!found) r.chr = 0;
                r.fragment.clear();
            }
            if (r.within >= 0) {
                // A share of the item: its pages known first.
                if (!ch->complete) return {State::Need, r.spine, 0};
                const int n = static_cast<int>(ch->pages.size());
                return {State::Ready, r.spine, std::clamp(r.within * n / 1000, 0, n - 1)};
            }
            const int p = r.target ? epub::PageForTarget(ch->pages, r.chr) : epub::PageForChar(ch->pages, r.chr);
            if (ch->complete || p + 1 < static_cast<int>(ch->pages.size())) return {State::Ready, r.spine, p};
            return {State::Need, r.spine, 0};
        }
        return {State::End, 0, 0};
    }
    // Step from the page on screen.
    const Loc cur = s_work->cur;
    if (r.delta > 0) {
        const Chapter* ch = FindChapter(cur.spine);
        if (!ch) return {State::Need, cur.spine, 0};
        if (cur.page + 1 < static_cast<int>(ch->pages.size())) return {State::Ready, cur.spine, cur.page + 1};
        if (!ch->complete) return {State::Need, cur.spine, 0};
        for (int s = cur.spine + 1; s < count; ++s) {
            const Chapter* c = FindChapter(s);
            if (!c) return {State::Need, s, 0};
            if (!c->pages.empty()) return {State::Ready, s, 0};
            if (!c->complete) return {State::Need, s, 0};
        }
        return {State::End, cur.spine, cur.page};
    }
    if (cur.page > 0) {
        const Chapter* ch = FindChapter(cur.spine);
        if (!ch) return {State::Need, cur.spine, 0};
        // The page before is there only once it is laid out: a chapter laid
        // out again (Layout() starts from no pages) has it later.
        const int size = static_cast<int>(ch->pages.size());
        if (cur.page - 1 < size) return {State::Ready, cur.spine, cur.page - 1};
        if (!ch->complete) return {State::Need, cur.spine, 0};
        if (size > 0) return {State::Ready, cur.spine, size - 1};  // fewer pages now: its last one
    }
    for (int s = cur.spine - 1; s >= 0; --s) {
        const Chapter* c = FindChapter(s);
        if (!c || !c->complete) return {State::Need, s, 0};
        if (!c->pages.empty()) return {State::Ready, s, static_cast<int>(c->pages.size()) - 1};
    }
    return {State::End, cur.spine, cur.page};
}

// ---- Drawing a page into a slot ---------------------------------------------------------

int SlotOf(int spine, int page) {
    for (int i = 0; i < kSlots; ++i) {
        if (s_slots[i].spine == spine && s_slots[i].page == page) return i;
    }
    return -1;
}

// A free slot: not the main task's, the least recently used; never one of `keep`.
int FreeSlot(const Loc* keep, int keep_count) {
    int best = -1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < kSlots; ++i) {
        if (s_slots[i].pinned) continue;
        bool kept = false;
        for (int k = 0; k < keep_count; ++k) {
            kept = kept || (s_slots[i].spine == keep[k].spine && s_slots[i].page == keep[k].page);
        }
        if (kept) continue;
        if (best < 0 || s_slots[i].spine < 0 || s_slots[i].used < s_slots[best].used) best = i;
        if (s_slots[i].spine < 0) break;
    }
    xSemaphoreGive(s_lock);
    return best;
}

int Render(int spine, int page, const Loc* keep, int keep_count) {
    const int have = SlotOf(spine, page);
    if (have >= 0) {
        s_slots[have].used = ++s_work->clock;
        return have;
    }
    const Chapter* ch = FindChapter(spine);
    if (!ch || page < 0 || page >= static_cast<int>(ch->pages.size())) return -1;
    const int slot = FreeSlot(keep, keep_count);
    if (slot < 0) return -1;
    Slot& sl = s_slots[slot];
    sl.spine = sl.page = -1;
    const epub::Page& pg = ch->pages[page];
    const int64_t t0 = NowUs();
    const text_font::Stats before = s_work->fonts->GetStats();
    bool ok = true;
    if (!pg.image.empty()) {
        std::string data;
        viewer::ViewStats vs;
        ok = s_work->book.ReadFile(pg.image, &data) &&
             viewer::RenderImage(reinterpret_cast<const uint8_t*>(data.data()), data.size(), viewer::ViewSettings(),
                                 sl.frame, &vs);
        if (!ok) {
            epub::Frame f(sl.frame, epd_width(), epd_height());
            PsramGateScope gate;
            f.Fill(15);
        }
        ESP_LOGI(TAG, "page %d.%d: picture %u B, %s (decode %d ms, resize %d ms)", spine, page,
                 unsigned(data.size()), ok ? "drawn" : "not decoded", vs.decode_ms, vs.resize_ms);
    } else {
        epub::Frame f(sl.frame, epd_width(), epd_height());
        {
            PsramGateScope gate;
            f.Fill(15);
        }
        epub::DrawOptions opt = s_work->draw;
        opt.heavy_begin = HeavyBegin;
        opt.heavy_end = HeavyEnd;
        epub::DrawStats ds;
        epub::DrawPage(pg, s_work->params, *s_work->fonts, f, opt, &ds);
        const text_font::Stats& st = s_work->fonts->GetStats();
        // Emphasis marks, super- and subscripts, small pictures: only when the page has any.
        char extra[96] = "";
        if (ds.emphasis_marks || ds.script_words || ds.inline_images) {
            std::snprintf(extra, sizeof(extra), " | marks %d, scripts %d, small pictures %d (%d decoded)",
                          ds.emphasis_marks, ds.script_words, ds.inline_images, ds.images_decoded);
        }
        ESP_LOGI(TAG,
                 "page %d.%d drawn: %lld ms, %d glyphs (%u new: FreeType %lld ms), vert %d, missing %d | glyph cache "
                 "%u kept, %u KB, %u dropped%s",
                 spine, page, static_cast<long long>((NowUs() - t0) / 1000), ds.glyphs,
                 unsigned(st.glyph_misses - before.glyph_misses),
                 static_cast<long long>((st.render_us - before.render_us) / 1000), ds.vert_substituted, ds.missing,
                 unsigned(st.glyphs_kept), unsigned(st.glyph_bytes / 1024), unsigned(st.glyph_evicted), extra);
    }
    sl.spine = spine;
    sl.page = page;
    sl.used = ++s_work->clock;
    return slot;
}

// Answer the active request with page (spine, page), or "at the end".
void FillStatus(Answer* out);

void Answer_(const Resolved& r) {
    Answer a;
    a.seq = s_work->active.seq;
    a.spine_count = static_cast<int>(s_work->book.Spine().size());
    a.vertical = s_work->params.vertical;
    if (r.state == State::End) {
        a.ok = true;
        a.at_end = true;
        a.spine = s_work->cur.spine;
        a.page = s_work->cur.page;
        a.slot = SlotOf(a.spine, a.page);
    } else {
        const Loc keep{s_work->have_cur ? s_work->cur : Loc{r.spine, r.page}};
        a.slot = Render(r.spine, r.page, &keep, 1);
        a.ok = a.slot >= 0;
        if (!a.ok) a.message = "ページを描けません";
        a.spine = r.spine;
        a.page = r.page;
        if (a.ok) {
            s_work->cur = {r.spine, r.page};
            s_work->have_cur = true;
        }
    }
    FillStatus(&a);
    s_work->active_done = true;
    Deliver(a);
}

// The status bar's numbers of page (a->spine, a->page): the page count when
// its chapter is laid out, the share, the table of contents' entry.
void FillStatus(Answer* out) {
    Answer& a = *out;
    if (const Chapter* ch = FindChapter(a.spine)) {
        a.page_count = ch->complete ? static_cast<int>(ch->pages.size()) : -1;
        if (a.page >= 0 && a.page < static_cast<int>(ch->pages.size())) a.first_char = ch->pages[a.page].first_char;
        // The share: by characters when the chapter is laid out, else by its pages so far.
        a.permille = ch->complete && ch->chars > 0
                         ? s_work->map.Permille(a.spine, a.first_char, ch->chars)
                         : s_work->map.Permille(a.spine, a.page, static_cast<int>(ch->pages.size()) + 1);
    }
    if (!s_work->toc_points.empty()) {
        // The entries' targets, with the anchors of this item laid out so far
        // (book_position.h): the page an entry jumps to is that entry's.
        std::vector<epub::TocPoint> points = s_work->toc_points;
        int end_char = a.first_char;
        if (const Chapter* ch = FindChapter(a.spine)) {
            epub::UpdateTocPoints(&points, s_work->book.Toc(), a.spine, ch->anchors, ch->complete);
            if (a.page >= 0 && a.page < static_cast<int>(ch->pages.size())) end_char = ch->pages[a.page].EndChar();
        }
        a.chapter = epub::TocIndexForPage(points, a.spine, a.first_char, end_char) + 1;
        a.chapter_count = static_cast<int>(s_work->toc_points.size());
    } else {
        a.chapter = a.spine + 1;
        a.chapter_count = a.spine_count;
    }
}

// The chapter of the worker's current page laid out: its numbers again for
// the main task (the page may have been shown without its page count).
void NoticeStatus() {
    Answer n;
    n.spine = s_work->cur.spine;
    n.page = s_work->cur.page;
    n.spine_count = static_cast<int>(s_work->book.Spine().size());
    n.vertical = s_work->params.vertical;
    FillStatus(&n);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_notice = n;
    ++s_notice_gen;
    xSemaphoreGive(s_lock);
}

// ---- Laying out a chapter -------------------------------------------------------------

// After each page: the request may be answerable now; a newer one replaces it;
// a request that needs another chapter (or anything but a page move) stops this one.
int64_t s_last_yield_us = 0;

bool OnPageGated(int spine) {
    // A long chapter keeps this task busy for seconds: a tick now and then
    // for the idle task of this core (the task watchdog watches it).
    if (NowUs() - s_last_yield_us > 100 * 1000) {
        vTaskDelay(1);
        s_last_yield_us = NowUs();
    }
    if (PendingOther()) return false;
    Request r;
    if (TakeRequest(&r, true)) {
        s_work->active = r;
        s_work->active_done = false;
    }
    if (s_work->active_done) return true;
    const Resolved res = Resolve(s_work->active);
    if (res.state == State::Need) return res.spine == spine;
    Answer_(res);  // draws a page: its own gate steps (not nested in the layout's)
    return true;
}

// Between pages the layout's gate step ends (a panel update may run), then
// the next one begins.
bool OnPage(int spine) {
    if (kGateLayout) PsramGate_HeavyEnd();
    const bool go_on = OnPageGated(spine);
    if (kGateLayout) PsramGate_HeavyBegin();
    return go_on;
}

void Layout(int spine) {
    DropFarChapters(spine);
    Chapter* ch = FindChapter(spine);
    if (!ch) {
        s_work->chapters.emplace_back(new Chapter);
        ch = s_work->chapters.back().get();
        ch->spine = spine;
    }
    ch->pages.clear();
    ch->pages.shrink_to_fit();
    ch->anchors.clear();
    ch->complete = false;
    s_work->laying_out = spine;
    epub::ChapterStats st;
    st.clock_us = NowUs;
    st.anchors = &ch->anchors;
    std::string err;
    const text_font::Stats before = s_work->fonts->GetStats();
    const unsigned gate_wait0 = PsramGate_HeavyWaitUs();
    if (kGateLayout) PsramGate_HeavyBegin();
    const bool ok = epub::LayoutChapter(s_work->book, *s_work->styles, *s_work->fonts, s_work->params,
                                        s_work->book.Spine()[spine], spine, &ch->pages, &st, &err,
                                        [spine](const std::vector<epub::Page>&) { return OnPage(spine); });
    if (kGateLayout) PsramGate_HeavyEnd();
    const unsigned gate_wait_ms = (PsramGate_HeavyWaitUs() - gate_wait0) / 1000;
    s_work->laying_out = -1;
    const bool stopped = !ok && st.stopped;
    // A chapter that cannot be read counts as laid out (empty): reading goes on past it.
    ch->complete = !stopped;
    if (ch->complete) ch->chars = st.chars;
    // The table of contents' entries into this item: their characters now
    // known (a stopped layout leaves the ones not reached as they were).
    if (ch->complete) epub::UpdateTocPoints(&s_work->toc_points, s_work->book.Toc(), spine, ch->anchors, true);
    const text_font::Stats& fs = s_work->fonts->GetStats();
    size_t bytes = ch->pages.capacity() * sizeof(epub::Page);
    for (const epub::Page& pg : ch->pages) bytes += pg.Bytes() - sizeof(epub::Page);
    // Times: the whole, the XHTML out of the ZIP, the style sheets (the first
    // chapter of a set), the lines, the pages drawn and answered between pages
    // (with the panel waits there); the rest is the XML and the words. The
    // panel waits: all the gate's (between pages and at the start).
    const int64_t words_us = st.total_us - st.read_us - st.css_us - st.layout_us - st.callback_us;
    char extra[64] = "";  // small pictures in the text, tables: only when the chapter has any
    if (st.inline_images || st.tables) {
        std::snprintf(extra, sizeof(extra), ", %d small pictures, %d tables", st.inline_images, st.tables);
    }
    ESP_LOGI(TAG,
             "chapter %d/%d %s: %d B XML, %d chars, %d pages (%u KB kept), %d ruby, %d headings, %d pictures, %d "
             "anchors%s%s | %lld ms: ZIP %lld, style sheets %lld, XML and words %lld, lines %lld, pages answered %lld "
             "(waited for the panel %u in all) | file %u KB read (blocks hit %u miss %u)%s%s",
             spine, static_cast<int>(s_work->book.Spine().size()), stopped ? "stopped" : "laid out", st.xml_bytes,
             st.chars, static_cast<int>(ch->pages.size()), unsigned(bytes / 1024), st.ruby_groups, st.headings,
             st.images, static_cast<int>(ch->anchors.size()), st.title_page ? ", title page" : "", extra,
             static_cast<long long>(st.total_us / 1000), static_cast<long long>(st.read_us / 1000),
             static_cast<long long>(st.css_us / 1000), static_cast<long long>(words_us / 1000),
             static_cast<long long>(st.layout_us / 1000), static_cast<long long>(st.callback_us / 1000), gate_wait_ms,
             unsigned((fs.file_bytes - before.file_bytes) / 1024), unsigned(fs.block_hits - before.block_hits),
             unsigned(fs.block_misses - before.block_misses), ok || stopped ? "" : " | ", ok || stopped ? "" : err.c_str());
    if (st.images_unsupported || st.images_tiny || st.images_missing) {
        // Pictures given no page (epub/image_sniff.h): skipped, as expected.
        ESP_LOGI(TAG, "chapter %d: pictures skipped: %d of a format not drawn, %d spacers, %d not in the book", spine,
                 st.images_unsupported, st.images_tiny, st.images_missing);
    }
    LogMemory("after the chapter");
    LogHeld();
    if (ch->complete && s_work->have_cur && s_work->cur.spine == spine) NoticeStatus();
}

// ---- Open, prefetch, the loop ------------------------------------------------------------

void Handle(Request r);

// The fonts of a request (full paths): a new provider; false (the old one
// kept) when the main face cannot be opened.
bool OpenFonts(const Request& r) {
    const int64_t t0 = NowUs();
    text_font::Options fo;
    fo.alloc = PsAlloc;
    fo.free = PsFree;
    fo.clock_us = NowUs;
    std::unique_ptr<text_font::FtFontProvider> fonts(new text_font::FtFontProvider(fo));
    if (r.regular.empty() || !fonts->Open(r.regular, r.bold, r.fallback)) {
        ESP_LOGE(TAG, "fonts: %s", r.regular.empty() ? "none on the card" : fonts->Error().c_str());
        return false;
    }
    s_work->fonts = std::move(fonts);  // the old glyphs and tables go with the old provider
    const text_font::FaceInfo& fi = s_work->fonts->RegularInfo();
    ESP_LOGI(TAG, "fonts: %s (%s %s, %d glyphs, vert pairs %d)%s%s%s%s, %lld ms", r.regular.c_str(),
             fi.family.c_str(), fi.style.c_str(), fi.glyphs, fi.vert.pairs,
             s_work->fonts->HasBold() ? ", bold " : ", no bold", s_work->fonts->HasBold() ? r.bold.c_str() : "",
             s_work->fonts->HasFallback() ? ", fallback " : "", s_work->fonts->HasFallback() ? r.fallback.c_str() : "",
             static_cast<long long>((NowUs() - t0) / 1000));
    return true;
}

// A small picture in the text (外字 and the like; docs/epub-ja.md
// 5.3): fitted and centred in a size x size box, as ink. DrawPage() asks once
// a page for each picture, before it draws the lines (not under the PSRAM gate).
bool SmallPicture(const std::string& path, int size, std::vector<uint8_t>* ink) {
    std::string data;
    page_image::GrayImage img;
    if (size > 0 && s_work->book.ReadFile(path, &data)) {
        // A format the reader does not draw: the geta mark, quietly.
        const epub::ImageHead h = epub::SniffImage(reinterpret_cast<const uint8_t*>(data.data()), data.size());
        if (!epub::ImageFormatDrawn(h.format)) {
            ESP_LOGI(TAG, "small picture %s: %s, %u B, not drawn", path.c_str(), epub::ImageFormatName(h.format),
                     static_cast<unsigned>(data.size()));
            return false;
        }
    }
    if (size <= 0 || data.empty() ||
        !page_image::decode(reinterpret_cast<const uint8_t*>(data.data()), data.size(), size, size, img) ||
        !page_image::fitToBox(img, size, size, true)) {
        ESP_LOGW(TAG, "small picture %s: not decoded", path.c_str());
        return false;
    }
    ink->assign(static_cast<size_t>(size) * size, 0);
    const int ox = (size - img.width()) / 2, oy = (size - img.height()) / 2;
    for (int y = 0; y < img.height() && oy + y < size; ++y) {
        const uint8_t* row = img.row(y);
        uint8_t* out = ink->data() + static_cast<size_t>(oy + y) * size;
        for (int x = 0; x < img.width() && ox + x < size; ++x) out[ox + x] = static_cast<uint8_t>(255 - row[x]);
    }
    return true;
}

// The text settings into the layout and the drawing.
void UseSettings(const epub::TextSettings& settings, epub::TextSettings::StatusPlace place) {
    s_work->settings = settings;
    s_work->params = settings.Params(EPD_LOGICAL_W, EPD_LOGICAL_H, s_work->book.PrefersVertical(), place);
    s_work->draw.ruby = settings.RubyShown();
    s_work->draw.coverage = settings.DarknessTable();
    s_work->draw.small_image = SmallPicture;
}

void OpenBook(const Request& r) {
    Answer a;
    a.seq = r.seq;
    // Fonts first: without one there is nothing to read with.
    if (!OpenFonts(r)) {
        a.open = OpenResult::NoFont;
        a.message = r.regular.empty() ? "SD の /fonts/ に書体（NotoSansJP-Regular.ttf など）がありません"
                                      : "書体を開けません";
        Deliver(a);
        return;
    }
    const int64_t t1 = NowUs();
    if (!s_work->book.Open(r.path)) {
        ESP_LOGE(TAG, "book %s: %s", r.path.c_str(), s_work->book.Error().c_str());
        a.open = OpenResult::BadBook;
        a.message = "本を開けません（" + s_work->book.Error() + "）";
        Deliver(a);
        return;
    }
    s_work->styles.reset(new epub::StyleCache(s_work->book));
    UseSettings(r.settings, r.place);
    // The book's map (the spine items' sizes) and its table of contents.
    const epub::Book& book = s_work->book;
    std::vector<uint32_t> sizes;
    sizes.reserve(book.Spine().size() + 8);
    for (const std::string& item : book.Spine()) sizes.push_back(static_cast<uint32_t>(book.FileSize(item)));
    s_work->map.SetSizes(sizes);
    s_work->toc_points = epub::TocPoints(book.Toc());
    Info info;
    info.title = book.Title();
    info.spine_count = static_cast<int>(book.Spine().size());
    info.book_vertical = book.PrefersVertical();
    info.map = s_work->map;
    info.toc.reserve(book.Toc().size() + 1);
    info.toc_spine.reserve(book.Toc().size() + 8);
    for (const epub::TocEntry& e : book.Toc()) {
        info.toc.push_back({e.title, e.depth});
        info.toc_spine.push_back(e.spine_index);
        info.toc_fragment.push_back(e.fragment);
    }
    s_info = std::move(info);
    ESP_LOGI(TAG, "book opened: %d spine items, %d toc entries, %s, language %s, %s (%lld ms)",
             static_cast<int>(book.Spine().size()), static_cast<int>(book.Toc().size()),
             book.RightToLeft() ? "rtl" : "ltr", book.Language().c_str(),
             s_work->params.vertical ? "vertical" : "horizontal", static_cast<long long>((NowUs() - t1) / 1000));
    a.ok = true;
    a.vertical = s_work->params.vertical;
    a.spine_count = static_cast<int>(book.Spine().size());
    Deliver(a);
}

// New text settings: the fonts again when they changed; every page drawn
// again; the chapters laid out again when the layout changed. Then the page
// with the character that was on screen.
void ApplySettings(const Request& r) {
    const int64_t t0 = NowUs();
    int chr = 0;
    const Chapter* cur = FindChapter(s_work->cur.spine);
    if (cur && s_work->cur.page < static_cast<int>(cur->pages.size())) chr = cur->pages[s_work->cur.page].first_char;
    bool fonts_ok = true;
    if (r.reopen_fonts) fonts_ok = OpenFonts(r);
    UseSettings(r.settings, r.place);
    if (r.relayout || r.reopen_fonts) s_work->chapters.clear();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (Slot& sl : s_slots) sl.spine = sl.page = -1;  // the pinned frame stays the main task's
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "settings: %s, %s%s (%lld ms)", r.relayout || r.reopen_fonts ? "laid out again" : "drawn again",
             r.reopen_fonts ? "fonts opened again" : "the same fonts", fonts_ok ? "" : " (failed: the old ones kept)",
             static_cast<long long>((NowUs() - t0) / 1000));
    Request g;
    g.kind = Kind::Goto;
    g.seq = r.seq;
    g.spine = s_work->cur.spine;
    g.chr = chr;
    Handle(g);
}

// One step of reading ahead: the next page, the previous one, their
// chapters. False when there is nothing left to do.
bool Prefetch() {
    if (!s_work->have_cur || !s_work->fonts) return false;
    Request next{Kind::Step, 0, 0, 0, +1, {}};
    Request prev{Kind::Step, 0, 0, 0, -1, {}};
    const Resolved n = Resolve(next);
    const Resolved p = Resolve(prev);
    Loc keep[3] = {s_work->cur, {n.spine, n.page}, {p.spine, p.page}};
    if (n.state == State::Ready && SlotOf(n.spine, n.page) < 0) {
        const int64_t t0 = NowUs();
        Render(n.spine, n.page, keep, 3);
        ESP_LOGI(TAG, "ahead: next page %d.%d (%lld ms)", n.spine, n.page, static_cast<long long>((NowUs() - t0) / 1000));
        return true;
    }
    if (n.state == State::Need) {
        Layout(n.spine);
        return true;
    }
    if (p.state == State::Ready && SlotOf(p.spine, p.page) < 0) {
        Render(p.spine, p.page, keep, 3);
        ESP_LOGI(TAG, "ahead: previous page %d.%d", p.spine, p.page);
        return true;
    }
    if (p.state == State::Need) {
        Layout(p.spine);
        return true;
    }
    return false;
}

// The open's first page: none in the whole book (every chapter empty or
// unreadable). The book is not opened; copy protection named when the
// container says so (Book::ContentEncrypted()).
void AnswerNoPage() {
    Answer a;
    a.seq = s_work->active.seq;
    a.open = OpenResult::NoPage;
    a.message = s_work->book.ContentEncrypted() ? "コピー防止（DRM）のある本なので、表示できません"
                                                 : "この本には表示できるページがありません";
    ESP_LOGW(TAG, "no page to show in the book%s", s_work->book.ContentEncrypted() ? " (encrypted content)" : "");
    s_work->active_done = true;
    Deliver(a);
}

void Handle(Request r) {
    s_work->active = r;
    s_work->active_done = false;
    // Before the first page (the open), a place past the last page that can
    // be shown is tried once more from the book's start.
    const bool first = r.kind == Kind::Goto && !s_work->have_cur;
    bool restarted = false;
    const int guard_max = 64 + 2 * static_cast<int>(s_work->book.Spine().size());
    for (int guard = 0; guard < guard_max && !s_work->active_done; ++guard) {
        const Resolved res = Resolve(s_work->active);
        if (first && res.state == State::End) {
            if (restarted) {
                AnswerNoPage();
                return;
            }
            restarted = true;
            s_work->active.spine = 0;
            s_work->active.chr = 0;
            s_work->active.within = -1;
            s_work->active.fragment.clear();
            continue;
        }
        if (res.state != State::Need) {
            Answer_(res);
            return;
        }
        Layout(res.spine);
        if (PendingOther()) return;  // Open / Quit: the loop takes it
    }
    if (!s_work->active_done) {
        if (first) {
            AnswerNoPage();
            return;
        }
        Answer a;
        a.seq = s_work->active.seq;
        a.message = "ページを組めません";
        s_work->active_done = true;
        Deliver(a);
    }
}

void Worker(void*) {
    s_work = new Work;
    s_work->chapters.reserve(8);  // past 16 bytes (internal RAM otherwise)
    bool idle = false;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, idle ? portMAX_DELAY : 0);
        Request r;
        if (TakeRequest(&r, false)) {
            idle = false;
            if (r.kind == Kind::Quit) break;
            if (r.kind == Kind::Open) {
                OpenBook(r);
            } else if (r.kind == Kind::Settings) {
                ApplySettings(r);
            } else {
                Handle(r);
            }
            continue;
        }
        idle = !Prefetch();
    }
    const int64_t t0 = NowUs();
    delete s_work;  // the book, the chapters, the fonts
    s_work = nullptr;
    ESP_LOGI(TAG, "worker done (freed in %lld ms)", static_cast<long long>((NowUs() - t0) / 1000));
    Answer a;
    a.seq = s_req.seq;
    a.ok = true;
    Deliver(a);
    vTaskSuspend(nullptr);  // deleted by Close()
}

// ---- The main task's side ------------------------------------------------------------------

std::string s_path;
bool s_open = false;
bool s_vertical = true;
Answer s_shown;  // the page on screen
bool s_status_stale = false;  // its status bar on screen out of date (PollStatus())
int s_turns = 0;
StatusDrawer s_status = nullptr;
Overlay s_overlay = nullptr;
epub::TextSettings s_settings;                  // the text settings (one set for every book)
epub::TextSettings::StatusPlace s_place = epub::TextSettings::StatusPlace::Bottom;  // the status bar's
std::vector<text_font::FontFamily> s_families;  // the card's /fonts/, by family

// The card's fonts, grouped (font_catalog.h).
void ScanFonts() {
    std::vector<std::string> names;
    if (DIR* d = opendir(METALIO_SD_MOUNT_POINT "/fonts")) {
        while (dirent* e = readdir(d)) names.push_back(e->d_name);
        closedir(d);
    }
    s_families = text_font::GroupFonts(names);
    ESP_LOGI(TAG, "fonts on the card: %d files, %d families", static_cast<int>(names.size()),
             static_cast<int>(s_families.size()));
    // The panel's font value is a uint8_t: the families after the first
    // kMaxFonts (by label) are not offered.
    if (s_families.size() > static_cast<size_t>(ui::TextPanel::kMaxFonts)) {
        ESP_LOGW(TAG, "fonts: %d families dropped (at most %d)",
                 static_cast<int>(s_families.size()) - ui::TextPanel::kMaxFonts, ui::TextPanel::kMaxFonts);
        s_families.resize(ui::TextPanel::kMaxFonts);
    }
}

// The family the settings name, else the first of kFamilyOrder on the card, else any.
const text_font::FontFamily* ChosenFamily() {
    if (const auto* f = text_font::FindFamily(s_families, s_settings.family)) return f;
    for (const char* name : kFamilyOrder) {
        if (const auto* f = text_font::FindFamily(s_families, name)) return f;
    }
    return s_families.empty() ? nullptr : &s_families.front();
}

// The font files (full paths) for the settings into `r`.
void PickFonts(Request* r) {
    r->regular.clear();
    r->bold.clear();
    r->fallback.clear();
    const text_font::FontFamily* family = ChosenFamily();
    if (!family) return;
    std::string regular, bold;
    text_font::PickFiles(*family, s_settings.weight, &regular, &bold);
    const std::string dir = kFontsDir;
    if (!regular.empty()) r->regular = dir + regular;
    if (!bold.empty()) r->bold = dir + bold;
    for (const char* name : kFallbackOrder) {
        const auto* f = text_font::FindFamily(s_families, name);
        if (!f || f == family) continue;
        std::string fr, fb;
        text_font::PickFiles(*f, 1, &fr, &fb);
        if (!fr.empty()) {
            r->fallback = dir + fr;
            break;
        }
    }
}

// The status line's values of a page, for the app's status bar.
PageStatus StatusOf(const Answer& a) {
    PageStatus st;
    st.page = a.page;
    st.page_count = a.page_count;
    st.chapter = a.chapter;
    st.chapter_count = a.chapter_count;
    st.permille = a.permille;
    st.title = s_info.title.c_str();
    st.vertical = a.vertical;
    return st;
}

// The page of answer `a` into the framebuffer: the frame, the status bar,
// the overlay (a panel or the slider over it).
bool Compose(const Answer& a) {
    if (a.slot < 0 || a.slot >= kSlots) return false;
    uint8_t* fb = epd_hl_get_framebuffer(MetalioEpd_Hl());
    std::memcpy(fb, s_slots[a.slot].frame, viewer::FrameBytes());
    if (s_status) s_status(fb, StatusOf(a), s_path.c_str());
    if (s_overlay) s_overlay(fb);
    return true;
}

void Busy(bool on);

// Send a request and wait for its answer (a note on the screen when it takes long).
bool Ask(Request r, Answer* out, bool note_when_slow) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    r.seq = ++s_seq;
    s_req = r;
    s_pending = true;
    s_notice_seen = s_notice_gen;  // the notices before it: of the pages before it
    xSemaphoreGive(s_lock);
    xTaskNotifyGive(s_task);
    const int64_t t0 = NowUs();
    bool noted = false;
    for (;;) {
        if (xSemaphoreTake(s_done, pdMS_TO_TICKS(100)) == pdTRUE) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            const bool mine = s_answer.seq == r.seq;
            if (mine) *out = s_answer;
            xSemaphoreGive(s_lock);
            if (mine) break;
        }
        const int64_t waited = NowUs() - t0;
        if (note_when_slow && !noted && waited > kBusyNoteUs) {
            noted = true;
            Busy(true);
        }
        if (waited > kGiveUpUs) {
            ESP_LOGE(TAG, "no answer in %lld s", static_cast<long long>(waited / 1000000));
            return false;
        }
    }
    ESP_LOGI(TAG, "request %d answered in %lld ms", r.seq, static_cast<long long>((NowUs() - t0) / 1000));
    return true;
}

// A small box at the screen's centre: "読み込み中" (DU), over what is on it.
void Busy(bool on) {
    if (!on) return;
    ui::Canvas canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
    const ui::Rect box{EPD_LOGICAL_W / 2 - 150, EPD_LOGICAL_H / 2 - 40, 300, 80};
    canvas.FillRoundRect(box, 12, 15);
    canvas.StrokeRoundRect(box, 12, 3, 0);
    canvas.DrawTextIn(box, "読み込み中…", 0);
    viewer::ShowArea(box.x, box.y, box.w, box.h, viewer::Refresh::Du);
}

bool Show(const Answer& a, viewer::Refresh refresh) {
    const int64_t t0 = NowUs();
    if (!Compose(a)) return false;
    const int64_t t1 = NowUs();
    int update_ms = 0;
    // Pages with the full waveform (48 phases). The trimmed one (37 phases,
    // about 130 ms less) was tried on the device: text sits in
    // the same places on every page, and those places slowly went dark
    // (docs/epub-ja.md 7.6).
    const viewer::WaveformSet waveforms = viewer::WaveformSet::Full;
    viewer::ShowFrame(nullptr, &update_ms, refresh, waveforms);
    ESP_LOGI(TAG,
             "shown %d.%d (%d/%s in the chapter, char %d, chapter %d/%d, %d.%d%%): compose %lld ms, %s/%s %d ms "
             "(power on %d)",
             a.spine, a.page, a.page + 1, a.page_count > 0 ? std::to_string(a.page_count).c_str() : "?", a.first_char,
             a.chapter, a.chapter_count, a.permille / 10, a.permille % 10, static_cast<long long>((t1 - t0) / 1000),
             viewer::RefreshName(refresh), viewer::WaveformSetName(waveforms), update_ms, viewer::LastPowerOnMs());
    s_shown = a;
    s_status_stale = false;
    return true;
}

void StopWorker() {
    if (!s_task) {
        EndWatch();
        return;
    }
    Answer a;
    Ask(Request{Kind::Quit, 0, 0, 0, 0, {}}, &a, false);
    vTaskDeleteWithCaps(s_task);
    s_task = nullptr;
    for (Slot& s : s_slots) {
        heap_caps_free(s.frame);
        s = Slot{};
    }
    LogMemory("after the book closed");
    EndWatch();
}

}  // namespace

void MessageDraw(uint8_t* frame, const char* title, const char* detail) {
    ui::Canvas canvas(frame, epd_width(), epd_height());
    canvas.Fill(15);
    canvas.DrawTextIn({24, 420, 636, 60}, title, 0, ui::Align::Center, ui_font::Size::Large, ui_font::Weight::Bold);
    // Centred; a line wider than the box goes on in more lines.
    canvas.DrawTextWrapped({24, 500, 636, 120}, detail, 0, ui_font::Size::Small);
}

void SetStatusDrawer(StatusDrawer drawer) {
    s_status = drawer;
}

void SetOverlay(Overlay overlay) {
    s_overlay = overlay;
}

bool ComposeCurrent() {
    return s_open && Compose(s_shown);
}

namespace {
StatusNumbers NumbersOf(const Answer& a) {
    StatusNumbers n;
    n.spine = a.spine;
    n.page = a.page;
    n.page_count = a.page_count;
    n.first_char = a.first_char;
    n.chapter = a.chapter;
    n.chapter_count = a.chapter_count;
    n.permille = a.permille;
    return n;
}
}  // namespace

bool PollStatus() {
    if (!s_open) return false;
    Answer n;
    bool got = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_notice_seen != s_notice_gen) {
        n = s_notice;
        s_notice_seen = s_notice_gen;
        got = true;
    }
    xSemaphoreGive(s_lock);
    if (got) {
        StatusNumbers shown = NumbersOf(s_shown);
        if (ApplyStatusNotice(&shown, NumbersOf(n))) {
            s_shown.page_count = shown.page_count;
            s_shown.first_char = shown.first_char;
            s_shown.chapter = shown.chapter;
            s_shown.chapter_count = shown.chapter_count;
            s_shown.permille = shown.permille;
            s_status_stale = true;
        }
    }
    return s_status_stale;
}

PageStatus ShownStatus() {
    return StatusOf(s_shown);
}

bool DrawStatus() {
    if (!s_open || !s_status) return false;
    s_status(epd_hl_get_framebuffer(MetalioEpd_Hl()), StatusOf(s_shown), s_path.c_str());
    s_status_stale = false;
    return true;
}

const epub::TextSettings& Settings() {
    return s_settings;
}

ui::TextPanel::Model PanelModel() {
    ui::TextPanel::Model m;
    m.settings = s_settings;
    m.font = -1;
    const text_font::FontFamily* chosen = ChosenFamily();
    for (size_t i = 0; i < s_families.size(); ++i) {
        m.fonts.push_back(s_families[i].label);
        if (&s_families[i] == chosen) m.font = static_cast<int>(i);
    }
    for (int w = 0; w < 3; ++w) m.weights[w] = chosen && text_font::HasWeightSetting(*chosen, w);
    if (chosen && !m.weights[1]) m.weights[1] = true;  // 標準: the family's nearest (PickFiles())
    return m;
}

bool ApplySetting(epub::TextField field, uint8_t value) {
    if (!s_open) return false;
    const int64_t t0 = NowUs();
    epub::TextSettings next = s_settings;
    if (field == epub::TextField::Font) {
        if (value >= s_families.size()) return false;
        next.family = s_families[value].name;
        if (!text_font::HasWeightSetting(s_families[value], next.weight)) next.weight = 1;  // 標準
    } else {
        next.Set(field, value);
    }
    if (next == s_settings) return false;
    s_settings = next;
    const bool saved = s_settings.Save(kSettingsFile);
    Request r;
    r.kind = Kind::Settings;
    r.settings = s_settings;
    r.place = s_place;
    r.reopen_fonts = field == epub::TextField::Font || field == epub::TextField::Weight;
    r.relayout = epub::TextSettings::NeedsLayout(field);
    if (r.reopen_fonts) PickFonts(&r);
    Answer a;
    const bool ok = Ask(r, &a, true) && a.ok;
    const int64_t t1 = NowUs();
    if (ok) {
        s_vertical = a.vertical;
        Show(a, viewer::Refresh::Gl16);
    }
    ESP_LOGI(TAG, "setting %s = %s%s: answered in %lld ms, shown in %lld ms%s", epub::TextSettings::FieldLabel(field),
             field == epub::TextField::Font ? s_settings.family.c_str()
                                            : epub::TextSettings::ValueLabel(field, s_settings.Get(field)),
             saved ? "" : " (not saved)", static_cast<long long>((t1 - t0) / 1000),
             static_cast<long long>((NowUs() - t1) / 1000), ok ? "" : " (failed)");
    return ok;
}

int Permille() {
    return s_shown.permille;
}

std::string TitleAtPermille(int permille) {
    int spine = 0, within = 0;
    s_info.map.FromPermille(permille, &spine, &within);
    if (s_info.toc.empty()) return "章 " + std::to_string(spine + 1);
    int found = -1;
    for (size_t i = 0; i < s_info.toc_spine.size(); ++i) {
        if (s_info.toc_spine[i] >= 0 && s_info.toc_spine[i] <= spine) found = static_cast<int>(i);
    }
    return found >= 0 ? s_info.toc[found].title : std::string();
}

void TocEntries(std::vector<ui::TocList::Entry>* entries, int* current) {
    entries->clear();
    if (!s_info.toc.empty()) {
        *entries = s_info.toc;
        *current = s_shown.chapter - 1;
        return;
    }
    // No table of contents: the spine items by number.
    for (int i = 0; i < s_info.spine_count; ++i) entries->push_back({"章 " + std::to_string(i + 1), 0});
    *current = s_shown.spine;
}

namespace {

bool Jump(Request r, const char* what) {
    if (!s_open) return false;
    const int64_t t0 = NowUs();
    Answer a;
    if (!Ask(r, &a, true) || !a.ok || a.at_end) {
        ESP_LOGW(TAG, "%s: no page", what);
        Redraw(viewer::Refresh::Gl16);
        return false;
    }
    ESP_LOGI(TAG, "%s: ready in %lld ms", what, static_cast<long long>((NowUs() - t0) / 1000));
    ++s_turns;
    Show(a, viewer::Refresh::Gl16);
    return true;
}

}  // namespace

bool GotoPermille(int permille) {
    Request r;
    r.kind = Kind::Goto;
    s_info.map.FromPermille(permille, &r.spine, &r.within);
    return Jump(r, "slider jump");
}

bool GotoToc(int index) {
    Request r;
    r.kind = Kind::Goto;
    if (s_info.toc.empty()) {
        r.spine = index;  // the spine items by number
    } else {
        if (index < 0 || index >= static_cast<int>(s_info.toc.size()) || s_info.toc_spine[index] < 0) return false;
        r.spine = s_info.toc_spine[index];
        r.fragment = s_info.toc_fragment[index];
    }
    r.target = true;
    return Jump(r, "table of contents jump");
}

bool BookVertical() {
    return s_vertical;
}

OpenResult Open(const std::string& path, std::string* message, const QuietOpen* quiet) {
    if (s_open) Close();
    // The book's C libraries (expat, miniz) take PSRAM; the internal RAM's
    // lowest point is watched from here (LogMemory()).
    epub::MemoryHooks hooks;
    hooks.alloc = PsAlloc;
    hooks.realloc = PsRealloc;
    hooks.free = PsFree;
    hooks.can_alloc = PsCanAlloc;
    epub::SetMemoryHooks(hooks);
    StartWatch();
    LogMemory("before the book");
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < kMinPsram) {
        EndWatch();
        *message = "メモリーが足りません";
        return OpenResult::NoMemory;
    }
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_done) s_done = xSemaphoreCreateBinary();
    for (Slot& s : s_slots) {
        s = Slot{};
        s.frame = static_cast<uint8_t*>(heap_caps_malloc(viewer::FrameBytes(), MALLOC_CAP_SPIRAM));
        if (!s.frame) {
            for (Slot& t : s_slots) {
                heap_caps_free(t.frame);
                t = Slot{};
            }
            *message = "メモリーが足りません";
            EndWatch();
            return OpenResult::NoMemory;
        }
    }
    s_pending = false;
    while (xSemaphoreTake(s_done, 0) == pdTRUE) {
    }
    // Core 0 (core 1 has the SIMD task), as the vendor's font task; the stack in PSRAM.
    if (xTaskCreatePinnedToCoreWithCaps(Worker, "epub", kStackBytes, nullptr, kWorkerPriority, &s_task, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_task = nullptr;
        for (Slot& s : s_slots) {
            heap_caps_free(s.frame);
            s = Slot{};
        }
        *message = "作業のタスクを作れません";
        EndWatch();
        return OpenResult::NoTask;
    }
    const int64_t t0 = NowUs();
    if (!s_settings.Load(kSettingsFile)) s_settings = epub::TextSettings();
    ScanFonts();
    Answer a;
    Request r;
    r.kind = Kind::Open;
    r.place = s_place;
    r.path = path;
    r.settings = s_settings;
    PickFonts(&r);
    if (!Ask(r, &a, false) || !a.ok) {
        *message = a.message.empty() ? "本を開けません" : a.message;
        const OpenResult res = a.ok ? OpenResult::BadBook : a.open;
        StopWorker();
        return res == OpenResult::Ok ? OpenResult::BadBook : res;
    }
    s_path = path;
    s_open = true;
    s_vertical = a.vertical;
    s_turns = 0;
    // Where it was left.
    epub::Position pos;
    epub::PositionFile(kPositionsFile).Load(path, &pos);
    ESP_LOGI(TAG, "opening at spine %d, char %d", pos.spine, pos.chr);
    Request g;
    g.kind = Kind::Goto;
    g.spine = pos.spine;
    g.chr = pos.chr;
    // Quiet (a light sleep's wake): no note over the kept page.
    if (!Ask(g, &a, quiet == nullptr) || !a.ok || a.slot < 0) {
        *message = a.message.empty() ? "ページを組めません" : a.message;
        // Not opened: its saved place is kept as it was (no SavePosition()).
        s_open = false;
        StopWorker();
        s_path.clear();
        s_shown = Answer{};
        return a.open == OpenResult::NoPage ? OpenResult::NoPage : OpenResult::BadBook;
    }
    ESP_LOGI(TAG, "first page ready in %lld ms from the open", static_cast<long long>((NowUs() - t0) / 1000));
    if (quiet != nullptr && a.slot >= 0 && a.slot < kSlots &&
        esp_rom_crc32_le(0, s_slots[a.slot].frame, viewer::FrameBytes()) == quiet->page_crc) {
        // The page on the panel already: into the framebuffer only (the
        // caller updates the status bar's band).
        Compose(a);
        s_shown = a;
        s_status_stale = false;
        if (quiet->same != nullptr) *quiet->same = true;
        ESP_LOGI(TAG, "first page: the kept one (no update)");
    } else {
        if (quiet != nullptr && quiet->same != nullptr) *quiet->same = false;
        if (quiet != nullptr) ESP_LOGW(TAG, "first page differs from the kept one: shown again");
        Show(a, viewer::Refresh::Gc16);
    }
    LogMemory("first page shown");
    return OpenResult::Ok;
}

uint32_t ShownPageCrc() {
    if (!s_open || s_shown.slot < 0 || s_shown.slot >= kSlots) return 0;
    return esp_rom_crc32_le(0, s_slots[s_shown.slot].frame, viewer::FrameBytes());
}

const char* PositionsFile() {
    return kPositionsFile;
}

bool IsOpen() {
    return s_open;
}

const std::string& BookPath() {
    return s_path;
}

bool Vertical() {
    return s_vertical;
}

bool Turn(int delta) {
    if (!s_open) return false;
    const int64_t t0 = NowUs();
    Request r;
    r.kind = Kind::Step;
    r.delta = delta > 0 ? +1 : -1;
    Answer a;
    if (!Ask(r, &a, true) || !a.ok) {
        ESP_LOGW(TAG, "turn failed: %s", a.message.c_str());
        Redraw(viewer::Refresh::Gl16);  // the busy note away
        return false;
    }
    if (a.at_end) {
        ESP_LOGI(TAG, "turn %+d: the book's %s", delta, delta > 0 ? "end" : "start");
        return false;
    }
    ++s_turns;
    const bool clean = s_turns % kGc16Every == 0;
    ESP_LOGI(TAG, "turn %+d: ready in %lld ms", delta, static_cast<long long>((NowUs() - t0) / 1000));
    Show(a, clean ? viewer::Refresh::Gc16 : viewer::Refresh::Gl16);
    if (s_turns % kSaveEvery == 0) SavePosition();
    return true;
}

bool SetStatusPlace(epub::TextSettings::StatusPlace place) {
    if (place == s_place) return false;
    s_place = place;
    if (!s_open) return false;
    // The text area moves with the bar (TextSettings::Params()): laid out
    // again at the same place; shown by the caller (Redraw()).
    Request r;
    r.kind = Kind::Settings;
    r.settings = s_settings;
    r.place = s_place;
    r.relayout = true;
    Answer a;
    if (!Ask(r, &a, true) || !a.ok) return false;
    s_vertical = a.vertical;
    s_shown = a;
    s_status_stale = false;
    ESP_LOGI(TAG, "status bar moved: laid out again");
    return true;
}

bool Redraw(viewer::Refresh refresh) {
    if (!s_open) return false;
    // The slot of the page on screen is the main task's until the next answer.
    return Show(s_shown, refresh);
}

bool SavePosition() {
    if (!s_open) return false;
    epub::Position pos;
    pos.spine = s_shown.spine;
    pos.chr = s_shown.first_char;
    // For the bookshelf and the home screen (stage E4): the share, the chapter.
    // The book's last page: all of it read.
    pos.permille = std::clamp(s_shown.permille, 0, 1000);
    if (s_shown.spine == s_info.spine_count - 1 && s_shown.page_count > 0 && s_shown.page + 1 >= s_shown.page_count) {
        pos.permille = 1000;
    }
    pos.chapter = std::max(s_shown.chapter, 0);
    pos.chapter_count = std::max(s_shown.chapter_count, pos.chapter);
    const bool ok = epub::PositionFile(kPositionsFile).Save(s_path, pos);
    ESP_LOGI(TAG, "place saved: spine %d, char %d (%d.%d%%, chapter %d/%d)%s", pos.spine, pos.chr, pos.permille / 10,
             pos.permille % 10, pos.chapter, pos.chapter_count, ok ? "" : " (failed)");
    return ok;
}

void Close() {
    if (!s_open) {
        StopWorker();
        return;
    }
    SavePosition();
    s_open = false;
    StopWorker();
    s_path.clear();
    s_shown = Answer{};
}

}  // namespace epub_view
