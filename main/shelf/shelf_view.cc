/**
 * @file shelf_view.cc
 * @brief Bookshelf layout and drawing (docs/shelf-ja.md 4.).
 */

#include "shelf_view.h"

#include "battery_icon.h"
#include "icons.h"
#include "screen_icons.h"
#include "comic_reader.h"
#include "last_book.h"
#include "thumb_worker.h"
#include "thumbs.h"
#include "ui_font.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <sys/stat.h>

namespace shelf {

namespace {

constexpr const char* TAG = "shelf";

// Portrait 684 x 1216: the header band, 3 rows of cells 228 wide, then a
// band for the page dots at the bottom.
//
//   cell (228 x 372)
//     30   above the cover: the folder tab (16) and the bookmark (6) reach up here
//    284   cover 200 x 280 in a 2 px frame
//      8   gap
//      6   reading progress bar (books that were opened; the place stays empty otherwise)
//      4   gap
//     24   title (small font, one line)
//     16   below
constexpr int kScreenW = 684;
constexpr int kScreenH = 1216;
constexpr int kHeaderH = 64;
constexpr int kGridTop = 72;
constexpr int kDotsH = 28;        // page dots band at the bottom
constexpr int kHomeTapW = 16 + 28 + 16; // the header's house: taps left of this
constexpr int kCellW = kScreenW / ShelfView::kCols;                          // 228
constexpr int kRowH = (kScreenH - kGridTop - kDotsH) / ShelfView::kRows;     // 372
constexpr int kCoverTop = 30;     // cover top inside its cell
constexpr int kBarGap = 8;        // frame bottom -> progress bar
constexpr int kBarH = 6;
constexpr int kTitleGap = 4;      // progress bar -> title
constexpr int kTitlePad = 6;      // title width: the cell less this on each side
constexpr int kBorder = 2;
constexpr int kShadow = 4;        // book shadow offset (right, down)
constexpr int kTabH = 16;         // folder tab above the frame
constexpr int kTabSlant = 12;     // its right edge leans out this much
constexpr int kTabRadius = 4;     // its top left corner
constexpr int kMarkW = 28;        // bookmark ribbon
constexpr int kMarkH = 46;
constexpr int kMarkNotch = 10;    // depth of the V cut
constexpr int kMarkInset = 20;    // from the frame's right edge
constexpr int kMarkRise = 6;      // above the frame's top
constexpr int kMarkRim = 2;       // white rim around it
constexpr int kDot = 10;          // page dot diameter
constexpr int kDotStep = 22;
constexpr int kMaxDots = 12;      // more pages: "3/20"
constexpr size_t kMaxCovers = 64; // remembered folder covers (and book counts)
constexpr size_t kMaxProgress = 512; // remembered places read

constexpr uint8_t kBlack = 0;
constexpr uint8_t kMuted = 7;     // book count next to a folder name
constexpr uint8_t kShadowLevel = 9;
constexpr uint8_t kBarEmpty = 12;
constexpr uint8_t kWhite = 15;

constexpr ui_font::Size kSmall = ui_font::Size::Small;

// A book can be a folder cover when it has a thumbnail or may still get one.
// The failures are in memory: asked first, the card is looked at only for a
// book whose making failed (docs/shelf-ja.md
// 6.1: HasThumb() first cost a folder search per folder tile, each time).
bool UsableCover(const std::string& book) {
    return !thumb_worker::Failed(book) || HasThumb(book);
}

std::string BaseName(const std::string& path) {
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string Parent(const std::string& path) {
    const size_t slash = path.rfind('/');
    return slash == std::string::npos || slash == 0 ? path : path.substr(0, slash);
}

// `text` cut to `max_w` pixels in the small font, ending in "…" when cut.
std::string FitLine(const std::string& text, int max_w) {
    if (ui_font::TextWidth(text.c_str(), kSmall) <= max_w) return text;
    const int ellipsis_w = ui_font::Advance(0x2026, kSmall);
    std::string line;
    int width = 0;
    uint32_t cp = 0;
    const char* prev = text.c_str();
    const char* next = nullptr;
    while ((next = ui_font::NextCodepoint(prev, &cp)) != nullptr) {
        const int advance = ui_font::Advance(cp, kSmall);
        if (width + advance + ellipsis_w > max_w) break;
        line.append(prev, next - prev);
        width += advance;
        prev = next;
    }
    return line + "…";
}

} // namespace

bool ShelfView::Load(const std::string& dir, int page) {
    const int64_t t0 = esp_timer_get_time();
    dir_ = dir;
    listed_ = ListFolder(dir_, &entries_);
    page_ = std::clamp(page, 0, PageCount() - 1);
    ++gen_; // another listing: the pages drawn ahead are stale
    ReleaseAdopted();
    last_delta_ = 1; // a folder entered (or read again): forward first
    stats_.ahead = Ahead::None;
    BuildTiles();
    ESP_LOGI(TAG, "%s: %d entries, page %d/%d (%lld ms)", dir_.c_str(), static_cast<int>(entries_.size()),
             page_ + 1, PageCount(), static_cast<long long>((esp_timer_get_time() - t0) / 1000));
    return listed_;
}

void ShelfView::ShowEntry(const std::string& path) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].path == path) {
            const int page = static_cast<int>(i) / kPerPage;
            if (page != page_) SetPage(page);
            return;
        }
    }
}

