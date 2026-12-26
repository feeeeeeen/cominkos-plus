/**
 * @file home_view.h
 * @brief The home screen: the books read lately (docs/home-ja.md 2.).
 *
 * 684 x 1216, portrait:
 *  - the header (64 px): "ホーム" on the left; a "本棚" button, the clock and
 *    the battery on the right;
 *  - the top frame (down to y 746): the selected book. Its large cover
 *    (300 x 420; the bookshelf's thumbnail stretched while there is none) on
 *    the left; on the right its title (small text, up to 5 lines; cut in the
 *    middle when longer, as the bookshelf), its folder (not for a book in
 *    the bookshelf's top folder), "12 / 64 ページ" (or "読了") with a bar and
 *    the percent, when it was read last ("11/28 21:05 に読んだ", when known)
 *    and a "本棚で見る" button. A tap anywhere else in the frame opens it;
 *  - the bottom frame: "最近読んだ本" and the page ("1 / 2"), the covers 120 x
 *    168, 5 x 2 a page (made from the 200 x 280 thumbnails: the area
 *    average), each with a thin progress bar, the selected one in a thick
 *    frame; page dots. A tap selects.
 *
 * The pictures are kept in PSRAM while the screen is used (* docs/home-ja.md): the page's small covers and the
 * selected book's large cover are read and made once, then drawn from
 * memory (a selection, a page drawn again, the frontlight panel, the
 * settings closing). ForgetPictures() drops them (a thumbnail tone change,
 * the card changed); RefreshPictures() tries the missing ones again (a
 * thumbnail or a large cover made in the background).
 * No ESP-IDF beyond the heap and the clock (the host sample draws it).
 */

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "canvas.h"
#include "packed_scale.h"

namespace shelf {

class HomeView {
public:
    static constexpr int kCols = 5;
    static constexpr int kRows = 2;
    static constexpr int kPerPage = kCols * kRows;
    static constexpr int kSmallW = 120; // the bottom frame's covers
    static constexpr int kSmallH = 168;

    struct Book {
        std::string path;
        std::string when = "-"; // "YYYY-MM-DD HH:MM" (recent_books), "-" = unknown
        int page = -1;          // saved place, 0-based (-1: none)
        int page_count = 0;
        // An EPUB (docs/epub-ja.md): its own title and
        // author (the index's; "" = the file name's title), the share read
        // (0..1000, -1 = not known) and the table of contents' entry.
        bool epub = false;
        std::string title;
        std::string author;
        int permille = -1;
        int chapter = 0;
        int chapter_count = 0;
    };

    HomeView() = default;
    ~HomeView();
    HomeView(const HomeView&) = delete;
    HomeView& operator=(const HomeView&) = delete;

    /** @brief Where the pictures come from (default: the card, shelf::LoadThumb() / LoadCover()). */
    using Loader = bool (*)(const std::string& book, uint8_t* packed);
    void SetLoaders(Loader thumb, Loader cover) {
        thumb_loader_ = thumb;
        cover_loader_ = cover;
        ForgetPictures();
    }

    /** @brief The bookshelf's top folder: its books show no folder name. `epub_root`: the EPUB bookshelf's. */
    void SetRoot(const std::string& root, const std::string& epub_root = {}) {
        root_ = root;
        epub_root_ = epub_root;
    }
    /** @brief Whether the header shows the "書籍" button (the EPUB bookshelf has books). */
    void SetBooksButton(bool shown) { books_button_ = shown; }

    /**
     * @brief The history, newest first. The selection stays on the same book
     *        when it is still there; when it is gone, `gone` says where it
     *        goes: the newest (page 1; the count lowered, the history
     *        cleared), or the book now at its place, else the one before (the
     *        selected book removed from the history). Pictures kept for books
     *        still in it stay.
     */
    enum class WhenGone { Newest, SamePlace };
    void SetBooks(std::vector<Book> books, WhenGone gone = WhenGone::Newest);
    const std::vector<Book>& Books() const { return books_; }
    bool Empty() const { return books_.empty(); }

    void SetBattery(int level, bool charging) {
        battery_ = level;
        charging_ = charging;
    }
    void SetClock(int hour, int minute) {
        hour_ = hour;
        minute_ = minute;
    }

