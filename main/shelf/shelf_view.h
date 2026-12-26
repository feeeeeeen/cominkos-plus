/**
 * @file shelf_view.h
 * @brief The bookshelf screen (docs/shelf-ja.md): one
 *        folder as pages of 3 x 3 covers.
 *
 * Folders come first, then books, both in natural order
 * (docs/shelf-ja.md 2.). A book shows its thumbnail (or its title
 * when it has none yet) with a shadow, a reading progress bar and its title
 * below; a folder shows the cover of its first usable book in a frame with
 * a tab at the top left, its name and the number of books right inside it.
 * The book opened last, and every folder holding it, carries a bookmark at
 * the top right. The header shows "本棚" at the top folder, or the folder's
 * name in a subfolder (tap it to go up), and the battery; the pages are
 * dots at the bottom ("3/20" past 12 pages).
 *
 * The view only lays itself out and draws into a canvas; app_main decides
 * how to update the panel.
 */

#pragma once

#include <map>
#include <string>
#include <vector>

#include "canvas.h"
#include "folder_cover.h"
#include "library.h"
#include "thumbs.h"

namespace shelf {

class ShelfView {
public:
    static constexpr int kCols = 3;
    static constexpr int kRows = 3;
    static constexpr int kPerPage = kCols * kRows;

    ShelfView() = default;
    ~ShelfView() { DropPrepared(); }
    ShelfView(const ShelfView&) = delete;
    ShelfView& operator=(const ShelfView&) = delete;

    /** @brief The shelf's top folder (going up stops there). */
    void SetRoot(const std::string& root) { root_ = root; }
    const std::string& Root() const { return root_; }

    /** @brief List `dir` and show page `page` (clamped). False when it cannot be read. */
    bool Load(const std::string& dir, int page = 0);

    /** @brief List the current folder again, keeping the page (after a book or the PC changed things). */
    bool Reload() { return Load(dir_, page_); }

    /** @brief Show the page holding this entry (after closing a book). */
    void ShowEntry(const std::string& path);

    const std::string& Dir() const { return dir_; }
    int Page() const { return page_; }
    int PageCount() const;
    bool AtRoot() const { return dir_ == root_; }

    /** @brief Next / previous page; false at the ends. */
    bool Turn(int delta);

    /** @brief Show page `page` (clamped) of the listed folder, without listing it again; false when it is shown. */
    bool GoToPage(int page);

    /**
     * @brief The name of page `page`'s first entry, as the bookshelf shows it
     *        (DisplayName(): a book's title, a folder's name); "" when none.
     *        From the listing in memory (no card access). For the page slider.
     */
    std::string FirstName(int page) const;

    /** @brief How far up from the bottom edge a tap opens the page slider (the dots band is 28 px). */
    static constexpr int kPagesTapH = 64;

    /** @brief Go to the parent folder (showing the page with the folder left); false at the root. */
    bool Up();

    // Pages: the page dots at the bottom (kPagesTapH, with 2 pages or more):
    // the page slider (docs/shelf-ja.md).
    // Home: the house at the header's left (SetHomeButton()), the way to
    // the home screen (docs/home-ja.md).
    // Epub: the books icon left of the clock (SetEpubButton()), the way to
    // the EPUB bookshelf "書籍" (docs/epub-ja.md;
    // shown while its folder has EPUBs).
    enum class HitKind { None, Book, Folder, Up, Pages, Home, Epub };
    struct Hit {
        HitKind kind = HitKind::None;
        std::string path;
    };
    /** @brief What a tap at portrait (x, y) hits. */
    Hit HitTest(int x, int y) const;

    /** @brief Books whose thumbnails the visible page needs (books and folder covers). */
    std::vector<std::string> WantedThumbs() const;

    /**
     * @brief Pick folder covers again where the chosen book's thumbnail
     *        failed (after the thumbnail worker gave up on one).
     * @return True when a cover changed (redraw; the wanted list changed too)
     */
    bool RefreshCovers();

    /** @brief Forget remembered folder covers and book counts (the card's contents may have changed). */
    void ForgetCovers() {
        folder_cover::Invalidate(); // the PC may have changed the record too
        covers_.clear();
        counts_.clear();
        ++gen_; // the pages drawn ahead too
    }

    void Draw(ui::Canvas& canvas) const;

