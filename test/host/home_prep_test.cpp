// home_prep_test.exe: the home screen's pages drawn ahead (main/shelf/home_view,
// docs/home-ja.md).
//
// A history of 25 books (3 pages), pictures from loaders in memory (patterns
// made from the path; no card). Checks that a page drawn ahead and taken at
// a turn gives the same frame, byte for byte, as a fresh view drawing that
// page at once (next, previous, the ends, a page finished at the turn), that
// the header is left as it was, and that what may change a page (a picture
// made, the history read again, the pictures forgotten, the frames dropped)
// does not show a stale one.

#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <direct.h>

#include "canvas.h"
#include "home_view.h"
#include "thumbs.h"

namespace viewer {
// comic_reader.cc (panel code) is not built here (thumbs.cc asks for it).
bool ReaderEnsureDataDir() {
    _mkdir(READER_DATA_DIR);
    return true;
}
} // namespace viewer

namespace {

constexpr int kW = 684;
constexpr int kH = 1216;
using Bytes = std::vector<uint8_t>;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

// The pictures there (paths); a pattern from the path's hash.
std::set<std::string> g_thumbs;
std::set<std::string> g_covers;
int g_reads = 0;

void Fill(const std::string& path, uint8_t* packed, size_t bytes) {
    uint32_t h = 2166136261u;
    for (char c : path) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
    for (size_t i = 0; i < bytes; ++i) {
        h = h * 1103515245u + 12345u;
        packed[i] = static_cast<uint8_t>(h >> 16);
    }
}

bool Thumb(const std::string& book, uint8_t* packed) {
    ++g_reads;
    if (g_thumbs.count(book) == 0) return false;
    Fill(book, packed, shelf::kThumbBytes);
    return true;
}

bool Cover(const std::string& book, uint8_t* packed) {
    ++g_reads;
    if (g_covers.count(book) == 0) return false;
    Fill(book + "#cover", packed, shelf::kCoverBytes);
    return true;
}

std::vector<shelf::HomeView::Book> History(int count, int read_offset = 0) {
    std::vector<shelf::HomeView::Book> books;
    for (int i = 0; i < count; ++i) {
        shelf::HomeView::Book b;
        char name[96];
        std::snprintf(name, sizeof(name), "/sdcard/comics/Series %c/Book %02d.cbz", 'A' + i % 4, i + 1);
        b.path = name;
        b.when = "2026-11-29 10:00";
        b.page = (i * 7 + read_offset) % 40;
        b.page_count = 40;
        books.push_back(b);
    }
    return books;
}

void Setup(shelf::HomeView& v, const std::vector<shelf::HomeView::Book>& books) {
    v.SetLoaders(Thumb, Cover);
    v.SetRoot("/sdcard/comics");
    v.SetBattery(72, false);
    v.SetClock(9, 41);
    v.SetBooks(books);
}

// A fresh view drawing page `page` at once (its first book selected).
Bytes Reference(const std::vector<shelf::HomeView::Book>& books, int page) {
    shelf::HomeView r;
    Setup(r, books);
    for (int i = 0; i < page; ++i) r.Turn(+1);
    Bytes bytes(shelf::HomeView::kFrameBytes, 0x33);
    ui::Canvas canvas(bytes.data(), kH, kW);
    r.Draw(canvas);
    return bytes;
}

// What ShowHomeBody() leaves after a turn: the screen before (its header),
// then the page drawn ahead, or DrawTop() and DrawBottom().
Bytes Shown(shelf::HomeView& v, const Bytes& before, bool* took) {
    Bytes bytes = before;
    ui::Canvas canvas(bytes.data(), kH, kW);
    *took = v.TakePrepared(bytes.data());
    if (!*took) {
        v.DrawTop(canvas);
        v.DrawBottom(canvas);
    }
    return bytes;
}

int RunAll(shelf::HomeView& v) {
    int steps = 0;
    while (v.PrepareStep() && steps < 1000) ++steps;
    return steps;
}

const char* Name(shelf::HomeView::Ahead a) {
    switch (a) {
        case shelf::HomeView::Ahead::None: return "none";
        case shelf::HomeView::Ahead::Ready: return "ready";
        case shelf::HomeView::Ahead::Finished: return "finished";
    }
    return "?";
}

// The screen as shown now (a full Draw()), then a turn compared with the reference.
Bytes g_screen;

void Show(shelf::HomeView& v) {
    g_screen.assign(shelf::HomeView::kFrameBytes, 0x77);
    ui::Canvas canvas(g_screen.data(), kH, kW);
    v.Draw(canvas);
}

void TurnAndCompare(shelf::HomeView& v, const std::vector<shelf::HomeView::Book>& books, int delta,
                    shelf::HomeView::Ahead want, const std::string& what) {
    const bool turned = v.Turn(delta);
    bool took = false;
    g_screen = Shown(v, g_screen, &took);
    const shelf::HomeView::Ahead got = v.LastAhead().ahead;
    Check(turned && got == want && took == (want != shelf::HomeView::Ahead::None),
          what + ": page " + std::to_string(v.Page() + 1) + ", ahead " + Name(got) + " (want " + Name(want) + ")");
    Check(g_screen == Reference(books, v.Page()), what + ": the same frame as drawn at once (the header kept)");
    Check(v.Selected() == v.Page() * shelf::HomeView::kPerPage, what + ": its first book selected");
}

} // namespace