    int Selected() const { return selected_; }
    const Book* SelectedBook() const;
    /** @brief Select book `index` (its page shown). False when it is out of range or already selected. */
    bool Select(int index);
    /**
     * @brief Select the newest book (page 1): coming to the screen (*        docs/home-ja.md: the book read last). Going out
     *        and back while on it (a panel, the settings, a sleep) keeps the
     *        selection.
     */
    void SelectNewest() { selected_ = 0; }

    int Page() const { return selected_ / kPerPage; }
    int PageCount() const;
    /** @brief The next / previous page of covers, its first book selected; false at the ends. */
    bool Turn(int delta);

    void Draw(ui::Canvas& canvas) const;
    void DrawHeader(ui::Canvas& canvas) const;
    void DrawTop(ui::Canvas& canvas) const;
    void DrawBottom(ui::Canvas& canvas) const;
    /** @brief One cover of the page shown, its frame, picture, selection and bar (a selection changed). */
    void DrawCell(ui::Canvas& canvas, int index) const;
    ui::Rect HeaderRect() const;
    ui::Rect TopRect() const;
    ui::Rect BottomRect() const;
    /** @brief A cover's area on the page shown, with its selection frame (for an area update). */
    ui::Rect CellArea(int index) const;

    /** @brief Drop the kept pictures (a thumbnail tone change, the card changed, leaving the screen), and the pages drawn ahead. */
    void ForgetPictures();

    // ---- Pages drawn ahead (docs/home-ja.md) ----
    //
    // As the bookshelf's (shelf_view.h): while the screen waits, the next and
    // the previous page of covers are drawn below the header into PSRAM
    // frames, a short step at a time (PrepareStep(), from the main loop): a
    // page shows its first book selected (Turn() selects it), so the top
    // frame is drawn too. Turn() to such a page finishes what is left of it;
    // TakePrepared() then copies it below the header: the same pixels as
    // DrawTop() and DrawBottom() give. What may change a page
    // (InvalidatePrepared(), SetBooks(), ForgetPictures()) makes them stale.

    /** @brief One short step (one small cover read, the large cover read, or the drawing). False: nothing to do. */
    bool PrepareStep();
    /** @brief Free the pages drawn ahead (leaving the screen, a sleep). */
    void DropPrepared();
    /** @brief What was drawn ahead may be out of date (a picture made, ...). */
    void InvalidatePrepared() { ++gen_; }
    /**
     * @brief After Turn() to a page drawn ahead: its picture below the header
     *        into `frame` (the canvas's, kFrameBytes; the header is left as it is).
     * @return False when it was not drawn ahead (then DrawTop() and DrawBottom())
     */
    bool TakePrepared(uint8_t* frame);
    /** @brief The page's pictures not there yet (small covers, the top's): the worker has some to make. */
    int MissingPictures() const;

    static constexpr size_t kFrameBytes = static_cast<size_t>(1216) / 2 * 684;

    /** @brief The last Turn()'s page: drawn ahead (Ready), finished at the turn (Finished, `finished` steps), or not. */
    enum class Ahead : uint8_t { None, Ready, Finished };
    struct AheadStats {
        Ahead ahead = Ahead::None;
        int finished = 0;
        int finish_ms = 0; // the steps left, done at the turn
        int copy_ms = 0;   // TakePrepared()'s copy
    };
    const AheadStats& LastAhead() const { return ahead_stats_; }
    /**
     * @brief Try the pictures shown but missing again (a thumbnail or a large
     *        cover was made): the page's covers without a thumbnail, the
     *        selected book's large cover when it is stretched or missing.
     *        Reads the card only for those.
     * @return kTop and / or kBottom: what changed on the screen (0: nothing; no redraw)
     */
    enum Section : int { kHeader = 1, kTop = 2, kBottom = 4 };
    int RefreshPictures();

    /** @brief Times of the last Draw*() (for the log): pictures read and made, and the whole draw. */
    struct DrawStats {
        int thumbs_read = 0;  // small covers made (thumbnail read + shrunk)
        int thumbs_kept = 0;  // small covers drawn from memory
        int thumb_ms = 0;     // reading them
        int shrink_ms = 0;    // shrinking them
        int cover_ms = 0;     // the large cover: read (and stretched when there is none)
        bool cover_kept = false;
        int total_ms = 0;
    };
    const DrawStats& LastStats() const { return stats_; }