    // ---- Pages drawn ahead (docs/shelf-ja.md) ----
    //
    // While the bookshelf waits, pages around it are drawn into PSRAM
    // frames, a short step at a time (PrepareStep(), from the main loop):
    // two pages the way of the last turn, then one the other way
    // (docs/shelf-ja.md). Pages still in that
    // window after a turn are kept. Turn() / GoToPage() to such a page finish what is left of
    // it and take its tiles; TakePrepared() then copies its frame and draws
    // the header over it: the same pixels Draw() gives. Anything that may
    // change what a page shows (InvalidatePrepared(), Load(), a cover picked
    // again) makes the drawn pages stale; they are drawn again.

    /**
     * @brief One short step of drawing a page ahead (the base, a tile's
     *        data, or a tile's drawing: one thumbnail read at most).
     * @return False when there is nothing left to do (or no memory)
     */
    bool PrepareStep();
    /** @brief Free the frames drawn ahead (leaving the bookshelf, before a book opens or a sleep). */
    void DropPrepared();
    /** @brief What was drawn ahead may be out of date (a thumbnail made, the history changed, ...). */
    void InvalidatePrepared() { ++gen_; }
    /**
     * @brief After Turn() / GoToPage() to a page drawn ahead: its frame into
     *        `frame` (the canvas's, kFrameBytes) and the header drawn over it.
     * @return False when the page was not drawn ahead (then Draw())
     */
    bool TakePrepared(ui::Canvas& canvas, uint8_t* frame);
    /** @brief Thumbnails the last Draw() did not find (not failed before): the worker has some to make. */
    int MissingThumbs() const { return stats_.missing; }

    /** @brief The bytes of a frame (684 x 1216, 4 bpp). */
    static constexpr size_t kFrameBytes = static_cast<size_t>(1216) / 2 * 684;

    /** @brief How many pages are drawn ahead at most (the window). */
    static constexpr int kPrepSlots = 3;

    /**
     * @brief Where the work on a page's tiles went (the log lines,
     *        docs/shelf-ja.md): microseconds summed.
     */
    struct Times {
        int books = 0;           // book tiles made: their progress files read
        int progress_found = 0;  // ... of which had one
        int progress_remembered = 0; // ... not read again (remembered on this visit of the bookshelf)
        int64_t progress_us = 0;
        int folders = 0;         // folder tiles made
        int covers_picked = 0;   // folder covers not remembered: picked on the card
        int64_t cover_us = 0;    // PickCover(), remembered ones too
        int counts_listed = 0;   // book counts not remembered: the folder listed
        int64_t count_us = 0;    // CountBooks(), remembered ones too
        int drawn = 0;           // tiles drawn
        int thumbs = 0;          // thumbnails read
        ThumbLoadTimes load;     // LoadThumbTimed()'s name, open, read (missing ones too)
        int64_t draw_us = 0;     // drawing the tiles, LoadThumb() included
        void Add(const Times& o);
        Times Minus(const Times& o) const;
    };
    /** @brief "progress 6/9 (0 remembered) 41 ms, covers 1/3 52 ms, counts 0/3 0 ms, thumbs 9/9: name 12 open 190 read 31 ms, draw 260 ms". */
    static void FormatTimes(const Times& t, char* out, size_t size);

    /** @brief Where the last shown page's time went (the "bookshelf shown" log line). */
    enum class Ahead : uint8_t { None, Ready, Finished };
    struct Stats {
        int tiles_ms = 0;   // the page's tiles (progress files, folder covers and counts), or finishing a page drawn ahead
        int draw_ms = 0;    // Draw(), or TakePrepared()'s copy
        int missing = 0;    // see MissingThumbs()
        Ahead ahead = Ahead::None;
        int finished = 0;   // Ahead::Finished: steps done at the turn
        int kept = 0;       // pages drawn ahead in the window when the page was shown (this one included)
        // The work for the page shown, done at the turn and in Draw()
        // (Ahead::Ready: none; Finished: the steps left, done at the turn).
        Times times;
    };
    const Stats& LastStats() const { return stats_; }

