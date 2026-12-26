/**
 * @file epub_shelf_view.cc
 * @brief The EPUB bookshelf's layout and drawing (see epub_shelf_view.h).
 */

#include "epub_shelf_view.h"

#include <algorithm>
#include <cstdio>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>

#include "battery_icon.h"
#include "packed_scale.h"
#include "screen_icons.h"
#include "text_cover.h"
#include "ui_font.h"

namespace shelf {

namespace {

constexpr const char* TAG = "epub_shelf";

// Portrait 684 x 1216: the header, 8 rows of 138 px from y 72, the page
// dots in the band at the bottom.
//
//   row (138)
//     10   above the cover / the title's first line
//    118   the small cover (84 x 118) in a 2 px frame; right of it: the
//          title (2 lines of 30), the author (30), the progress (24)
//     10   below
constexpr int kScreenW = 684;
constexpr int kScreenH = 1216;
constexpr int kHeaderH = 64;
constexpr int kListTop = 72;
constexpr int kRowH = 138;
constexpr int kDotsH = 28;
constexpr int kSide = 20;
constexpr int kCoverX = kSide;
constexpr int kTextX = kCoverX + EpubShelfView::kCoverW + 20;
constexpr int kTextW = kScreenW - kSide - kTextX;
constexpr int kMarkW = 24;  // the bookmark at the row's right (its room off the title's lines)
constexpr int kMarkH = 40;
constexpr int kMarkNotch = 8;
constexpr int kLineStep = 30;
constexpr int kBarH = 8;
constexpr int kBorder = 2;
constexpr int kDot = 10;
constexpr int kDotStep = 22;
constexpr int kMaxDots = 12;
constexpr size_t kMaxCounts = 64;
constexpr int kSmallBytes = EpubShelfView::kCoverW * EpubShelfView::kCoverH / 2;
constexpr int kThumbW = 200;  // thumbs.h kThumbW / kThumbH (the thumbnails' size)
constexpr int kThumbH = 280;
constexpr int kThumbBytes = kThumbW * kThumbH / 2;

constexpr uint8_t kBlack = 0;
constexpr uint8_t kMuted = 6;
constexpr uint8_t kRule = 12;
constexpr uint8_t kBarEmpty = 12;
constexpr uint8_t kPaper = 14;
constexpr uint8_t kWhite = 15;
constexpr ui_font::Size kSmall = ui_font::Size::Small;
constexpr ui_font::Size kLarge = ui_font::Size::Large;

using PartList = std::vector<std::pair<std::string, ui::Rect>>;

void Add(PartList* parts, const std::string& what, const ui::Rect& r) {
    if (parts != nullptr) parts->push_back({what, r});
}

std::string BaseName(const std::string& path) {
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string Parent(const std::string& path) {
    const size_t slash = path.rfind('/');
    return slash == std::string::npos || slash == 0 ? path : path.substr(0, slash);
}

uint8_t* Alloc(size_t bytes) {
    return static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
}

int MsSince(int64_t t0) {
    return static_cast<int>((esp_timer_get_time() - t0) / 1000);
}

size_t CharLen(const std::string& s, size_t i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
}

// The end cut with "…" to `max_w` px in the small font.
std::string FitEnd(const std::string& text, int max_w) {
    if (ui_font::TextWidth(text.c_str(), kSmall) <= max_w) return text;
    std::string s = text;
    while (!s.empty()) {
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

// The title in at most 2 lines of `w` px, broken at any character; when it
// is longer, the second line ends in "…".
std::vector<std::string> TitleLines(const std::string& title, int w) {
    std::vector<std::string> lines;
    std::string line;
    size_t i = 0;
    for (; i < title.size();) {
        const size_t n = std::min(CharLen(title, i), title.size() - i);
        const std::string next = line + title.substr(i, n);
        if (!line.empty() && ui_font::TextWidth(next.c_str(), kSmall) > w) {
            lines.push_back(line);
            line.clear();
            if (lines.size() == 2) break;
            continue;
        }
        line = next;
        i += n;
    }
    if (lines.size() < 2 && !line.empty()) {
        lines.push_back(line);
    } else if (lines.size() == 2 && i < title.size()) {
        lines[1] = FitEnd(lines[1] + title.substr(i), w);
    }
    return lines;
}

// The bookmark ribbon hanging from (x, top), a V cut at its end.
void DrawMark(ui::Canvas& c, int x, int top) {
    const int x1 = x + kMarkW;
    const int end = top + kMarkH;
    const int mid = (x + x1) / 2;
    const ui::Point mark[5] = {{x, top}, {x1, top}, {x1, end}, {mid, end - kMarkNotch}, {x, end}};
    c.FillPolygon(mark, 5, kBlack);
}

// A folder's picture in the cover's place: a tab on its top left, the body below.
void DrawFolder(ui::Canvas& c, const ui::Rect& box) {
    const int w = box.w;
    const int h = box.w * 3 / 4;
    const int x = box.x;
    const int y = box.y + (box.h - h) / 2;
    const int tab_w = w * 2 / 5;
    c.FillRoundRect({x, y, tab_w, 16}, 4, kBlack);
    c.FillRoundRect({x, y + 8, w, h - 8}, 6, kBlack);
    c.FillRoundRect({x + 3, y + 11, w - 6, h - 14}, 4, kPaper);
}

}  // namespace

std::string TitleHead(const std::string& title) {
    if (title.empty()) return "";
    const size_t n1 = std::min(CharLen(title, 0), title.size());
    const std::string one = title.substr(0, n1);
    // Two characters when the first is narrow (a letter, a digit: "AB" reads better than "A").
    if (n1 == 1 && n1 < title.size()) {
        const size_t n2 = std::min(CharLen(title, n1), title.size() - n1);
        return title.substr(0, n1 + n2);
    }
    return one;
}

EpubShelfView::~EpubShelfView() {
    ForgetPictures();
}

void EpubShelfView::ForgetPictures() {
    for (Small& sm : smalls_) heap_caps_free(sm.packed);
    smalls_.clear();
}

bool EpubShelfView::Load(const std::string& dir, int page) {
    const int64_t t0 = esp_timer_get_time();
    dir_ = dir;
    listed_ = ListEpubFolder(dir_, &entries_);
    page_ = std::clamp(page, 0, PageCount() - 1);
    BuildRows();
    ESP_LOGI(TAG, "%s: %d entries, page %d/%d (%d ms)", dir_.c_str(), static_cast<int>(entries_.size()), page_ + 1,
             PageCount(), MsSince(t0));
    return listed_;
}

void EpubShelfView::ShowEntry(const std::string& path) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].path == path) {
            const int page = static_cast<int>(i) / kPerPage;
            if (page != page_) {
                page_ = page;
                BuildRows();
            }
            return;
        }
    }
}

