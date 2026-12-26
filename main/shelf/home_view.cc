/**
 * @file home_view.cc
 * @brief The home screen (see home_view.h).
 */

#include "home_view.h"

#include "battery_icon.h"
#include "library.h"
#include "text_cover.h"
#include "thumbs.h"
#include "ui_font.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>

namespace shelf {

namespace {

constexpr int kScreenW = 684;
constexpr int kScreenH = 1216;
constexpr int kHeaderH = 64;
constexpr int kSplit = 746;      // the bottom frame's top line
constexpr int kHeadingH = 44;    // "最近読んだ本" and the page
constexpr int kDotsH = 28;
constexpr int kSmallW = HomeView::kSmallW;
constexpr int kSmallH = HomeView::kSmallH;
constexpr int kSmallBytes = kSmallW * kSmallH / 2;
constexpr int kBorder = 2;
constexpr int kShadow = 4;
constexpr int kSelect = 5;       // the selected cover's frame, drawn kSelectOut px outside the 2 px one
constexpr int kSelectOut = 3;
constexpr int kBarGap = 6;
constexpr int kSmallBarH = 4;
constexpr int kInfoX = 342 + 8;  // the top frame's right side
constexpr int kInfoW = kScreenW - 16 - kInfoX;
constexpr int kTitleLines = 5;
constexpr int kLine = 32;        // the small font's line
constexpr int kShowButtonH = 52;
constexpr int kDot = 10;
constexpr int kDotStep = 22;
constexpr uint8_t kBlack = 0;
constexpr uint8_t kMuted = 7;
constexpr uint8_t kShadowLevel = 9;
constexpr uint8_t kBarEmpty = 12;
constexpr uint8_t kWhite = 15;
constexpr ui_font::Size kSmall = ui_font::Size::Small;
constexpr ui_font::Size kLarge = ui_font::Size::Large;

constexpr int kGridTop = kSplit + 2 + kHeadingH;
constexpr int kRowH = (kScreenH - kDotsH - kGridTop) / HomeView::kRows;
constexpr int kCellW = kScreenW / HomeView::kCols;
constexpr int kGridMargin = (kScreenW - kCellW * HomeView::kCols) / 2;
constexpr int kContentH = kSmallH + 2 * kBorder + kBarGap + kSmallBarH;

using PartList = std::vector<std::pair<std::string, ui::Rect>>;

void Add(PartList* parts, const std::string& what, const ui::Rect& r) {
    if (parts != nullptr) parts->push_back({what, r});
}

// One UTF-8 character's length at s[i].
size_t CharLen(const std::string& s, size_t i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
}

// The end cut with "…" (a folder's name, as the bookshelf's).
std::string FitEnd(const std::string& text, int max_w) {
    if (ui_font::TextWidth(text.c_str(), kSmall) <= max_w) return text;
    std::string s = text;
    while (!s.empty()) {
        // One UTF-8 character less each turn: its continuation bytes, then its lead.
        unsigned char last;
        do {
            last = static_cast<unsigned char>(s.back());
            s.pop_back();
        } while (!s.empty() && (last & 0xC0) == 0x80);
        const std::string t = s + "…";
        if (ui_font::TextWidth(t.c_str(), kSmall) <= max_w) return t;
    }
    return "…";
}

// Lines of at most `w` px, broken at any character (as the bookshelf's
// titles), at most `max_lines`: a longer title is cut in the middle first
// (its end is the volume).
std::vector<std::string> WrapTitle(const std::string& title, int w, int max_lines) {
    std::string text = title;
    for (int budget = w * max_lines;; budget -= w / 4) {
        std::vector<std::string> lines;
        std::string line;
        for (size_t i = 0; i < text.size();) {
            const size_t n = std::min(CharLen(text, i), text.size() - i);
            const std::string next = line + text.substr(i, n);
            if (!line.empty() && ui_font::TextWidth(next.c_str(), kSmall) > w) {
                lines.push_back(line);
                line = text.substr(i, n);
            } else {
                line = next;
            }
            i += n;
        }
        if (!line.empty()) lines.push_back(line);
        if (static_cast<int>(lines.size()) <= max_lines || budget <= w) {
            if (static_cast<int>(lines.size()) > max_lines) lines.resize(max_lines);
            return lines;
        }
        text = ui::FitTextMiddle(title, budget, kSmall);
    }
}

void DrawFrame(ui::Canvas& c, const ui::Rect& cover) {
    const ui::Rect frame{cover.x - kBorder, cover.y - kBorder, cover.w + 2 * kBorder, cover.h + 2 * kBorder};
    c.FillRect({frame.x + kShadow, frame.y + kShadow, frame.w, frame.h}, kShadowLevel);
    c.FillRect(frame, kWhite);
    c.StrokeRect(frame, kBorder, kBlack);
}

uint8_t* Alloc(size_t bytes) {
    return static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
}

bool CardThumb(const std::string& book, uint8_t* packed) {
    return LoadThumb(book, packed);
}

bool CardCover(const std::string& book, uint8_t* packed) {
    return LoadCover(book, packed);
}

int MsSince(int64_t t0) {
    return static_cast<int>((esp_timer_get_time() - t0) / 1000);
}

// The title shown: an EPUB's own (the index's), else the file name's.
std::string TitleOf(const HomeView::Book& b) {
    return b.epub && !b.title.empty() ? b.title : BookTitle(b.path);
}

} // namespace

std::string HomeFolderName(const std::string& book, const std::string& root) {
    const size_t slash = book.rfind('/');
    if (slash == std::string::npos) return "";
    const std::string dir = book.substr(0, slash);
    std::string top = root;
    while (top.size() > 1 && top.back() == '/') top.pop_back();
    if (dir == top) return ""; // the bookshelf's top folder: no name
    return dir.substr(dir.rfind('/') + 1);
}

HomeView::~HomeView() {
    ForgetPictures();
}

void HomeView::ForgetPictures() {
    DropPrepared();
    ++gen_;
    for (Small& sm : smalls_) heap_caps_free(sm.packed);
    smalls_.clear();
    heap_caps_free(top_.packed);
    top_ = Top{};
}

// The small covers of the page shown and of its neighbours (the pages drawn
// ahead, 20.): 30 at most, about 10 KB each.
void HomeView::KeepPageOnly() const {
    const int center = KeepCenter();
    std::vector<std::string> page;
    for (int i = std::max(0, (center - 1) * kPerPage);
         i < static_cast<int>(books_.size()) && i < (center + 2) * kPerPage; ++i) {
        page.push_back(books_[i].path);
    }
    for (auto it = smalls_.begin(); it != smalls_.end();) {
        if (std::find(page.begin(), page.end(), it->path) == page.end()) {
            heap_caps_free(it->packed);
            it = smalls_.erase(it);
        } else {
            ++it;
        }
    }
}

const uint8_t* HomeView::SmallCover(const std::string& path) const {
    for (const Small& sm : smalls_) {
        if (sm.path == path) {
            ++stats_.thumbs_kept;
            return sm.packed;
        }
    }
    Small sm;
    sm.path = path;
    uint8_t* thumb = Alloc(kThumbBytes);
    const Loader thumb_loader = thumb_loader_ != nullptr ? thumb_loader_ : CardThumb;
    int64_t t = esp_timer_get_time();
    if (thumb != nullptr && thumb_loader(path, thumb)) {
        stats_.thumb_ms += MsSince(t);
        t = esp_timer_get_time();
        sm.packed = Alloc(kSmallBytes);
        if (sm.packed != nullptr) ShrinkPacked(thumb, kThumbW, kThumbH, sm.packed, kSmallW, kSmallH);
        stats_.shrink_ms += MsSince(t);
        ++stats_.thumbs_read;
    } else {
        stats_.thumb_ms += MsSince(t);
    }
    heap_caps_free(thumb);
    smalls_.push_back(sm);
    return sm.packed;
}

// The large cover; while there is none, the thumbnail stretched; else nothing.
bool HomeView::LoadTop(Top& top) const {
    if (top.packed == nullptr) top.packed = Alloc(kCoverBytes);
    if (top.packed == nullptr) return false;
    const Loader cover_loader = cover_loader_ != nullptr ? cover_loader_ : CardCover;
    if (cover_loader(top.path, top.packed)) {
        top.large = true;
        return true;
    }
    top.large = false;
    uint8_t* thumb = Alloc(kThumbBytes);
    const Loader thumb_loader = thumb_loader_ != nullptr ? thumb_loader_ : CardThumb;
    const bool ok = thumb != nullptr && thumb_loader(top.path, thumb);
    if (ok) StretchPacked(thumb, kThumbW, kThumbH, top.packed, kCoverW, kCoverH);
    heap_caps_free(thumb);
    if (!ok) {
        heap_caps_free(top.packed);
        top.packed = nullptr;
    }
    return ok;
}

const HomeView::Top& HomeView::TopPicture(const std::string& path) const {
    if (top_.path == path) {
        stats_.cover_kept = true;
        return top_;
    }
    const int64_t t = esp_timer_get_time();
    heap_caps_free(top_.packed);
    top_ = Top{};
    top_.path = path;
    LoadTop(top_);
    stats_.cover_ms += MsSince(t);
    return top_;
}

int HomeView::RefreshPictures() {
    int changed = 0;
    KeepPageOnly();
    const Loader thumb_loader = thumb_loader_ != nullptr ? thumb_loader_ : CardThumb;
    const std::vector<std::string> page = WantedThumbs(); // (the neighbours' kept ones: when drawn ahead again)
    for (Small& sm : smalls_) {
        if (sm.packed != nullptr || std::find(page.begin(), page.end(), sm.path) == page.end()) continue;
        uint8_t* thumb = Alloc(kThumbBytes);
        if (thumb != nullptr && thumb_loader(sm.path, thumb)) {
            sm.packed = Alloc(kSmallBytes);
            if (sm.packed != nullptr) {
                ShrinkPacked(thumb, kThumbW, kThumbH, sm.packed, kSmallW, kSmallH);
                changed |= kBottom;
            }
        }
        heap_caps_free(thumb);
    }
    const Book* sel = SelectedBook();
    if (sel != nullptr && top_.path == sel->path && !top_.large) {
        // A large cover made, or a thumbnail for one that had neither.
        const bool had = top_.packed != nullptr;
        Top next;
        next.path = top_.path;
        if (LoadTop(next) && (next.large || !had)) {
            heap_caps_free(top_.packed);
            top_ = next;
            changed |= kTop;
        } else {
            heap_caps_free(next.packed);
        }
    }
    return changed;
}

void HomeView::SetBooks(std::vector<Book> books, WhenGone gone) {
    ++gen_; // the pages drawn ahead are stale (their books, places, titles)
    ReleaseAdopted();
    const std::string selected = SelectedBook() != nullptr ? SelectedBook()->path : "";
    const int before = selected_;
    books_ = std::move(books);
    const int count = static_cast<int>(books_.size());
    selected_ = gone == WhenGone::SamePlace ? std::clamp(before, 0, std::max(count - 1, 0)) : 0;
    for (int i = 0; i < count; ++i) {
        if (books_[i].path == selected) selected_ = i;
    }
}

const HomeView::Book* HomeView::SelectedBook() const {
    return selected_ >= 0 && selected_ < static_cast<int>(books_.size()) ? &books_[selected_] : nullptr;
}

bool HomeView::Select(int index) {
    if (index < 0 || index >= static_cast<int>(books_.size()) || index == selected_) return false;
    selected_ = index;
    return true;
}

int HomeView::PageCount() const {
    return std::max(1, (static_cast<int>(books_.size()) + kPerPage - 1) / kPerPage);
}

bool HomeView::Turn(int delta) {
    const int page = std::clamp(Page() + delta, 0, PageCount() - 1);
    if (page == Page()) return false;
    const int64_t t0 = esp_timer_get_time();
    ReleaseAdopted();
    last_delta_ = page > Page() ? 1 : -1;
    selected_ = page * kPerPage;
    ahead_stats_ = AheadStats{};
    for (int i = 0; i < 2; ++i) {
        Prep& prep = prep_[i];
        if (prep.page != page || prep.gen != gen_ || prep.frame == nullptr) continue;
        // What is left of it, now (from the steps' kept pictures: as drawn at once).
        int steps = 0;
        while (!PrepDone(prep) && StepPrep(prep)) ++steps;
        if (!PrepDone(prep)) break;
        adopted_ = i;
        ahead_stats_.ahead = steps == 0 ? Ahead::Ready : Ahead::Finished;
        ahead_stats_.finished = steps;
        ahead_stats_.finish_ms = MsSince(t0);
        break;
    }
    if (adopted_ < 0) DropMissingSmalls(page); // drawn at once: as before, those read again
    return true;
}

// ---- Pages drawn ahead (docs/home-ja.md) ----

static_assert(HomeView::kFrameBytes == static_cast<size_t>(kScreenH) / 2 * kScreenW, "a portrait frame, 4 bpp");

// Small covers of `page` kept without a picture: read again when next drawn
// (a neighbour's are kept while another page is shown, and only the shown
// page's are tried again by RefreshPictures()).
void HomeView::DropMissingSmalls(int page) const {
    const int first = page * kPerPage;
    const int n = PageBooks(page);
    for (auto it = smalls_.begin(); it != smalls_.end();) {
        bool on_page = false;
        for (int i = first; i < first + n; ++i) on_page = on_page || books_[i].path == it->path;
        if (it->packed == nullptr && on_page) {
            it = smalls_.erase(it);
        } else {
            ++it;
        }
    }
}

int HomeView::PageBooks(int page) const {
    if (page < 0) return 0;
    const int first = page * kPerPage;
    return std::clamp(static_cast<int>(books_.size()) - first, 0, kPerPage);
}

bool HomeView::PrepDone(const Prep& prep) const {
    return prep.page >= 0 && prep.step > PageBooks(prep.page) + 2;
}

void HomeView::ResetPrep(Prep& prep, int page) {
    heap_caps_free(prep.top.packed);
    prep.top = Top{};
    prep.page = page;
    prep.gen = gen_;
    prep.step = 0;
    prep.steps = 0;
    prep.busy_us = 0;
    prep.started_us = 0;
    prep.read = 0;
}

// The steps, as DrawTop() and DrawBottom() would draw the page with its
// first book selected: its small covers read into the kept ones (one a
// step), its top picture read into the slot's own, then the drawing from
// them. Done with the page and the top picture swapped in for the time
// of the step; what is shown stays as it is.
bool HomeView::StepPrep(Prep& prep) {
    const int n = PageBooks(prep.page);
    if (prep.page < 0 || prep.step > n + 2) return false;
    if (prep.frame == nullptr) {
        prep.frame = Alloc(kFrameBytes);
        if (prep.frame == nullptr) return false;
    }
    const int64_t t0 = esp_timer_get_time();
    if (prep.steps == 0) prep.started_us = t0;
    const DrawStats saved_stats = stats_;
    const int saved = selected_;
    const int first = prep.page * kPerPage;
    keep_center_ = Page();
    if (prep.step == 0) {
        DropMissingSmalls(prep.page); // (one may have come since)
    } else if (prep.step <= n) {
        const std::string& path = books_[first + prep.step - 1].path;
        const int read_before = stats_.thumbs_read;
        SmallCover(path);
        prep.read += stats_.thumbs_read - read_before;
    } else {
        selected_ = first;
        std::swap(top_, prep.top);
        if (prep.step == n + 1) {
            TopPicture(books_[first].path);
        } else {
            ui::Canvas canvas(prep.frame, kScreenH, kScreenW);
            Render(&canvas, kTop | kBottom, nullptr);
        }
        std::swap(top_, prep.top);
        selected_ = saved;
    }
    keep_center_ = -1;
    stats_ = saved_stats;
    ++prep.step;
    ++prep.steps;
    prep.busy_us += esp_timer_get_time() - t0;
    return true;
}

void HomeView::ReleaseAdopted() {
    if (adopted_ >= 0) prep_[adopted_].page = -1;
    adopted_ = -1;
}

bool HomeView::PrepareStep() {
    ReleaseAdopted();
    const int targets[2] = {Page() + last_delta_, Page() - last_delta_};
    for (const int target : targets) {
        if (PageBooks(target) == 0) continue;
        Prep* prep = nullptr;
        for (Prep& p : prep_) {
            if (p.page == target && p.gen == gen_) prep = &p;
        }
        if (prep == nullptr) {
            for (Prep& p : prep_) {
                const bool wanted = p.page >= 0 && p.gen == gen_ && (p.page == targets[0] || p.page == targets[1]);
                if (!wanted) {
                    prep = &p;
                    break;
                }
            }
            if (prep == nullptr) continue;
            ResetPrep(*prep, target);
        }
        if (PrepDone(*prep)) continue;
        const bool stepped = StepPrep(*prep);
        if (stepped && PrepDone(*prep)) {
            ESP_LOGI("home", "ahead: page %d/%d drawn (%d steps %d ms, over %d ms | small covers %d read, large cover %s)",
                     prep->page + 1, PageCount(), prep->steps, static_cast<int>(prep->busy_us / 1000),
                     static_cast<int>((esp_timer_get_time() - prep->started_us) / 1000), prep->read,
                     prep->top.packed == nullptr ? "none" : prep->top.large ? "read" : "stretched");
        }
        return stepped;
    }
    return false;
}

void HomeView::DropPrepared() {
    for (Prep& p : prep_) {
        heap_caps_free(p.frame);
        p.frame = nullptr;
        ResetPrep(p, -1);
    }
    adopted_ = -1;
}

bool HomeView::TakePrepared(uint8_t* frame) {
    if (adopted_ < 0) return false;
    Prep& prep = prep_[adopted_];
    adopted_ = -1;
    const bool ok = prep.gen == gen_ && prep.page == Page() && prep.frame != nullptr && PrepDone(prep);
    prep.page = -1;
    if (!ok) return false;
    const int64_t t0 = esp_timer_get_time();
    // Portrait (x, y) is native (y, 683 - x): a portrait row band is the same
    // bytes of every native row. Below the header: bytes kHeaderH / 2 on.
    constexpr size_t kRow = static_cast<size_t>(kScreenH) / 2;
    constexpr size_t kFrom = kHeaderH / 2;
    for (int r = 0; r < kScreenW; ++r) {
        std::memcpy(frame + r * kRow + kFrom, prep.frame + r * kRow + kFrom, kRow - kFrom);
    }
    // Its top picture is the selected book's now.
    std::swap(top_, prep.top);
    heap_caps_free(prep.top.packed);
    prep.top = Top{};
    ahead_stats_.copy_ms = MsSince(t0);
    return true;
}

int HomeView::MissingPictures() const {
    int missing = 0;
    for (const std::string& path : WantedThumbs()) {
        bool kept = false;
        for (const Small& sm : smalls_) {
            if (sm.path == path) {
                kept = true;
                missing += sm.packed == nullptr ? 1 : 0;
            }
        }
        if (!kept) ++missing;
    }
    const Book* sel = SelectedBook();
    if (sel != nullptr && (top_.path != sel->path || top_.packed == nullptr)) ++missing;
    return missing;
}

ui::Rect HomeView::HeaderRect() const {
    return {0, 0, kScreenW, kHeaderH};
}

ui::Rect HomeView::TopRect() const {
    return {0, kHeaderH, kScreenW, kSplit - kHeaderH};
}

ui::Rect HomeView::BottomRect() const {
    return {0, kSplit, kScreenW, kScreenH - kSplit};
}

ui::Rect HomeView::ShelfButtonRect() const {
    int right = kScreenW - 16 - ui::BatteryStatusWidth(charging_) - 16;
    if (hour_ >= 0 && minute_ >= 0) right -= ui_font::TextWidth("21:05", kSmall) + 24;
    const int w = ui_font::TextWidth("本棚", kSmall) + 36;
    return {right - w, 12, w, 40};
}

// "書籍" (the EPUB bookshelf, stage E4) left of "本棚", the same kind of button.
ui::Rect HomeView::BooksButtonRect() const {
    const ui::Rect shelf = ShelfButtonRect();
    const int w = ui_font::TextWidth("書籍", kSmall) + 36;
    return {shelf.x - 16 - w, shelf.y, w, shelf.h};
}

ui::Rect HomeView::CoverRect() const {
    return {(342 - kCoverW) / 2, kHeaderH + (kSplit - kHeaderH - kCoverH) / 2, kCoverW, kCoverH};
}

ui::Rect HomeView::ShowButtonRect() const {
    const ui::Rect cover = CoverRect();
    return {kInfoX, cover.y + cover.h - kShowButtonH, kInfoW, kShowButtonH};
}

ui::Rect HomeView::ThumbRect(int index) const {
    const int i = index % kPerPage;
    const int col = i % kCols, row = i / kCols;
    const ui::Rect cell{kGridMargin + col * kCellW, kGridTop + row * kRowH, kCellW, kRowH};
    return {cell.x + (cell.w - kSmallW) / 2, cell.y + (kRowH - kContentH) / 2 + kBorder, kSmallW, kSmallH};
}

ui::Rect HomeView::CellArea(int index) const {
    const ui::Rect t = ThumbRect(index);
    const int out = kBorder + kSelectOut;
    return {t.x - out, t.y - out, t.w + 2 * out + kShadow, t.h + 2 * out + kBarGap + kSmallBarH + kShadow};
}

HomeView::Hit HomeView::HitTest(int x, int y) const {
    Hit hit;
    if (y < kHeaderH) {
        const ui::Rect b = ShelfButtonRect();
        // A finger's tap: a little around the button too.
        if (x >= b.x - 8 && x < b.x + b.w + 12) {
            hit.kind = HitKind::Shelf;
        } else if (books_button_) {
            const ui::Rect e = BooksButtonRect();
            if (x >= e.x - 12 && x < e.x + e.w + 8) hit.kind = HitKind::Books;
        }
        return hit;
    }
    if (books_.empty()) return hit;
    if (y < kSplit) {
        hit.kind = ShowButtonRect().Contains(x, y) ? HitKind::ShowInShelf : HitKind::Open;
        hit.index = selected_;
        return hit;
    }
    if (y < kGridTop || y >= kScreenH - kDotsH) return hit;
    const int col = std::clamp((x - kGridMargin) / kCellW, 0, kCols - 1);
    const int row = std::clamp((y - kGridTop) / kRowH, 0, kRows - 1);
    const int index = Page() * kPerPage + row * kCols + col;
    if (index < static_cast<int>(books_.size())) {
        hit.kind = HitKind::Book;
        hit.index = index;
    }
    return hit;
}

HomeView::Hit HomeView::TapTarget(int x, int y) const {
    Hit hit = HitTest(x, y);
    if (hit.kind == HitKind::Book && hit.index == selected_) hit.kind = HitKind::Open;
    return hit;
}

std::vector<std::string> HomeView::WantedThumbs() const {
    std::vector<std::string> books;
    const int first = Page() * kPerPage;
    for (int i = first; i < first + kPerPage && i < static_cast<int>(books_.size()); ++i) books.push_back(books_[i].path);
    return books;
}

std::vector<std::string> HomeView::Paths() const {
    std::vector<std::string> paths;
    for (const Book& b : books_) paths.push_back(b.path);
    return paths;
}

void HomeView::Draw(ui::Canvas& canvas) const {
    Render(&canvas, kHeader | kTop | kBottom, nullptr);
}

void HomeView::DrawCell(ui::Canvas& canvas, int index) const {
    if (index < Page() * kPerPage || index >= (Page() + 1) * kPerPage || index >= static_cast<int>(books_.size())) return;
    stats_ = DrawStats{};
    const int64_t t0 = esp_timer_get_time();
    canvas.FillRect(CellArea(index), kWhite);
    RenderCell(&canvas, nullptr, index);
    stats_.total_ms = MsSince(t0);
}

void HomeView::DrawHeader(ui::Canvas& canvas) const {
    Render(&canvas, kHeader, nullptr);
}

void HomeView::DrawTop(ui::Canvas& canvas) const {
    Render(&canvas, kTop, nullptr);
}

void HomeView::DrawBottom(ui::Canvas& canvas) const {
    Render(&canvas, kBottom, nullptr);
}

std::vector<std::pair<std::string, ui::Rect>> HomeView::Parts() const {
    PartList parts;
    Render(nullptr, kHeader | kTop | kBottom, &parts);
    return parts;
}

void HomeView::Render(ui::Canvas* canvas, int sections, PartList* parts) const {
    if (canvas != nullptr) stats_ = DrawStats{};
    const int64_t t0 = esp_timer_get_time();
    if ((sections & kHeader) != 0) RenderHeader(canvas, parts);
    if ((sections & kTop) != 0) RenderTop(canvas, parts);
    if ((sections & kBottom) != 0) RenderBottom(canvas, parts);
    if (canvas != nullptr) stats_.total_ms = MsSince(t0);
}

void HomeView::RenderHeader(ui::Canvas* c, PartList* parts) const {
    const ui::Rect band = HeaderRect();
    const int status_w = ui::BatteryStatusWidth(charging_);
    if (c != nullptr) {
        c->FillRect(band, kWhite);
        ui::DrawBatteryStatus(*c, kScreenW - 16, 0, kHeaderH, battery_, charging_);
    }
    Add(parts, "battery", {kScreenW - 16 - status_w, 0, status_w, kHeaderH - 2});
    if (hour_ >= 0 && minute_ >= 0) {
        char text[24];
        std::snprintf(text, sizeof(text), "%02d:%02d", hour_, minute_);
        const int w = ui_font::TextWidth("21:05", kSmall);
        const int right = kScreenW - 16 - status_w - 16;
        if (c != nullptr) c->DrawTextIn({right - w, 0, w, kHeaderH}, text, kBlack, ui::Align::Right, kSmall);
        Add(parts, "clock", {right - w, 12, w, 40});
    }
    const ui::Rect button = ShelfButtonRect();
    if (c != nullptr) {
        c->StrokeRoundRect(button, 10, 2, kBlack);
        c->DrawTextIn(button, "本棚", kBlack, ui::Align::Center, kSmall);
    }
    Add(parts, "shelf button", button);
    if (books_button_) {
        const ui::Rect books = BooksButtonRect();
        if (c != nullptr) {
            c->StrokeRoundRect(books, 10, 2, kBlack);
            c->DrawTextIn(books, "書籍", kBlack, ui::Align::Center, kSmall);
        }
        Add(parts, "books button", books);
    }
    const int title_w = ui_font::TextWidth("ホーム", kLarge, ui_font::Weight::Bold);
    if (c != nullptr) {
        c->DrawTextIn({16, 0, title_w, kHeaderH}, "ホーム", kBlack, ui::Align::Left, kLarge, ui_font::Weight::Bold);
        c->FillRect({0, band.h - 2, kScreenW, 2}, kBlack);
    }
    Add(parts, "title", {16, 12, title_w, 40});
}

void HomeView::RenderTop(ui::Canvas* c, PartList* parts) const {
    if (c != nullptr) c->FillRect(TopRect(), kWhite);
    const Book* sel = SelectedBook();
    if (sel == nullptr) return;
    const ui::Rect cover = CoverRect();
    Add(parts, "cover", {cover.x - kBorder, cover.y - kBorder, cover.w + 2 * kBorder + kShadow,
                         cover.h + 2 * kBorder + kShadow});
    if (c != nullptr) {
        DrawFrame(*c, cover);
        // The large cover; while there is none, the thumbnail stretched; else
        // the title. Kept while the same book is selected (F2).
        const Top& top = TopPicture(sel->path);
        const bool shown = top.packed != nullptr;
        if (shown) c->DrawPacked(cover.x, cover.y, kCoverW, kCoverH, top.packed);
        if (!shown && sel->epub) {
            // An EPUB without a cover picture: its text cover (ui/text_cover.h).
            ui::DrawTextCover(*c, cover, TitleOf(*sel), sel->author);
        } else if (!shown) {
            c->DrawTextWrapped({cover.x + 16, cover.y + 16, cover.w - 32, cover.h - 32}, BookTitle(sel->path).c_str(),
                               kBlack, kSmall);
        }
    }
    int y = cover.y;
    const int title_lines = sel->epub && !sel->author.empty() ? kTitleLines - 1 : kTitleLines;
    const std::vector<std::string> lines = WrapTitle(TitleOf(*sel), kInfoW, title_lines);
    for (const std::string& line : lines) {
        if (c != nullptr) c->DrawText(kInfoX, y, line.c_str(), kBlack, kSmall);
        y += kLine;
    }
    Add(parts, "book title", {kInfoX, cover.y, kInfoW, static_cast<int>(lines.size()) * kLine});
    if (sel->epub && !sel->author.empty()) {
        const std::string author = FitEnd(sel->author, kInfoW);
        if (c != nullptr) c->DrawText(kInfoX, y, author.c_str(), kMuted, kSmall);
        Add(parts, "author", {kInfoX, y, kInfoW, kLine});
        y += kLine;
    }
    const std::string folder = HomeFolderName(sel->path, sel->epub && !epub_root_.empty() ? epub_root_ : root_);
    if (!folder.empty()) {
        y += 8;
        const std::string shown = FitEnd(folder, kInfoW);
        if (c != nullptr) c->DrawText(kInfoX, y, shown.c_str(), kMuted, kSmall);
        Add(parts, "folder", {kInfoX, y, kInfoW, kLine});
        y += kLine;
    }
    y += 28;
    if (sel->epub && sel->permille >= 0) {
        // "章 3/33" (the table of contents' entry) and the share of the book.
        const bool finished = sel->permille >= 1000;
        char where[48] = "";
        if (finished) {
            std::snprintf(where, sizeof(where), "読了");
        } else if (sel->chapter > 0 && sel->chapter_count > 0) {
            std::snprintf(where, sizeof(where), "章 %d/%d", sel->chapter, sel->chapter_count);
        }
        if (where[0] != '\0') {
            if (c != nullptr) c->DrawText(kInfoX, y, where, kBlack, kSmall);
            Add(parts, "pages", {kInfoX, y, kInfoW, kLine});
            y += kLine + 8;
        }
        const int permille = std::clamp(sel->permille, 0, 1000);
        char text[16];
        std::snprintf(text, sizeof(text), "%d%%", permille / 10);
        const int tw = ui_font::TextWidth("100%", kSmall);
        const ui::Rect bar{kInfoX, y + (kLine - 8) / 2, kInfoW - tw - 12, 8};
        if (c != nullptr) {
            c->FillRect(bar, kBarEmpty);
            c->FillRect({bar.x, bar.y, std::max(1, bar.w * permille / 1000), bar.h}, kBlack);
            c->DrawTextIn({kInfoX + kInfoW - tw, y, tw, kLine}, text, kBlack, ui::Align::Right, kSmall);
        }
        Add(parts, "progress", {kInfoX, y, kInfoW, kLine});
        y += kLine + 20;
    } else if (!sel->epub && sel->page >= 0 && sel->page_count > 0) {
        const bool finished = sel->page + 1 >= sel->page_count;
        char pages[48];
        std::snprintf(pages, sizeof(pages), "%d / %d ページ", sel->page + 1, sel->page_count);
        if (c != nullptr) c->DrawText(kInfoX, y, finished ? "読了" : pages, kBlack, kSmall);
        Add(parts, "pages", {kInfoX, y, kInfoW, kLine});
        y += kLine + 8;
        const int percent = finished ? 100 : (sel->page + 1) * 100 / sel->page_count;
        char text[16];
        std::snprintf(text, sizeof(text), "%d%%", percent);
        const int tw = ui_font::TextWidth("100%", kSmall);
        const ui::Rect bar{kInfoX, y + (kLine - 8) / 2, kInfoW - tw - 12, 8};
        if (c != nullptr) {
            c->FillRect(bar, kBarEmpty);
            c->FillRect({bar.x, bar.y, std::max(1, bar.w * percent / 100), bar.h}, kBlack);
            c->DrawTextIn({kInfoX + kInfoW - tw, y, tw, kLine}, text, kBlack, ui::Align::Right, kSmall);
        }
        Add(parts, "progress", {kInfoX, y, kInfoW, kLine});
        y += kLine + 20;
    }
    // "11/28 21:05 に読んだ" from "2026-11-28 21:05" (nothing when it is not known).
    if (sel->when.size() >= 16 && sel->when[4] == '-' && sel->when[10] == ' ') {
        const int month = std::atoi(sel->when.c_str() + 5);
        const int day = std::atoi(sel->when.c_str() + 8);
        char text[48];
        std::snprintf(text, sizeof(text), "%d/%d %s に読んだ", month, day, sel->when.substr(11, 5).c_str());
        if (c != nullptr) c->DrawText(kInfoX, y, text, kMuted, kSmall);
        Add(parts, "when", {kInfoX, y, kInfoW, kLine});
    }
    const ui::Rect button = ShowButtonRect();
    if (c != nullptr) {
        c->StrokeRoundRect(button, 12, 2, kBlack);
        c->DrawTextIn(button, "本棚で見る", kBlack, ui::Align::Center, kSmall);
    }
    Add(parts, "show in shelf", button);
}

void HomeView::RenderBottom(ui::Canvas* c, PartList* parts) const {
    const ui::Rect area = BottomRect();
    if (c != nullptr) {
        c->FillRect(area, kWhite);
        c->FillRect({0, kSplit, kScreenW, 2}, kBlack);
        c->DrawTextIn({16, kSplit + 2, 300, kHeadingH}, "最近読んだ本", kBlack, ui::Align::Left, kSmall);
    }
    Add(parts, "heading", {16, kSplit + 8, ui_font::TextWidth("最近読んだ本", kSmall), kLine});
    const int pages = PageCount();
    if (pages > 1) {
        char text[32];
        std::snprintf(text, sizeof(text), "%d / %d", Page() + 1, pages);
        const int w = ui_font::TextWidth(text, kSmall);
        if (c != nullptr) c->DrawTextIn({kScreenW - 16 - w, kSplit + 2, w, kHeadingH}, text, kMuted, ui::Align::Right, kSmall);
        Add(parts, "grid page", {kScreenW - 16 - w, kSplit + 8, w, kLine});
    }
    if (c != nullptr) KeepPageOnly();
    const int first = Page() * kPerPage;
    for (int index = first; index < first + kPerPage && index < static_cast<int>(books_.size()); ++index) {
        RenderCell(c, parts, index);
    }
    if (pages > 1) {
        const int width = (pages - 1) * kDotStep + kDot;
        const int x0 = (kScreenW - width) / 2;
        const int dy = kScreenH - kDotsH + (kDotsH - kDot) / 2;
        if (c != nullptr) {
            for (int i = 0; i < pages; ++i) {
                if (i == Page()) {
                    c->FillCircle(x0 + i * kDotStep, dy, kDot, kBlack);
                } else {
                    c->StrokeCircle(x0 + i * kDotStep, dy, kDot, 2, kBlack);
                }
            }
        }
        Add(parts, "dots", {x0, dy, width, kDot});
    }
}

void HomeView::RenderCell(ui::Canvas* c, PartList* parts, int index) const {
    const Book& b = books_[index];
    const ui::Rect tc = ThumbRect(index);
    ui::Rect used{tc.x - kBorder, tc.y - kBorder, tc.w + 2 * kBorder + kShadow, tc.h + 2 * kBorder + kShadow};
    if (c != nullptr) {
        DrawFrame(*c, tc);
        const uint8_t* small = SmallCover(b.path);
        if (small != nullptr) {
            c->DrawPacked(tc.x, tc.y, kSmallW, kSmallH, small);
        } else if (b.epub) {
            ui::DrawTextCover(*c, tc, TitleOf(b), b.author);
        } else {
            c->DrawTextWrapped({tc.x + 6, tc.y + 6, tc.w - 12, tc.h - 12}, BookTitle(b.path).c_str(), kBlack, kSmall);
        }
    }
    if (index == selected_) {
        const ui::Rect ring{tc.x - kBorder - kSelectOut, tc.y - kBorder - kSelectOut,
                            tc.w + 2 * (kBorder + kSelectOut), tc.h + 2 * (kBorder + kSelectOut)};
        if (c != nullptr) {
            c->FillRect({ring.x, ring.y, ring.w, kSelect}, kBlack);
            c->FillRect({ring.x, ring.y + ring.h - kSelect, ring.w, kSelect}, kBlack);
            c->FillRect({ring.x, ring.y, kSelect, ring.h}, kBlack);
            c->FillRect({ring.x + ring.w - kSelect, ring.y, kSelect, ring.h}, kBlack);
        }
        used = ring;
    }
    const ui::Rect bar{tc.x, tc.y + tc.h + kBorder + kBarGap, tc.w, kSmallBarH};
    if (c != nullptr && b.epub && b.permille >= 0) {
        c->FillRect(bar, kBarEmpty);
        c->FillRect({bar.x, bar.y, std::clamp(b.permille * bar.w / 1000, 1, bar.w), bar.h}, kBlack);
    } else if (c != nullptr && !b.epub && b.page >= 0 && b.page_count > 0) {
        const bool done = b.page + 1 >= b.page_count;
        c->FillRect(bar, kBarEmpty);
        c->FillRect({bar.x, bar.y, done ? bar.w : std::clamp((b.page + 1) * bar.w / b.page_count, 1, bar.w), bar.h},
                    kBlack);
    }
    used.h = std::max(used.y + used.h, bar.y + bar.h) - used.y;
    Add(parts, "cover " + std::to_string(index + 1), used);
}

} // namespace shelf