int ShelfView::PageCount() const {
    return std::max(1, static_cast<int>((entries_.size() + kPerPage - 1) / kPerPage));
}

bool ShelfView::Turn(int delta) {
    const int page = std::clamp(page_ + delta, 0, PageCount() - 1);
    if (page == page_) return false;
    SetPage(page);
    return true;
}

bool ShelfView::GoToPage(int page) {
    page = std::clamp(page, 0, PageCount() - 1);
    if (page == page_) return false;
    SetPage(page);
    return true;
}

std::string ShelfView::FirstName(int page) const {
    const size_t first = static_cast<size_t>(std::max(page, 0)) * kPerPage;
    return first < entries_.size() ? DisplayName(entries_[first]) : std::string();
}

bool ShelfView::Up() {
    if (AtRoot() || dir_.size() <= root_.size()) return false;
    const std::string left = dir_;
    Load(Parent(dir_));
    ShowEntry(left);
    return true;
}

std::string ShelfView::PickCover(const std::string& folder) {
    auto it = covers_.find(folder);
    if (it != covers_.end() && (it->second.empty() || UsableCover(it->second))) return it->second;
    std::string book;
    // A book chosen for the folder (or a folder inside it) first.
    FindFolderCover(folder, &book, UsableCover, 8, folder_cover::Get);
    if (covers_.size() >= kMaxCovers && it == covers_.end()) covers_.clear();
    covers_[folder] = book;
    return book;
}

// Books right inside `folder` (not in its subfolders: a walk of the whole
// tree could take long on a big card). Remembered like the covers.
int ShelfView::CountBooks(const std::string& folder) {
    auto it = counts_.find(folder);
    if (it != counts_.end()) return it->second;
    std::vector<Entry> entries;
    int books = 0;
    if (ListFolder(folder, &entries)) {
        for (const Entry& e : entries) books += e.dir ? 0 : 1;
    }
    if (counts_.size() >= kMaxCovers) counts_.clear();
    counts_[folder] = books;
    return books;
}

ShelfView::Tile ShelfView::MakeTile(size_t entry, Times* times) {
    Tile tile;
    tile.entry = entries_[entry];
    if (tile.entry.dir) {
        ++times->folders;
        int64_t t0 = esp_timer_get_time();
        if (covers_.count(tile.entry.path) == 0) ++times->covers_picked;
        tile.cover = PickCover(tile.entry.path);
        int64_t t1 = esp_timer_get_time();
        times->cover_us += t1 - t0;
        if (counts_.count(tile.entry.path) == 0) ++times->counts_listed;
        tile.books = CountBooks(tile.entry.path);
        times->count_us += esp_timer_get_time() - t1;
    } else {
        ++times->books;
        const int64_t t0 = esp_timer_get_time();
        tile.cover = tile.entry.path;
        // The place read: remembered while the bookshelf is shown (it only
        // changes while a book is read; DropPrepared() forgets them).
        Progress progress;
        auto it = progress_.find(tile.entry.path);
        if (it != progress_.end()) {
            progress = it->second;
            ++times->progress_remembered;
        } else {
            progress.found = viewer::ReaderReadProgress(tile.entry.path.c_str(), &progress.page, &progress.count);
            if (progress_.size() >= kMaxProgress) progress_.clear();
            progress_[tile.entry.path] = progress;
        }
        if (progress.found) ++times->progress_found;
        if (progress.found && progress.count > 0) {
            tile.page = progress.page;
            tile.page_count = progress.count;
        }
        times->progress_us += esp_timer_get_time() - t0;
    }
    return tile;
}