int EpubShelfView::PageCount() const {
    return std::max(1, static_cast<int>((entries_.size() + kPerPage - 1) / kPerPage));
}

bool EpubShelfView::Turn(int delta) {
    return GoToPage(page_ + delta);
}

bool EpubShelfView::GoToPage(int page) {
    page = std::clamp(page, 0, PageCount() - 1);
    if (page == page_) return false;
    page_ = page;
    BuildRows();
    return true;
}

bool EpubShelfView::Up() {
    if (AtRoot() || dir_.size() <= root_.size()) return false;
    const std::string left = dir_;
    Load(Parent(dir_));
    ShowEntry(left);
    return true;
}

std::string EpubShelfView::FirstName(int page) const {
    const size_t first = static_cast<size_t>(std::max(page, 0)) * kPerPage;
    if (first >= entries_.size()) return "";
    const Entry& e = entries_[first];
    if (e.dir) return e.name;
    // The index's title when it is known (no card access for the others).
    if (page == page_ && !rows_.empty() && !rows_[0].info.title.empty()) return rows_[0].info.title;
    return BookTitle(e.name);
}

int EpubShelfView::CountBooks(const std::string& folder) {
    const auto it = counts_.find(folder);
    if (it != counts_.end()) return it->second;
    std::vector<Entry> entries;
    int books = 0;
    if (ListEpubFolder(folder, &entries)) {
        for (const Entry& e : entries) books += e.dir ? 0 : 1;
    }
    if (counts_.size() >= kMaxCounts) counts_.clear();
    counts_[folder] = books;
    return books;
}