int main() {
    std::vector<shelf::HomeView::Book> books = History(25);
    for (int i = 0; i < 25; ++i) {
        if (i != 13) g_thumbs.insert(books[i].path); // book 14 (page 2) has no thumbnail yet
        if (i != 10) g_covers.insert(books[i].path); // book 11 (page 2's first) has no large cover yet
    }

    shelf::HomeView v;
    Setup(v, books);
    Check(v.PageCount() == 3, "25 books: 3 pages");
    Show(v);
    int steps = RunAll(v);
    Check(steps == 1 + 10 + 2, "page 1: page 2 drawn ahead in 13 steps (base, 10 small covers, top, drawing): " +
                                   std::to_string(steps));
    Check(RunAll(v) == 0, "nothing more (no page before page 1)");
    TurnAndCompare(v, books, +1, shelf::HomeView::Ahead::Ready, "1 -> 2");

    steps = RunAll(v);
    Check(steps == 1 + 5 + 2 + 1 + 10 + 2, "page 2: pages 3 (5 books) and 1 drawn ahead (" + std::to_string(steps) + ")");
    TurnAndCompare(v, books, +1, shelf::HomeView::Ahead::Ready, "2 -> 3 (the last page, 5 books)");
    RunAll(v);
    TurnAndCompare(v, books, -1, shelf::HomeView::Ahead::Ready, "3 -> 2");

    // Partly drawn ahead: finished at the turn.
    v.Turn(-1);
    Show(v);
    v.DropPrepared();
    for (int i = 0; i < 5; ++i) v.PrepareStep();
    TurnAndCompare(v, books, +1, shelf::HomeView::Ahead::Finished, "1 -> 2, 5 of 13 steps done ahead");
    Check(v.LastAhead().finished == 8, "the 8 steps left done at the turn: " + std::to_string(v.LastAhead().finished));

    // A picture made after page 2 was drawn ahead (its thumbnail, its first
    // book's large cover): without saying so it would be stale ...
    v.Turn(-1);
    Show(v);
    RunAll(v);
    g_thumbs.insert(books[13].path);
    g_covers.insert(books[10].path);
    {
        v.Turn(+1);
        bool took = false;
        const Bytes stale = Shown(v, g_screen, &took);
        Check(took && stale != Reference(books, 1), "without InvalidatePrepared() the stale page would show");
        v.ForgetPictures();
        v.Turn(-1);
        Show(v);
    }
    g_thumbs.erase(books[13].path);
    g_covers.erase(books[10].path);
    v.ForgetPictures();
    Show(v);
    RunAll(v);
    g_thumbs.insert(books[13].path);
    g_covers.insert(books[10].path);
    // ... and with InvalidatePrepared() (PollThumbs() on a thumbnail or a large cover made), drawn at once.
    v.InvalidatePrepared();
    TurnAndCompare(v, books, +1, shelf::HomeView::Ahead::None, "1 -> 2 after pictures came (invalidated)");
    RunAll(v);
    TurnAndCompare(v, books, -1, shelf::HomeView::Ahead::Ready, "2 -> 1, drawn ahead again after it");

    // A thumbnail that came while its page was a neighbour, then a turn to it
    // drawn at once: read again (not the title kept from before).
    g_thumbs.erase(books[20].path);
    v.ForgetPictures();
    Show(v);
    v.Turn(+1);
    {
        ui::Canvas canvas(g_screen.data(), kH, kW);
        v.DrawTop(canvas);
        v.DrawBottom(canvas); // page 2 shown: page 3's pictures not read yet
    }
    RunAll(v); // page 3 drawn ahead: book 21 without its thumbnail (kept so)
    g_thumbs.insert(books[20].path);
    v.InvalidatePrepared();
    TurnAndCompare(v, books, +1, shelf::HomeView::Ahead::None, "2 -> 3 after its thumbnail came: read again");

    // The history read again (a book read, one removed, the count): stale.
    v.Turn(-1);
    v.Turn(-1);
    Show(v);
    RunAll(v);
    books = History(25, 3); // other places read
    v.SetBooks(books);
    Show(v);
    TurnAndCompare(v, books, +1, shelf::HomeView::Ahead::None, "1 -> 2 after the history was read again");

    // Forgotten pictures, dropped frames.
    v.Turn(-1);
    Show(v);
    RunAll(v);
    v.ForgetPictures();
    TurnAndCompare(v, books, +1, shelf::HomeView::Ahead::None, "1 -> 2 after ForgetPictures()");
    v.Turn(-1);
    Show(v);
    RunAll(v);
    v.DropPrepared();
    TurnAndCompare(v, books, +1, shelf::HomeView::Ahead::None, "1 -> 2 after DropPrepared()");

    // One page: nothing to draw ahead.
    {
        shelf::HomeView one;
        Setup(one, History(7));
        Check(RunAll(one) == 0, "7 books (one page): nothing drawn ahead");
    }

    // The page's pictures missing (the worker makes them first).
    {
        shelf::HomeView m;
        Setup(m, books);
        Check(m.MissingPictures() == 11, "nothing drawn yet: 10 small covers and the top missing (" +
                                             std::to_string(m.MissingPictures()) + ")");
        Bytes b(shelf::HomeView::kFrameBytes, 0);
        ui::Canvas canvas(b.data(), kH, kW);
        m.Draw(canvas);
        Check(m.MissingPictures() == 0, "drawn: none missing");
    }

    std::printf("%s (%d failure%s)\n", g_failures == 0 ? "PASS" : "FAILED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