void ShelfView::Times::Add(const Times& o) {
    books += o.books;
    progress_found += o.progress_found;
    progress_remembered += o.progress_remembered;
    progress_us += o.progress_us;
    folders += o.folders;
    covers_picked += o.covers_picked;
    cover_us += o.cover_us;
    counts_listed += o.counts_listed;
    count_us += o.count_us;
    drawn += o.drawn;
    thumbs += o.thumbs;
    load.name_us += o.load.name_us;
    load.open_us += o.load.open_us;
    load.read_us += o.load.read_us;
    draw_us += o.draw_us;
}

ShelfView::Times ShelfView::Times::Minus(const Times& o) const {
    Times t = *this;
    t.books -= o.books;
    t.progress_found -= o.progress_found;
    t.progress_remembered -= o.progress_remembered;
    t.progress_us -= o.progress_us;
    t.folders -= o.folders;
    t.covers_picked -= o.covers_picked;
    t.cover_us -= o.cover_us;
    t.counts_listed -= o.counts_listed;
    t.count_us -= o.count_us;
    t.drawn -= o.drawn;
    t.thumbs -= o.thumbs;
    t.load.name_us -= o.load.name_us;
    t.load.open_us -= o.load.open_us;
    t.load.read_us -= o.load.read_us;
    t.draw_us -= o.draw_us;
    return t;
}

// progress <found>/<book tiles> <ms>, covers <picked on the card>/<folder
// tiles> <ms>, counts <listed>/<folder tiles> <ms>, thumbs <read>/<tiles
// drawn>: name <ms> open <ms> read <ms>, draw <ms> (the tiles' drawing, the
// thumbnails' reading included).
void ShelfView::FormatTimes(const Times& t, char* out, size_t size) {
    auto ms = [](int64_t us) { return static_cast<int>((us + 500) / 1000); };
    std::snprintf(out, size,
                  "progress %d/%d (%d remembered) %d ms, covers %d/%d %d ms, counts %d/%d %d ms, thumbs %d/%d: name %d open %d "
                  "read %d ms, draw %d ms",
                  t.progress_found, t.books, t.progress_remembered, ms(t.progress_us), t.covers_picked, t.folders, ms(t.cover_us),
                  t.counts_listed, t.folders, ms(t.count_us), t.thumbs, t.drawn, ms(t.load.name_us),
                  ms(t.load.open_us), ms(t.load.read_us), ms(t.draw_us));
}

size_t ShelfView::TileCount(int page) const {
    if (page < 0) return 0;
    const size_t first = static_cast<size_t>(page) * kPerPage;
    return first >= entries_.size() ? 0 : std::min<size_t>(kPerPage, entries_.size() - first);
}

void ShelfView::BuildTiles() {
    const int64_t t0 = esp_timer_get_time();
    tiles_.clear();
    stats_.times = Times();
    const size_t first = static_cast<size_t>(page_) * kPerPage;
    for (size_t i = 0; i < TileCount(page_); ++i) tiles_.push_back(MakeTile(first + i, &stats_.times));
    stats_.tiles_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
}

// A turn: to a page drawn ahead (what is left of it finished now), else
// its tiles built as before.
void ShelfView::SetPage(int page) {
    const int64_t t0 = esp_timer_get_time();
    ReleaseAdopted();
    last_delta_ = page > page_ ? 1 : -1;
    page_ = page;
    stats_.ahead = Ahead::None;
    stats_.finished = 0;
    stats_.kept = 0;
    for (const Prep& p : prep_) {
        if (p.page >= 0 && p.gen == gen_ && PrepDone(p)) ++stats_.kept;
    }
    for (int i = 0; i < kPrepSlots; ++i) {
        Prep& prep = prep_[i];
        if (prep.page != page || prep.gen != gen_ || prep.frame == nullptr) continue;
        const Times before = prep.times;
        int steps = 0;
        while (!PrepDone(prep) && StepPrep(prep)) ++steps;
        if (!PrepDone(prep)) break; // (no thumbnail room: built as before)
        tiles_ = std::move(prep.tiles);
        prep.tiles.clear();
        adopted_ = i;
        stats_.ahead = steps == 0 ? Ahead::Ready : Ahead::Finished;
        stats_.finished = steps;
        stats_.times = prep.times.Minus(before); // the steps done now
        stats_.tiles_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
        return;
    }
    BuildTiles();
}