void EpubShelfView::BuildRows() {
    rows_.clear();
    const size_t first = static_cast<size_t>(page_) * kPerPage;
    for (size_t i = first; i < entries_.size() && i < first + kPerPage; ++i) {
        Row row;
        row.entry = entries_[i];
        if (row.entry.dir) {
            row.books = CountBooks(row.entry.path);
        } else {
            if (info_ != nullptr) info_(row.entry.path, &row.info);
            int pm = -1;
            if (progress_ != nullptr && progress_(row.entry.path, &pm)) row.permille = std::clamp(pm, 0, 1000);
        }
        rows_.push_back(std::move(row));
    }
}

bool EpubShelfView::Refresh() {
    bool changed = false;
    for (Row& row : rows_) {
        if (row.entry.dir) continue;
        BookInfo info;
        if (info_ != nullptr) info_(row.entry.path, &info);
        if (info.known != row.info.known || info.title != row.info.title || info.author != row.info.author ||
            info.cover != row.info.cover) {
            row.info = info;
            changed = true;
        }
    }
    // A thumbnail made for a cover shown as a label.
    for (Small& sm : smalls_) {
        if (sm.packed != nullptr || thumb_ == nullptr) continue;
        uint8_t* thumb = Alloc(kThumbBytes);
        if (thumb != nullptr && thumb_(sm.path, thumb)) {
            sm.packed = Alloc(kSmallBytes);
            if (sm.packed != nullptr) {
                ShrinkPacked(thumb, kThumbW, kThumbH, sm.packed, kCoverW, kCoverH);
                changed = true;
            }
        }
        heap_caps_free(thumb);
    }
    return changed;
}

std::vector<std::string> EpubShelfView::WantedBooks() const {
    std::vector<std::string> books;
    for (const Row& row : rows_) {
        if (!row.entry.dir) books.push_back(row.entry.path);
    }
    return books;
}

void EpubShelfView::KeepPageOnly() const {
    const std::vector<std::string> page = WantedBooks();
    for (auto it = smalls_.begin(); it != smalls_.end();) {
        if (std::find(page.begin(), page.end(), it->path) == page.end()) {
            heap_caps_free(it->packed);
            it = smalls_.erase(it);
        } else {
            ++it;
        }
    }
}

const uint8_t* EpubShelfView::SmallCover(const std::string& path) const {
    for (const Small& sm : smalls_) {
        if (sm.path == path) {
            ++stats_.pictures_kept;
            return sm.packed;
        }
    }
    Small sm;
    sm.path = path;
    uint8_t* thumb = thumb_ != nullptr ? Alloc(kThumbBytes) : nullptr;
    if (thumb != nullptr && thumb_(path, thumb)) {
        sm.packed = Alloc(kSmallBytes);
        if (sm.packed != nullptr) ShrinkPacked(thumb, kThumbW, kThumbH, sm.packed, kCoverW, kCoverH);
        ++stats_.pictures_made;
    }
    heap_caps_free(thumb);
    smalls_.push_back(sm);
    return sm.packed;
}

ui::Rect EpubShelfView::HeaderRect() const {
    return {0, 0, kScreenW, kHeaderH};
}

ui::Rect EpubShelfView::RowRect(int i) const {
    return {0, kListTop + i * kRowH, kScreenW, kRowH};
}