    enum class HitKind { None, Shelf, Books, Open, ShowInShelf, Book };
    struct Hit {
        HitKind kind = HitKind::None;
        int index = -1; // Book: the history's index
    };
    /** @brief What a tap at portrait (x, y) hits. */
    Hit HitTest(int x, int y) const;
    /**
     * @brief What a plain tap at portrait (x, y) does: HitTest(), but a tap on
     *        the bottom frame's selected cover opens it as the top frame does
     *        (Open; 2026-11-29, docs/home-ja.md). A hold
     *        (the book's menu) still uses HitTest().
     */
    Hit TapTarget(int x, int y) const;

    /** @brief The page's books (their thumbnails), and every book's large cover (the worker makes the missing). */
    std::vector<std::string> WantedThumbs() const;
    std::vector<std::string> Paths() const;

    /** @brief Everything drawn and where (named), for the layout checks of the host sample. */
    std::vector<std::pair<std::string, ui::Rect>> Parts() const;

private:
    using PartList = std::vector<std::pair<std::string, ui::Rect>>;
    // A small cover kept: its book, the picture (PSRAM; nullptr when the
    // book has no thumbnail yet: its title is drawn).
    struct Small {
        std::string path;
        uint8_t* packed = nullptr;
    };
    // The top frame's picture kept: the large cover, or the thumbnail stretched.
    struct Top {
        std::string path;
        uint8_t* packed = nullptr;
        bool large = false;
    };

    void Render(ui::Canvas* canvas, int sections, PartList* parts) const;
    void RenderHeader(ui::Canvas* c, PartList* parts) const;
    void RenderTop(ui::Canvas* c, PartList* parts) const;
    void RenderBottom(ui::Canvas* c, PartList* parts) const;
    void RenderCell(ui::Canvas* c, PartList* parts, int index) const;
    ui::Rect ShelfButtonRect() const;
    ui::Rect BooksButtonRect() const;
    ui::Rect ShowButtonRect() const;
    ui::Rect CoverRect() const;
    ui::Rect ThumbRect(int index) const;
    const uint8_t* SmallCover(const std::string& path) const; // kept, else read and made (nullptr: none)
    void KeepPageOnly() const;                                // drop the small covers of other pages
    const Top& TopPicture(const std::string& path) const;
    bool LoadTop(Top& top) const;

    // A page drawn ahead: its frame (below the header), its top picture.
    struct Prep {
        int page = -1;
        uint32_t gen = 0;
        uint8_t* frame = nullptr;
        Top top;
        int step = 0;          // 0 the base; 1..n the small covers; n+1 the top's; n+2 the drawing
        int steps = 0;         // done (for the log)
        int64_t busy_us = 0;
        int64_t started_us = 0;
        int read = 0;          // small covers read from the card
    };
    int PageBooks(int page) const;
    void DropMissingSmalls(int page) const;
    bool PrepDone(const Prep& prep) const;
    bool StepPrep(Prep& prep);
    void ResetPrep(Prep& prep, int page);
    void ReleaseAdopted();
    int KeepCenter() const { return keep_center_ >= 0 ? keep_center_ : Page(); }

    std::vector<Book> books_;
    int selected_ = 0;
    std::string root_;
    std::string epub_root_;
    bool books_button_ = false;
    int battery_ = -1;
    bool charging_ = false;
    int hour_ = -1;
    int minute_ = -1;
    Loader thumb_loader_ = nullptr;
    Loader cover_loader_ = nullptr;
    mutable std::vector<Small> smalls_;
    mutable Top top_;
    mutable DrawStats stats_;
    // Pages drawn ahead.
    uint32_t gen_ = 1;
    Prep prep_[2];
    int adopted_ = -1;       // prep_ taken by the last Turn(), for TakePrepared()
    int last_delta_ = 1;
    int keep_center_ = -1;   // while a page is drawn ahead: the page shown (its pictures and its neighbours' kept)
    AheadStats ahead_stats_;
};

/** @brief The folder name shown for a book: its folder's, "" in the bookshelf's top folder. */
std::string HomeFolderName(const std::string& book, const std::string& root);


} // namespace shelf