bool ShelfView::RefreshCovers() {
    bool changed = false;
    for (Tile& tile : tiles_) {
        if (!tile.entry.dir || tile.cover.empty() || !thumb_worker::Failed(tile.cover)) continue;
        const std::string cover = PickCover(tile.entry.path);
        if (cover != tile.cover) {
            tile.cover = cover;
            changed = true;
        }
    }
    if (changed) ++gen_; // the covers remembered changed: the pages drawn ahead may show them
    return changed;
}

std::vector<std::string> ShelfView::WantedThumbs() const {
    std::vector<std::string> books;
    for (const Tile& tile : tiles_) {
        if (!tile.cover.empty()) books.push_back(tile.cover);
    }
    return books;
}

ui::Rect ShelfView::CellRect(int index) const {
    const int col = index % kCols;
    const int row = index / kCols;
    return {col * kCellW, kGridTop + row * kRowH, kCellW, kRowH};
}

ui::Rect ShelfView::CoverRect(int index) const {
    const ui::Rect cell = CellRect(index);
    return {cell.x + (kCellW - kThumbW) / 2, cell.y + kCoverTop, kThumbW, kThumbH};
}

ShelfView::Hit ShelfView::HitTest(int x, int y) const {
    Hit hit;
    if (y < kHeaderH) {
        if (home_button_ && x < kHomeTapW) {
            hit.kind = HitKind::Home;
        } else if (epub_button_ && EpubRect().Contains(x, y)) {
            hit.kind = HitKind::Epub;
        } else if (!AtRoot()) {
            hit.kind = HitKind::Up;
        }
        return hit;
    }
    // The page dots (wider than their 28 px band, over the last row's titles:
    // a finger's tap there opens the page slider rather than a book).
    if (PageCount() > 1 && y >= kScreenH - kPagesTapH) {
        hit.kind = HitKind::Pages;
        return hit;
    }
    // The whole cell: cover, bar and title (the page dots band below is not a tile).
    for (int i = 0; i < static_cast<int>(tiles_.size()); ++i) {
        if (!CellRect(i).Contains(x, y)) continue;
        hit.kind = tiles_[i].entry.dir ? HitKind::Folder : HitKind::Book;
        hit.path = tiles_[i].entry.path;
        return hit;
    }
    return hit;
}

// The EPUB bookshelf's icon's tap area (the header's height), right of the
// title, left of the clock and the battery (they keep their places).
ui::Rect ShelfView::EpubRect() const {
    int right = kScreenW - 16 - ui::BatteryStatusWidth(charging_) - 16;
    if (hour_ >= 0 && minute_ >= 0) right -= ui_font::TextWidth("00:00", kSmall) + 24;
    return {right - ui::kScreenIconTapW, 0, ui::kScreenIconTapW, kHeaderH};
}

ui::Rect ShelfView::HeaderRect() const {
    return {0, 0, kScreenW, kHeaderH};
}

// Status at the right end of the header, ending at x = `right`: "充電中"
// when charging, the level in percent and a battery outline filled to the
// level (ui/battery_icon, shared with the frontlight panel).
void ShelfView::DrawBattery(ui::Canvas& canvas, const int right) const {
    ui::DrawBatteryStatus(canvas, right, 0, kHeaderH, battery_, charging_);
}

void ShelfView::DrawHeader(ui::Canvas& canvas) const {
    const ui::Rect band = HeaderRect();
    canvas.FillRect(band, kWhite);
    // Right: battery status and the clock left of it (small text, black);
    // left: the title or the folder name in the rest.
    const int status_w = ui::BatteryStatusWidth(charging_);
    DrawBattery(canvas, kScreenW - 16);
    int title_right = kScreenW - 16 - status_w - 16;
    if (hour_ >= 0 && minute_ >= 0) {
        char text[24];
        std::snprintf(text, sizeof(text), "%02d:%02d", hour_, minute_);
        const int w = ui_font::TextWidth(text, kSmall);
        canvas.DrawTextIn({title_right - w, 0, w, kHeaderH}, text, kBlack, ui::Align::Right, kSmall);
        title_right -= w + 24;
    }
    if (epub_button_) {
        // The books icon: to the EPUB bookshelf "書籍" (docs/epub-ja.md).
        const ui::Rect r = EpubRect();
        ui::DrawBooksIcon(canvas, r.x + (r.w - ui::kScreenIconSize) / 2, (kHeaderH - ui::kScreenIconSize) / 2, kBlack);
        title_right = r.x - 8;
    }
    int left = 16;
    if (home_button_) {
        // The house: to the home screen (its tap area is kHomeTapW wide).
        canvas.DrawMask(left, (kHeaderH - ui::icons::kHomeH) / 2, ui::icons::kHomeW, ui::icons::kHomeH,
                        ui::icons::kHome, kBlack);
        left += ui::icons::kHomeW + 16;
    }
    if (AtRoot()) {
        canvas.DrawTextIn({left, 0, title_right - left, kHeaderH}, "本棚", kBlack, ui::Align::Left,
                          ui_font::Size::Large, ui_font::Weight::Bold);
    } else {
        // The arrow in the large font, the folder name (from the SD card) in
        // the small one.
        constexpr const char* kArrow = "← ";
        const int arrow_w = ui_font::TextWidth(kArrow, ui_font::Size::Large);
        canvas.DrawTextIn({left, 0, arrow_w, kHeaderH}, kArrow, kBlack, ui::Align::Left);
        const int name_w = title_right - left - arrow_w;
        canvas.DrawTextIn({left + arrow_w, 0, name_w, kHeaderH}, FitLine(BaseName(dir_), name_w).c_str(), kBlack,
                          ui::Align::Left, kSmall);
    }
    canvas.FillRect({0, band.h - 2, kScreenW, 2}, kBlack);
}