// The comics' bookshelf icon's tap area: left of the clock and the battery.
ui::Rect EpubShelfView::ComicsRect() const {
    int right = kScreenW - 16 - ui::BatteryStatusWidth(charging_) - 16;
    if (hour_ >= 0 && minute_ >= 0) right -= ui_font::TextWidth("00:00", kSmall) + 24;
    return {right - ui::kScreenIconTapW, 0, ui::kScreenIconTapW, kHeaderH};
}

EpubShelfView::Hit EpubShelfView::HitTest(int x, int y) const {
    Hit hit;
    if (y < kHeaderH) {
        if (home_button_ && x < 16 + ui::kScreenIconTapW) {
            hit.kind = HitKind::Home;
        } else if (ComicsRect().Contains(x, y)) {
            hit.kind = HitKind::Comics;
        } else if (!AtRoot()) {
            hit.kind = HitKind::Up;
        }
        return hit;
    }
    if (PageCount() > 1 && y >= kScreenH - kPagesTapH) {
        hit.kind = HitKind::Pages;
        return hit;
    }
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        if (!RowRect(i).Contains(x, y)) continue;
        hit.kind = rows_[i].entry.dir ? HitKind::Folder : HitKind::Book;
        hit.path = rows_[i].entry.path;
        return hit;
    }
    return hit;
}

void EpubShelfView::Draw(ui::Canvas& canvas) const {
    stats_ = DrawStats{};
    const int64_t t0 = esp_timer_get_time();
    Render(&canvas, nullptr);
    stats_.total_ms = MsSince(t0);
}

void EpubShelfView::DrawHeader(ui::Canvas& canvas) const {
    RenderHeader(&canvas, nullptr);
}

std::vector<std::pair<std::string, ui::Rect>> EpubShelfView::Parts() const {
    PartList parts;
    Render(nullptr, &parts);
    return parts;
}

void EpubShelfView::Render(ui::Canvas* c, PartList* parts) const {
    if (c != nullptr) c->Fill(kWhite);
    RenderHeader(c, parts);
    if (rows_.empty()) {
        // Nothing here: why, and where the books go.
        const char* line1 = listed_ ? "本がありません" : "書籍のフォルダがありません";
        if (c != nullptr) {
            c->DrawTextIn({0, kScreenH / 2 - 60, kScreenW, 48}, line1, kBlack);
            const std::string folder = root_.substr(root_.rfind('/'));
            const std::string line2 = "SDカードの " + folder + " に EPUB を入れてください";
            c->DrawTextIn({0, kScreenH / 2, kScreenW, 48}, line2.c_str(), kBlack, ui::Align::Center, kSmall);
        }
        Add(parts, "empty", {0, kScreenH / 2 - 60, kScreenW, 108});
        return;
    }
    if (c != nullptr) KeepPageOnly();
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) RenderRow(c, parts, i);
    const int pages = PageCount();
    if (pages <= 1) return;
    const ui::Rect band{0, kScreenH - kDotsH, kScreenW, kDotsH};
    if (pages > kMaxDots) {
        char text[24];
        std::snprintf(text, sizeof(text), "%d/%d", page_ + 1, pages);
        if (c != nullptr) c->DrawTextIn(band, text, kBlack, ui::Align::Center, kSmall);
        Add(parts, "dots", band);
        return;
    }
    const int width = (pages - 1) * kDotStep + kDot;
    const int x0 = (kScreenW - width) / 2;
    const int y = band.y + (band.h - kDot) / 2;
    if (c != nullptr) {
        for (int i = 0; i < pages; ++i) {
            if (i == page_) {
                c->FillCircle(x0 + i * kDotStep, y, kDot, kBlack);
            } else {
                c->StrokeCircle(x0 + i * kDotStep, y, kDot, 2, kBlack);
            }
        }
    }
    Add(parts, "dots", {x0, y, width, kDot});
}