    /**
     * @brief Battery shown in the header's status area (level 0..100, -1 =
     *        unknown); set before Draw() / DrawHeader().
     */
    void SetBattery(int level, bool charging) {
        battery_ = level;
        charging_ = charging;
    }
    /**
     * @brief The clock left of the battery ("21:05"; hour -1 = not set, not
     *        shown); set before Draw() / DrawHeader().
     */
    void SetClock(int hour, int minute) {
        hour_ = hour;
        minute_ = minute;
    }
    /** @brief Whether the header shows the house (the home screen has books to show). */
    void SetHomeButton(bool shown) { home_button_ = shown; }
    bool HomeButton() const { return home_button_; }
    /** @brief Whether the header shows the EPUB bookshelf's icon. */
    void SetEpubButton(bool shown) { epub_button_ = shown; }
    /** @brief The header band (title or folder name, clock, battery). */
    ui::Rect HeaderRect() const;
    /** @brief Draw the header band alone (e.g. the battery level changed). */
    void DrawHeader(ui::Canvas& canvas) const;

private:
    struct Tile {
        Entry entry;
        std::string cover;  // book whose thumbnail is shown ("" = none)
        int page = -1;      // saved place (books), -1 = never opened
        int page_count = 0;
        int books = -1;     // folders: books right inside (-1 = not counted)
    };

    // A page drawn ahead: its frame (header band left white), its tiles.
    struct Prep {
        int page = -1;       // -1 = none
        uint32_t gen = 0;    // gen_ when it was started
        uint8_t* frame = nullptr;
        std::vector<Tile> tiles;
        size_t built = 0;    // tiles made
        size_t drawn = 0;    // tiles drawn
        bool based = false;  // filled, page dots drawn, bookmark book read
        std::string last;    // the bookmark's book
        int missing = 0;     // thumbnails not found (as Stats::missing)
        Times times;         // the work of its steps
        int steps = 0;       // steps done
        int64_t busy_us = 0; // their time
        int64_t started_us = 0; // when its first step ran
    };

    void BuildTiles();
    Tile MakeTile(size_t entry, Times* times);
    size_t TileCount(int page) const;
    /** @brief Sets page_ (in range, not the shown one): the tiles from a page drawn ahead, else built. */
    void SetPage(int page);
    /** @brief One step on `prep` (allocating its frame first); false when it is complete or no memory. */
    bool StepPrep(Prep& prep);
    bool PrepDone(const Prep& prep) const;
    void ReleaseAdopted();
    std::string PickCover(const std::string& folder);
    int CountBooks(const std::string& folder);
    ui::Rect CellRect(int index) const;
    ui::Rect CoverRect(int index) const;
    /** @return Whether the thumbnail was read */
    bool DrawTile(ui::Canvas& canvas, const Tile& tile, int index, uint8_t* thumb, bool bookmark,
                  Times* times) const;
    /** @brief The pages wanted in the window now, in drawing order (-1: none). */
    void Window(int targets[kPrepSlots]) const;
    bool InWindow(const Prep& prep, const int targets[kPrepSlots]) const;
    void DrawPageDots(ui::Canvas& canvas, int page) const;
    /** @brief The book opened last, when it is still there (the bookmarks), "" otherwise. */
    static std::string BookmarkBook();
    static bool Bookmarked(const Tile& tile, const std::string& last);
    void DrawBattery(ui::Canvas& canvas, int right) const;

    std::string root_;
    std::string dir_;
    int page_ = 0;
    bool listed_ = false; // the folder could be read
    bool home_button_ = false;
    bool epub_button_ = false;
    /** @brief Where the EPUB bookshelf's icon goes (left of the clock and the battery). */
    ui::Rect EpubRect() const;
    int battery_ = -1;    // header status: level 0..100, -1 = unknown
    bool charging_ = false;
    int hour_ = -1;       // header clock, -1 = not shown
    int minute_ = -1;
    std::vector<Entry> entries_;
    std::vector<Tile> tiles_; // the visible page
    std::map<std::string, std::string> covers_; // folder -> cover book
    std::map<std::string, int> counts_;          // folder -> books right inside
    struct Progress {
        bool found = false;
        int page = 0;
        int count = 0;
    };
    std::map<std::string, Progress> progress_;   // book -> place read (DropPrepared() forgets)

    // Pages drawn ahead.
    uint32_t gen_ = 1;      // changes when what a page shows may have changed
    Prep prep_[kPrepSlots];
    uint8_t* prep_thumb_ = nullptr; // one thumbnail's room for drawing them
    int adopted_ = -1;      // prep_ taken by the last SetPage(), for TakePrepared()
    int last_delta_ = 1;    // the last turn's way: that neighbour is drawn first
    mutable Stats stats_;
};

} // namespace shelf