bool ShelfView::DrawTile(ui::Canvas& canvas, const Tile& tile, int index, uint8_t* thumb, bool bookmark,
                         Times* times) const {
    const int64_t t_start = esp_timer_get_time();
    const ui::Rect cell = CellRect(index);
    const ui::Rect cover = CoverRect(index);
    const ui::Rect frame{cover.x - kBorder, cover.y - kBorder, cover.w + 2 * kBorder, cover.h + 2 * kBorder};

    if (tile.entry.dir) {
        // Tab at the top left: white inside, a 2 px line, its right edge
        // slanted. It reaches into the frame's top line, which is drawn over
        // it below, so the tab sits on the folder.
        const int tab_w = frame.w * 2 / 5;
        const int x0 = frame.x;
        const int top = frame.y - kTabH + kBorder;
        const int bottom = frame.y + kBorder;
        const int flat = x0 + tab_w - kTabSlant; // where the slant starts
        canvas.FillRoundRect({x0, top, tab_w - kTabSlant, kTabH + kTabRadius}, kTabRadius, kBlack);
        // Only the top left corner is round: square off the top right one,
        // where the slant starts (it left a notch in the line there).
        canvas.FillRect({flat - kTabRadius, top, kTabRadius, kTabRadius}, kBlack);
        canvas.FillTriangle({flat, top}, {x0 + tab_w, bottom}, {flat, bottom}, kBlack);
        const int t = kBorder;
        // The white inside follows the line's inner side: under the top line,
        // then along the slant. Its corner is 1 px left of the outer one
        // (flat - 1), where a 2 px line turning down the slant has it; a
        // corner at `flat` left the join 1 px thin. The slanted line is then
        // 2.5 px across at the top and 3 px at the bottom (2 to 2.4 px
        // square to the slant, the weight of the 2 px lines).
        const int corner = flat - 1;
        canvas.FillRoundRect({x0 + t, top + t, corner - (x0 + t), kTabH + kTabRadius}, kTabRadius - t, kWhite);
        canvas.FillRect({corner - kTabRadius, top + t, kTabRadius, kTabRadius}, kWhite);
        const ui::Point inside[4] = {{corner - kTabRadius, top + t},
                                     {corner, top + t},
                                     {x0 + tab_w - 3, bottom},
                                     {corner - kTabRadius, bottom}};
        canvas.FillPolygon(inside, 4, kWhite);
    } else {
        canvas.FillRect({frame.x + kShadow, frame.y + kShadow, frame.w, frame.h}, kShadowLevel);
    }

    canvas.FillRect(frame, kWhite);
    const bool has_thumb = !tile.cover.empty() && thumb != nullptr && LoadThumbTimed(tile.cover, thumb, &times->load);
    if (has_thumb) {
        canvas.DrawPacked(cover.x, cover.y, kThumbW, kThumbH, thumb);
    } else {
        const std::string name = DisplayName(tile.entry);
        canvas.DrawTextWrapped({cover.x + 10, cover.y + 10, cover.w - 20, cover.h - 20}, name.c_str(), kBlack,
                               kSmall);
    }
    canvas.StrokeRect(frame, kBorder, kBlack);

    if (bookmark) {
        // Ribbon hanging from the top edge, a V cut at its end; a white rim
        // keeps it visible on dark covers.
        const int x1 = frame.x + frame.w - kMarkInset;
        const int x0 = x1 - kMarkW;
        const int top = frame.y - kMarkRise;
        const int end = top + kMarkH;
        const int mid = (x0 + x1) / 2;
        const int r = kMarkRim;
        const ui::Point rim[5] = {{x0 - r, top - r}, {x1 + r, top - r}, {x1 + r, end + r + 1},
                                  {mid, end - kMarkNotch + r + 1}, {x0 - r, end + r + 1}};
        canvas.FillPolygon(rim, 5, kWhite);
        const ui::Point mark[5] = {{x0, top}, {x1, top}, {x1, end}, {mid, end - kMarkNotch}, {x0, end}};
        canvas.FillPolygon(mark, 5, kBlack);
    }

    const int bar_y = frame.y + frame.h + kBarGap;
    if (!tile.entry.dir && tile.page >= 0 && tile.page_count > 0) {
        const ui::Rect bar{cover.x, bar_y, cover.w, kBarH};
        const int read = std::clamp((tile.page + 1) * bar.w / tile.page_count, 1, bar.w);
        canvas.FillRect(bar, kBarEmpty);
        canvas.FillRect({bar.x, bar.y, read, bar.h}, kBlack);
    }

    // Title under the bar's place (the same height whether or not there is a
    // bar): a book's title, a folder's name and its count of books.
    const ui::Rect line{cell.x + kTitlePad, bar_y + kBarH + kTitleGap, cell.w - 2 * kTitlePad,
                        ui_font::LineHeight(kSmall)};
    const std::string name = DisplayName(tile.entry);
    char count[16] = "";
    if (tile.entry.dir && tile.books > 0) std::snprintf(count, sizeof(count), " %d冊", tile.books);
    const int count_w = ui_font::TextWidth(count, kSmall);
    // A folder's name is cut at the end; a book's in the middle (its end is the volume).
    const std::string shown = tile.entry.dir ? FitLine(name, line.w - count_w) : ui::FitTextMiddle(name, line.w, kSmall);
    const int name_w = ui_font::TextWidth(shown.c_str(), kSmall);
    const int x = line.x + (line.w - name_w - count_w) / 2;
    canvas.DrawText(x, line.y, shown.c_str(), kBlack, kSmall);
    if (count_w > 0) canvas.DrawText(x + name_w, line.y, count, kMuted, kSmall);
    ++times->drawn;
    if (has_thumb) ++times->thumbs;
    times->draw_us += esp_timer_get_time() - t_start;
    return has_thumb;
}