void EpubShelfView::RenderHeader(ui::Canvas* c, PartList* parts) const {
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
        const int w = ui_font::TextWidth("00:00", kSmall);
        const int right = kScreenW - 16 - status_w - 16;
        if (c != nullptr) c->DrawTextIn({right - w, 0, w, kHeaderH}, text, kBlack, ui::Align::Right, kSmall);
        Add(parts, "clock", {right - w, 12, w, 40});
    }
    const ui::Rect comics = ComicsRect();
    const int icon_x = comics.x + (comics.w - ui::kScreenIconSize) / 2;
    const int icon_y = (kHeaderH - ui::kScreenIconSize) / 2;
    if (c != nullptr) ui::DrawComicsIcon(*c, icon_x, icon_y, kBlack);
    Add(parts, "comics icon", {icon_x, icon_y, ui::kScreenIconSize, ui::kScreenIconSize});
    int left = 16;
    if (home_button_) {
        if (c != nullptr) ui::DrawHomeIcon(*c, left, icon_y, kBlack);
        Add(parts, "home icon", {left, icon_y, ui::kScreenIconSize, ui::kScreenIconSize});
        left += ui::kScreenIconSize + 16;
    }
    const int title_right = comics.x - 8;
    if (AtRoot()) {
        const int w = ui_font::TextWidth("書籍", kLarge, ui_font::Weight::Bold);
        if (c != nullptr) {
            c->DrawTextIn({left, 0, title_right - left, kHeaderH}, "書籍", kBlack, ui::Align::Left, kLarge,
                          ui_font::Weight::Bold);
        }
        Add(parts, "title", {left, 12, w, 40});
    } else {
        constexpr const char* kArrow = "← ";
        const int arrow_w = ui_font::TextWidth(kArrow, kLarge);
        const int name_w = title_right - left - arrow_w;
        const std::string name = FitEnd(BaseName(dir_), name_w);
        if (c != nullptr) {
            c->DrawTextIn({left, 0, arrow_w, kHeaderH}, kArrow, kBlack, ui::Align::Left);
            c->DrawTextIn({left + arrow_w, 0, name_w, kHeaderH}, name.c_str(), kBlack, ui::Align::Left, kSmall);
        }
        Add(parts, "title", {left, 12, arrow_w + ui_font::TextWidth(name.c_str(), kSmall), 40});
    }
    if (c != nullptr) c->FillRect({0, band.h - 2, kScreenW, 2}, kBlack);
}

