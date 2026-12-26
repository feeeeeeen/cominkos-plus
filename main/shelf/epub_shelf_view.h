/**
 * @file epub_shelf_view.h
 * @brief The EPUB bookshelf, "書籍" (docs/epub-ja.md):
 *        one folder as pages of a list, a book
 *        or a folder a row, 8 rows a page.
 *
 * 684 x 1216, portrait:
 *  - the header (64 px): the house (to the home screen, when it has books)
 *    and "書籍" at the top folder, or "← <folder>" in a subfolder (tap it
 *    to go up); on the right the comics' bookshelf (its icon), the clock
 *    and the battery;
 *  - 8 rows of 138 px: a book's small cover (84 x 118: its thumbnail, else
 *    a paper label with the title's first characters), its title (up to 2
 *    lines), its author (gray), its progress (a bar and the percent, "読了",
 *    or "未読"); the book read last carries a bookmark at the row's right.
 *    A folder: its picture, its name and the books right inside it;
 *  - the page dots at the bottom (as the comics' bookshelf: a tap on them
 *    opens the page slider).
 *
 * Folders first, then books, in natural order (ListEpubFolder()). The
 * titles and authors come from the index (InfoFn; the file name's title
 * until the book is read), the progress from the saved places (ProgressFn),
 * the small covers from the thumbnails (Loader), kept in PSRAM while the
 * page is shown. The view only lays itself out and draws; app_main updates
 * the panel. No ESP-IDF beyond the heap, the log and the clock (the host
 * test builds it).
 */
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "canvas.h"
#include "library.h"

namespace shelf {

class EpubShelfView {
public:
    static constexpr int kRows = 8;
    static constexpr int kPerPage = kRows;
    static constexpr int kCoverW = 84;  // the row's small cover
    static constexpr int kCoverH = 118;
    /** @brief How far up from the bottom edge a tap opens the page slider (as the comics' bookshelf). */
    static constexpr int kPagesTapH = 64;

    struct BookInfo {
        std::string title;  // "" = not known yet (the file name's title is shown)
        std::string author;
        bool known = false;     // the book was read for the index
        bool cover = false;     // it has a cover picture (a thumbnail may come)
    };
    using InfoFn = bool (*)(const std::string& book, BookInfo* info);
    /** @brief The share read (0..1000), false when never opened. */
    using ProgressFn = bool (*)(const std::string& book, int* permille);
    using Loader = bool (*)(const std::string& book, uint8_t* packed);

    EpubShelfView() = default;
    ~EpubShelfView();
    EpubShelfView(const EpubShelfView&) = delete;
    EpubShelfView& operator=(const EpubShelfView&) = delete;

    void SetSources(InfoFn info, ProgressFn progress, Loader thumb) {
        info_ = info;
        progress_ = progress;
        thumb_ = thumb;
        ForgetPictures();
    }
    void SetRoot(const std::string& root) { root_ = root; }
    const std::string& Root() const { return root_; }
    /** @brief List `dir` and show page `page` (clamped). False when it cannot be read. */
    bool Load(const std::string& dir, int page = 0);
    bool Reload() { return Load(dir_, page_); }
    /** @brief Show the page holding this entry. */
    void ShowEntry(const std::string& path);
    const std::string& Dir() const { return dir_; }
    int Page() const { return page_; }
    int PageCount() const;
    bool AtRoot() const { return dir_ == root_; }
    bool Listed() const { return listed_; }
    bool Turn(int delta);
    bool GoToPage(int page);
    bool Up();
    /** @brief Page `page`'s first entry's name, as shown (for the page slider). */
    std::string FirstName(int page) const;

    /** @brief The book with the bookmark (the EPUB read last; "" = none). */
    void SetLastBook(const std::string& book) { last_ = book; }
    void SetHomeButton(bool shown) { home_button_ = shown; }
    void SetBattery(int level, bool charging) {
        battery_ = level;
        charging_ = charging;
    }
    void SetClock(int hour, int minute) {
        hour_ = hour;
        minute_ = minute;
    }

    enum class HitKind { None, Book, Folder, Up, Pages, Home, Comics };
    struct Hit {
        HitKind kind = HitKind::None;
        std::string path;
    };
    Hit HitTest(int x, int y) const;

    /** @brief The page's books (their index lines and thumbnails: the worker makes the missing). */
    std::vector<std::string> WantedBooks() const;
    /**
     * @brief Ask the sources again for the page's rows (the worker read a
     *        book for the index or made a thumbnail).
     * @return True when a row changed (redraw)
     */
    bool Refresh();
    /** @brief Drop the kept small covers (a thumbnail tone change, the card changed, leaving the screen). */
    void ForgetPictures();
    /** @brief Forget the folders' book counts (the card changed). */
    void ForgetCounts() { counts_.clear(); }

    void Draw(ui::Canvas& canvas) const;
    void DrawHeader(ui::Canvas& canvas) const;
    ui::Rect HeaderRect() const;
    ui::Rect RowRect(int i) const;
    /** @brief Everything drawn and where (named), for the layout checks of the host test. */
    std::vector<std::pair<std::string, ui::Rect>> Parts() const;
    /** @brief The last Draw()'s time and its pictures (for the log). */
    struct DrawStats {
        int pictures_made = 0;  // small covers read and shrunk
        int pictures_kept = 0;
        int total_ms = 0;
    };
    const DrawStats& LastStats() const { return stats_; }

private:
    using PartList = std::vector<std::pair<std::string, ui::Rect>>;
    struct Row {
        Entry entry;
        BookInfo info;
        int permille = -1;  // -1 = never opened
        int books = -1;     // folders: books right inside
    };
    struct Small {
        std::string path;
        uint8_t* packed = nullptr;  // nullptr: no thumbnail (the label is drawn)
    };
    void BuildRows();
    int CountBooks(const std::string& folder);
    void Render(ui::Canvas* c, PartList* parts) const;
    void RenderHeader(ui::Canvas* c, PartList* parts) const;
    void RenderRow(ui::Canvas* c, PartList* parts, int i) const;
    const uint8_t* SmallCover(const std::string& path) const;
    void KeepPageOnly() const;
    ui::Rect ComicsRect() const;

    std::string root_;
    std::string dir_;
    int page_ = 0;
    bool listed_ = false;
    std::vector<Entry> entries_;
    std::vector<Row> rows_;
    std::map<std::string, int> counts_;
    std::string last_;
    bool home_button_ = false;
    int battery_ = -1;
    bool charging_ = false;
    int hour_ = -1;
    int minute_ = -1;
    InfoFn info_ = nullptr;
    ProgressFn progress_ = nullptr;
    Loader thumb_ = nullptr;
    mutable std::vector<Small> smalls_;
    mutable DrawStats stats_;
};

/** @brief The first characters of a title for a book's label (1 or 2: two when they are narrow). */
std::string TitleHead(const std::string& title);

}  // namespace shelf