// Page dots in the band at the bottom: the current page filled. None for
// one page; past kMaxDots pages, "3/20".
void ShelfView::DrawPageDots(ui::Canvas& canvas, const int page) const {
    const int pages = PageCount();
    if (pages <= 1) return;
    const ui::Rect band{0, kScreenH - kDotsH, kScreenW, kDotsH};
    if (pages > kMaxDots) {
        char text[24];
        std::snprintf(text, sizeof(text), "%d/%d", page + 1, pages);
        canvas.DrawTextIn(band, text, kBlack, ui::Align::Center, kSmall);
        return;
    }
    const int width = (pages - 1) * kDotStep + kDot;
    const int x0 = (kScreenW - width) / 2;
    const int y = band.y + (band.h - kDot) / 2;
    for (int i = 0; i < pages; ++i) {
        if (i == page) {
            canvas.FillCircle(x0 + i * kDotStep, y, kDot, kBlack);
        } else {
            canvas.StrokeCircle(x0 + i * kDotStep, y, kDot, 2, kBlack);
        }
    }
}

void ShelfView::Draw(ui::Canvas& canvas) const {
    const int64_t t0 = esp_timer_get_time();
    stats_.missing = 0;
    stats_.draw_ms = 0;
    // (the tiles' times stay: BuildTiles() set them; the drawing's are added)
    canvas.Fill(kWhite);
    DrawHeader(canvas);

    if (tiles_.empty()) {
        const char* line1 = listed_ ? "本がありません" : "本棚のフォルダがありません";
        canvas.DrawTextIn({0, kScreenH / 2 - 60, kScreenW, 48}, line1, kBlack);
        // "SDカードの <folder> に": the folder name in the small font.
        const std::string folder = root_.substr(root_.rfind('/'));
        constexpr const char* kBefore = "SDカードの ";
        constexpr const char* kAfter = " に";
        constexpr ui_font::Size kL = ui_font::Size::Large;
        const int before_w = ui_font::TextWidth(kBefore, kL);
        const int folder_w = ui_font::TextWidth(folder.c_str(), kSmall);
        const int line2_w = before_w + folder_w + ui_font::TextWidth(kAfter, kL);
        const int x0 = (kScreenW - line2_w) / 2;
        canvas.DrawTextIn({x0, kScreenH / 2, before_w, 48}, kBefore, kBlack, ui::Align::Left);
        canvas.DrawTextIn({x0 + before_w, kScreenH / 2, folder_w, 48}, folder.c_str(), kBlack, ui::Align::Left,
                          kSmall);
        canvas.DrawTextIn({x0 + before_w + folder_w, kScreenH / 2, kScreenW, 48}, kAfter, kBlack, ui::Align::Left);
        canvas.DrawTextIn({0, kScreenH / 2 + 48, kScreenW, 48}, "CBZ を入れてください", kBlack);
        return;
    }

    // The book opened last: read once per drawing (docs/shelf-ja.md 7.).
    const std::string last = BookmarkBook();
    uint8_t* thumb = static_cast<uint8_t*>(heap_caps_malloc(kThumbBytes, MALLOC_CAP_SPIRAM));
    // The drawing's times: those of this Draw() only (a redraw of the page
    // shown does not add to the turn's).
    Times drawing;
    for (int i = 0; i < static_cast<int>(tiles_.size()); ++i) {
        const Tile& tile = tiles_[i];
        const bool read = DrawTile(canvas, tile, i, thumb, Bookmarked(tile, last), &drawing);
        if (!read && !tile.cover.empty() && !thumb_worker::Failed(tile.cover)) ++stats_.missing;
    }
    stats_.times.drawn = drawing.drawn;
    stats_.times.thumbs = drawing.thumbs;
    stats_.times.load = drawing.load;
    stats_.times.draw_us = drawing.draw_us;
    heap_caps_free(thumb);
    DrawPageDots(canvas, page_);
    stats_.draw_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
    ESP_LOGD(TAG, "drawn (%d ms)", stats_.draw_ms);
}