void EpubShelfView::RenderRow(ui::Canvas* c, PartList* parts, int i) const {
    const Row& row = rows_[i];
    const ui::Rect r = RowRect(i);
    const std::string n = std::to_string(i + 1);
    const ui::Rect cover{kCoverX, r.y + (kRowH - kCoverH) / 2, kCoverW, kCoverH};
    if (c != nullptr && i + 1 < static_cast<int>(rows_.size())) c->FillRect({kSide, r.y + r.h - 1, kScreenW - 2 * kSide, 1}, kRule);
    if (row.entry.dir) {
        if (c != nullptr) DrawFolder(*c, cover);
        Add(parts, "folder picture " + n, cover);
        char count[24] = "";
        if (row.books > 0) std::snprintf(count, sizeof(count), "%d 冊", row.books);
        const int count_w = ui_font::TextWidth(count, kSmall);
        const std::string name = FitEnd(row.entry.name, kTextW - count_w - 16);
        const int y = r.y + (kRowH - ui_font::LineHeight(kSmall)) / 2;
        if (c != nullptr) {
            c->DrawText(kTextX, y, name.c_str(), kBlack, kSmall);
            if (count_w > 0) c->DrawText(kTextX + kTextW - count_w, y, count, kMuted, kSmall);
        }
        Add(parts, "folder name " + n, {kTextX, y, ui_font::TextWidth(name.c_str(), kSmall), ui_font::LineHeight(kSmall)});
        if (count_w > 0) Add(parts, "folder count " + n, {kTextX + kTextW - count_w, y, count_w, ui_font::LineHeight(kSmall)});
        return;
    }
    const std::string title = row.info.title.empty() ? BookTitle(row.entry.name) : row.info.title;
    // The cover: the thumbnail, else a paper label with the title's first characters.
    const ui::Rect frame{cover.x - kBorder, cover.y - kBorder, cover.w + 2 * kBorder, cover.h + 2 * kBorder};
    if (c != nullptr) {
        c->FillRect(frame, kWhite);
        const uint8_t* small = SmallCover(row.entry.path);
        if (small != nullptr) {
            c->DrawPacked(cover.x, cover.y, kCoverW, kCoverH, small);
        } else {
            c->FillRect(cover, kPaper);
            const std::string head = TitleHead(title);
            const int scale = 2;
            const int w = ui_font::TextWidth(head.c_str(), kSmall) * scale;
            const int h = ui_font::LineHeight(kSmall) * scale;
            ui::DrawTextScaled(*c, cover.x + (cover.w - w) / 2, cover.y + (cover.h - h) / 2, head, kBlack, scale);
        }
        c->StrokeRect(frame, kBorder, kBlack);
    }
    Add(parts, "cover " + n, frame);
    const bool bookmark = !last_.empty() && row.entry.path == last_;
    const int mark_x = kScreenW - kSide - kMarkW;
    const int lines_w = bookmark ? kTextW - kMarkW - 12 : kTextW;
    int y = cover.y;
    const std::vector<std::string> lines = TitleLines(title, lines_w);
    for (const std::string& line : lines) {
        if (c != nullptr) c->DrawText(kTextX, y, line.c_str(), kBlack, kSmall);
        y += kLineStep;
    }
    Add(parts, "title " + n, {kTextX, cover.y, lines_w, static_cast<int>(lines.size()) * kLineStep});
    if (!row.info.author.empty()) {
        const std::string author = FitEnd(row.info.author, lines_w);
        if (c != nullptr) c->DrawText(kTextX, y, author.c_str(), kMuted, kSmall);
        Add(parts, "author " + n, {kTextX, y, lines_w, kLineStep});
    }
    // The progress on the cover's bottom line.
    const int py = cover.y + cover.h - ui_font::LineHeight(kSmall);
    if (row.permille < 0) {
        if (c != nullptr) c->DrawText(kTextX, py, "未読", kMuted, kSmall);
        Add(parts, "progress " + n, {kTextX, py, ui_font::TextWidth("未読", kSmall), ui_font::LineHeight(kSmall)});
    } else {
        const bool done = row.permille >= 1000;
        char text[16];
        std::snprintf(text, sizeof(text), "%d%%", row.permille / 10);
        const char* label = done ? "読了" : text;
        const int tw = std::max(ui_font::TextWidth("100%", kSmall), ui_font::TextWidth("読了", kSmall));
        const ui::Rect bar{kTextX, py + (ui_font::LineHeight(kSmall) - kBarH) / 2, kTextW - tw - 16, kBarH};
        if (c != nullptr) {
            c->FillRect(bar, kBarEmpty);
            c->FillRect({bar.x, bar.y, std::clamp(bar.w * row.permille / 1000, 1, bar.w), bar.h}, kBlack);
            c->DrawTextIn({kTextX + kTextW - tw, py, tw, ui_font::LineHeight(kSmall)}, label, kBlack, ui::Align::Right,
                          kSmall);
        }
        Add(parts, "progress " + n, {kTextX, py, kTextW, ui_font::LineHeight(kSmall)});
    }
    if (bookmark) {
        if (c != nullptr) DrawMark(*c, mark_x, r.y);
        Add(parts, "bookmark " + n, {mark_x, r.y, kMarkW, kMarkH});
    }
}

}  // namespace shelf