// Not shown when the book is gone (deleted or renamed on the PC).
std::string ShelfView::BookmarkBook() {
    std::string last = last_book::Load();
    struct stat st;
    if (!last.empty() && stat(last.c_str(), &st) != 0) last.clear();
    return last;
}

bool ShelfView::Bookmarked(const Tile& tile, const std::string& last) {
    return !last.empty() &&
           (tile.entry.dir ? last_book::FolderContains(tile.entry.path, last) : tile.entry.path == last);
}

// ---- Pages drawn ahead (docs/shelf-ja.md) ----

static_assert(ShelfView::kFrameBytes == static_cast<size_t>(kScreenH) / 2 * kScreenW, "a portrait frame, 4 bpp");

bool ShelfView::PrepDone(const Prep& prep) const {
    const size_t count = TileCount(prep.page);
    return prep.based && prep.tiles.size() == count && prep.built == count && prep.drawn == count;
}

// The steps, as Draw() does them: the frame filled white (the header is
// drawn over it when taken), the page dots, then each tile made and drawn.
bool ShelfView::StepPrep(Prep& prep) {
    if (prep.frame == nullptr) {
        prep.frame = static_cast<uint8_t*>(heap_caps_malloc(kFrameBytes, MALLOC_CAP_SPIRAM));
        if (prep.frame == nullptr) return false;
    }
    const size_t count = TileCount(prep.page);
    if (prep.drawn < count && prep.built == count && prep_thumb_ == nullptr) {
        prep_thumb_ = static_cast<uint8_t*>(heap_caps_malloc(kThumbBytes, MALLOC_CAP_SPIRAM));
        if (prep_thumb_ == nullptr) return false;
    }
    const int64_t t0 = esp_timer_get_time();
    if (prep.steps == 0) prep.started_us = t0;
    ui::Canvas canvas(prep.frame, kScreenH, kScreenW);
    if (!prep.based) {
        canvas.Fill(kWhite);
        DrawPageDots(canvas, prep.page);
        prep.last = BookmarkBook();
        prep.missing = 0;
        prep.based = true;
    } else if (prep.built < count) {
        prep.tiles.push_back(MakeTile(static_cast<size_t>(prep.page) * kPerPage + prep.built, &prep.times));
        ++prep.built;
    } else if (prep.drawn < count) {
        const Tile& tile = prep.tiles[prep.drawn];
        const bool read = DrawTile(canvas, tile, static_cast<int>(prep.drawn), prep_thumb_,
                                   Bookmarked(tile, prep.last), &prep.times);
        if (!read && !tile.cover.empty() && !thumb_worker::Failed(tile.cover)) ++prep.missing;
        ++prep.drawn;
    } else {
        return false;
    }
    ++prep.steps;
    prep.busy_us += esp_timer_get_time() - t0;
    return true;
}

// The pages wanted, in the order they are drawn: one and two pages the way
// of the last turn, then one the other way.
void ShelfView::Window(int targets[kPrepSlots]) const {
    const int wanted[kPrepSlots] = {page_ + last_delta_, page_ + 2 * last_delta_, page_ - last_delta_};
    for (int i = 0; i < kPrepSlots; ++i) targets[i] = TileCount(wanted[i]) > 0 ? wanted[i] : -1;
}

// (an empty slot is page -1, as a page before page 1: not in the window)
bool ShelfView::InWindow(const Prep& prep, const int targets[kPrepSlots]) const {
    if (prep.page < 0 || prep.gen != gen_) return false;
    for (int i = 0; i < kPrepSlots; ++i) {
        if (prep.page == targets[i]) return true;
    }
    return false;
}

// A page taken by SetPage() but drawn with Draw() (not TakePrepared()):
// its tiles went to tiles_, so the slot is free again.
void ShelfView::ReleaseAdopted() {
    if (adopted_ >= 0) prep_[adopted_].page = -1;
    adopted_ = -1;
}

bool ShelfView::PrepareStep() {
    ReleaseAdopted();
    int targets[kPrepSlots];
    Window(targets);
    for (const int target : targets) {
        if (target < 0) continue; // no such page
        Prep* prep = nullptr;
        for (Prep& p : prep_) {
            if (p.page == target && p.gen == gen_) prep = &p;
        }
        if (prep == nullptr) {
            // A slot holding no page of the window (or a stale one) starts
            // this page; the window's pages drawn already are kept.
            for (Prep& p : prep_) {
                if (!InWindow(p, targets)) {
                    prep = &p;
                    break;
                }
            }
            if (prep == nullptr) continue;
            prep->page = target;
            prep->gen = gen_;
            prep->tiles.clear();
            prep->built = 0;
            prep->drawn = 0;
            prep->based = false;
            prep->last.clear();
            prep->times = Times();
            prep->steps = 0;
            prep->busy_us = 0;
        }
        if (PrepDone(*prep)) continue;
        const bool stepped = StepPrep(*prep);
        if (stepped && PrepDone(*prep)) {
            // One line a page drawn ahead (not one a step): its steps' time,
            // the time since its first step (the waits between them too), and the work.
            char work[192];
            FormatTimes(prep->times, work, sizeof(work));
            ESP_LOGI(TAG, "ahead: page %d/%d drawn (%d steps %d ms, over %d ms | %s)", prep->page + 1,
                     PageCount(), prep->steps, static_cast<int>(prep->busy_us / 1000),
                     static_cast<int>((esp_timer_get_time() - prep->started_us) / 1000), work);
        }
        return stepped;
    }
    return false;
}

void ShelfView::DropPrepared() {
    for (Prep& p : prep_) {
        heap_caps_free(p.frame);
        p.frame = nullptr;
        p.page = -1;
        p.tiles.clear();
        p.tiles.shrink_to_fit();
        p.built = 0;
        p.drawn = 0;
        p.based = false;
        p.last.clear();
        p.times = Times();
        p.steps = 0;
        p.busy_us = 0;
    }
    heap_caps_free(prep_thumb_);
    prep_thumb_ = nullptr;
    adopted_ = -1;
    progress_.clear(); // a book read meanwhile moves its place
}

bool ShelfView::TakePrepared(ui::Canvas& canvas, uint8_t* frame) {
    if (adopted_ < 0) return false;
    Prep& prep = prep_[adopted_];
    adopted_ = -1;
    const bool ok = prep.gen == gen_ && prep.page == page_ && prep.frame != nullptr;
    prep.page = -1; // its tiles went to tiles_: started again when wanted
    if (!ok) {
        BuildTiles(); // (something changed since the turn: as when nothing was drawn ahead)
        return false;
    }
    const int64_t t0 = esp_timer_get_time();
    std::memcpy(frame, prep.frame, kFrameBytes);
    DrawHeader(canvas);
    stats_.draw_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
    stats_.missing = prep.missing;
    return true;
}

} // namespace shelf
