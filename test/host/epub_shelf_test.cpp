// epub_shelf_test: stage E4 (docs/epub-ja.md) on the PC.
//
//   epub_shelf_test WORK_DIR [OUT_DIR]
//
// The EPUB bookshelf's index (main/shelf/epub_index: the file's lines, the
// fresh / stale rule, put and written again), the places read with the
// share and the chapter (components/epub/position), the role ホーム's order
// (main/app/screen_cycle.h), the history with both kinds of books
// (main/shelf/recent_books: each bookshelf's bookmark), the EPUB bookshelf's
// list (main/shelf/epub_shelf_view: rows inside the screen and their own
// row, nothing overlapping, the taps, the pages), the home screen with
// EPUBs (main/shelf/home_view), the text cover (main/ui/text_cover) and the
// large font (every fixed text these screens draw large is in it). With
// OUT_DIR: PGMs of the screens. Made-up titles only (no book's text).

#include "books_stroke.h"
#include "canvas.h"
#include "epub_index.h"
#include "epub_shelf_view.h"
#include "home_view.h"
#include "library.h"
#include "position.h"
#include "recent_books.h"
#include "screen_cycle.h"
#include "text_cover.h"
#include "ui_font.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <direct.h>

namespace viewer {
bool ReaderEnsureDataDir() {
    _mkdir(READER_DATA_DIR);
    return true;
}
// cbz_book.cc (miniz) is not built here: the listing's order, plainly.
bool NaturalLess(const char* a, const char* b) {
    return std::strcmp(a, b) < 0;
}
}  // namespace viewer

namespace shelf {
// thumbs.cc (the page pipeline) is not built here: no pictures.
bool LoadThumb(const std::string&, uint8_t*) {
    return false;
}
bool LoadCover(const std::string&, uint8_t*) {
    return false;
}
}  // namespace shelf

namespace {

constexpr int kW = 684;
constexpr int kH = 1216;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
    if (!ok) {
        std::printf("FAIL %s\n", what.c_str());
        ++g_failures;
    }
}

bool Inside(const ui::Rect& in, const ui::Rect& r) {
    return r.x >= in.x && r.y >= in.y && r.x + r.w <= in.x + in.w && r.y + r.h <= in.y + in.h;
}

bool Overlap(const ui::Rect& a, const ui::Rect& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

struct Frame {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(static_cast<size_t>(kH) / 2 * kW, 0xFF);
    ui::Canvas canvas{bytes.data(), kH, kW};
};

void WritePgm(const ui::Canvas& c, const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return;
    std::fprintf(f, "P5\n%d %d\n255\n", kW, kH);
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) std::fputc(c.GetPixel(x, y) * 17, f);
    }
    std::fclose(f);
}

void Touch(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f != nullptr) {
        std::fputs("x", f);
        std::fclose(f);
    }
}

// ---- The index ----------------------------------------------------------------

void TestIndex(const std::string& work) {
    using shelf::epub_index::Info;
    namespace ix = shelf::epub_index;
    std::vector<Info> lines(2);
    lines[0].path = "/sdcard/books/a.epub";
    lines[0].size = 1234;
    lines[0].mtime = 1700000000;
    lines[0].cover = true;
    lines[0].title = "題名\tに タブ\n改行 ";
    lines[0].author = " 作者 ";
    lines[1].path = "/sdcard/books/b c.epub";
    lines[1].size = 0;
    lines[1].mtime = -5;
    const std::string text = ix::Format(lines);
    const std::vector<Info> back = ix::Parse(text);
    Check(back.size() == 2, "index: two lines back");
    if (back.size() == 2) {
        Check(back[0].path == lines[0].path && back[0].size == 1234 && back[0].mtime == 1700000000 && back[0].cover,
              "index: the fields");
        Check(back[0].title == "題名 に タブ 改行" && back[0].author == "作者", "index: tabs and breaks cleaned");
        Check(back[1].path == "/sdcard/books/b c.epub" && !back[1].cover && back[1].title.empty() && back[1].mtime == -5,
              "index: empty title, a space in the path");
    }
    // Broken lines: skipped; the rest kept.
    const std::vector<Info> some = ix::Parse("# head\nonly\tthree\tfields\n/x.epub\t1\t2\t1\tT\tA\n/y.epub\tz\t2\t0\tT\tA\n"
                                             "/z.epub\t1\t2\t7\tT\tA\n\t1\t2\t0\tT\tA\n/w.epub\t5\t6\t0\t\t\r\n");
    Check(some.size() == 2 && some[0].path == "/x.epub" && some[1].path == "/w.epub", "index: broken lines skipped");
    // Fresh: the same size and time only.
    Info i;
    i.size = 10;
    i.mtime = 20;
    Check(ix::Fresh(i, 10, 20) && !ix::Fresh(i, 11, 20) && !ix::Fresh(i, 10, 21), "index: fresh only as it was");
    // The file: put, written, read again; a changed book is not found.
    const std::string file = work + "/epub_index.txt";
    std::remove(file.c_str());
    ix::Clear(file);
    Check(ix::Count() == 0, "index: cleared");
    Info put = lines[0];
    ix::Put(put);
    Check(ix::SaveIfChanged(file), "index: written");
    Info got;
    Check(ix::Find(put.path, 1234, 1700000000, &got) && got.title == "題名 に タブ 改行", "index: found as put");
    Check(!ix::Find(put.path, 1235, 1700000000, &got), "index: a changed book not found");
    std::FILE* f = std::fopen(file.c_str(), "rb");
    char head[64] = {};
    if (f != nullptr) {
        std::fgets(head, sizeof(head), f);
        std::fclose(f);
    }
    Check(std::string(head).find("# cominkos-plus epub index 1") == 0, "index: the file's first line");
    Check(ix::Clear(file) && ix::Count() == 0, "index: the file removed");
    f = std::fopen(file.c_str(), "rb");
    Check(f == nullptr, "index: no file after Clear()");
    if (f != nullptr) std::fclose(f);
}

// ---- The places read with the share ---------------------------------------------

void TestPositions(const std::string& work) {
    const std::string file = work + "/epub_positions.txt";
    std::remove(file.c_str());
    {
        std::FILE* f = std::fopen(file.c_str(), "wb");
        std::fputs("3\t120\t/old.epub\n2\t40,abc\t/broken_tail.epub\nx\t1\t/bad.epub\n", f);
        std::fclose(f);
    }
    epub::PositionFile pf(file);
    epub::Position p;
    Check(pf.Load("/old.epub", &p) && p.spine == 3 && p.chr == 120 && p.permille == -1 && p.chapter == 0,
          "positions: an old line reads, the share unknown");
    Check(pf.Load("/broken_tail.epub", &p) && p.chr == 40 && p.permille == -1, "positions: a broken tail dropped");
    epub::Position n;
    n.spine = 5;
    n.chr = 999;
    n.permille = 437;
    n.chapter = 3;
    n.chapter_count = 33;
    Check(pf.Save("/new.epub", n), "positions: saved");
    epub::Position r;
    Check(pf.Load("/new.epub", &r) && r.spine == 5 && r.chr == 999 && r.permille == 437 && r.chapter == 3 &&
              r.chapter_count == 33,
          "positions: the share and the chapter back");
    const auto all = pf.LoadAll();
    Check(all.size() == 3 && all[0].first == "/new.epub" && all[1].first == "/old.epub", "positions: all, newest first");
    epub::Position bad = n;
    bad.permille = 1001;  // out of range: written, but read without it
    pf.Save("/odd.epub", bad);
    Check(pf.Load("/odd.epub", &r) && r.permille == -1 && r.chr == 999, "positions: a share past 1000 dropped");
}

// ---- The role ホーム ---------------------------------------------------------------

void TestCycle() {
    using screen_cycle::Next;
    using S = screen_cycle::Screen;
    Check(Next(S::Home, true, true) == S::Comics && Next(S::Comics, true, true) == S::Books &&
              Next(S::Books, true, true) == S::Home,
          "cycle: home -> comics -> books -> home");
    Check(Next(S::Comics, true, false) == S::Home && Next(S::Home, true, false) == S::Comics,
          "cycle: no EPUB: home <-> comics (as before)");
    Check(Next(S::Comics, false, true) == S::Books && Next(S::Books, false, true) == S::Comics,
          "cycle: no history: comics <-> books");
    Check(Next(S::Comics, false, false) == S::Comics, "cycle: neither: the comics' top (as before)");
    using screen_cycle::AtStart;
    Check(AtStart(0, true, true) == S::Home && AtStart(0, false, true) == S::Comics, "start: home, the history empty");
    Check(AtStart(1, true, true) == S::Comics, "start: 本棚");
    Check(AtStart(2, true, true) == S::Books && AtStart(2, true, false) == S::Comics, "start: 書籍, none there");
}

// ---- The history with both kinds -----------------------------------------------------

bool AllThere(const std::string&) {
    return true;
}

void TestHistory() {
    namespace rb = shelf::recent_books;
    rb::SetExistsForTest(AllThere);
    rb::Clear();
    Check(rb::Touch("/c/one.cbz", "-", rb::Kind::Comic), "history: a comic");
    Check(rb::Touch("/b/two.epub", "2026-11-28 21:05", rb::Kind::Epub), "history: an EPUB");
    Check(rb::Newest() == "/b/two.epub", "history: the newest is the EPUB");
    Check(rb::NewestOf(rb::Kind::Comic) == "/c/one.cbz", "history: the comics' bookmark stays on the comic");
    Check(rb::NewestOf(rb::Kind::Epub) == "/b/two.epub", "history: the EPUB bookshelf's bookmark");
    const std::vector<rb::Entry> all = rb::Load();
    Check(all.size() == 2 && all[0].kind == rb::Kind::Epub && all[1].kind == rb::Kind::Comic, "history: kinds kept");
    rb::Clear();
    rb::SetExistsForTest(nullptr);
}

// ---- The EPUB bookshelf's list -----------------------------------------------------

std::string g_root;

bool FakeInfo(const std::string& book, shelf::EpubShelfView::BookInfo* info) {
    if (book.find("unread") != std::string::npos) return false;  // not read yet: the file name's title
    info->known = true;
    if (book.find("long") != std::string::npos) {
        info->title = "とても長い題名の本はこの一覧の行に二行までしか入らないので二行目の終わりは省略される";
        info->author = "長い名前の作者と訳者と編者と挿絵の人の名前がずっと続く";
    } else {
        info->title = "短い題名";
        info->author = "作者";
    }
    return true;
}

bool FakeProgress(const std::string& book, int* permille) {
    if (book.find("unread") != std::string::npos || book.find("short") != std::string::npos) return false;
    *permille = book.find("done") != std::string::npos ? 1000 : 437;
    return true;
}

void CheckParts(const std::vector<std::pair<std::string, ui::Rect>>& parts, const shelf::EpubShelfView& v,
                const std::string& what) {
    const ui::Rect screen{0, 0, kW, kH};
    for (size_t i = 0; i < parts.size(); ++i) {
        Check(Inside(screen, parts[i].second), what + ": " + parts[i].first + " on the screen");
        // Each row's parts inside their row (the number after the name).
        const size_t sp = parts[i].first.rfind(' ');
        if (sp != std::string::npos) {
            const int n = std::atoi(parts[i].first.c_str() + sp + 1);
            if (n >= 1 && n <= shelf::EpubShelfView::kRows) {
                Check(Inside(v.RowRect(n - 1), parts[i].second), what + ": " + parts[i].first + " in its row");
            }
        }
        for (size_t j = i + 1; j < parts.size(); ++j) {
            Check(!Overlap(parts[i].second, parts[j].second),
                  what + ": " + parts[i].first + " / " + parts[j].first + " apart");
        }
    }
}

void TestBooksView(const std::string& work, const char* out) {
    g_root = work + "/books";
    _mkdir(g_root.c_str());
    _mkdir((g_root + "/folder with a long name that will not fit in the row at all ok").c_str());
    Touch(g_root + "/folder with a long name that will not fit in the row at all ok/x.epub");
    Touch(g_root + "/a_long.epub");
    Touch(g_root + "/b_short.epub");
    Touch(g_root + "/c_unread.epub");
    Touch(g_root + "/d_done.epub");
    for (int i = 0; i < 12; ++i) Touch(g_root + "/e" + std::to_string(10 + i) + "_long.epub");
    Touch(g_root + "/notes.txt");  // not a book
    Check(shelf::HasEpubBooks(g_root), "books: the folder has EPUBs");
    Check(!shelf::HasEpubBooks(work + "/no_such_folder"), "books: no folder, no EPUB");
    _mkdir((work + "/empty_books").c_str());
    Check(!shelf::HasEpubBooks(work + "/empty_books"), "books: an empty folder, no EPUB");

    shelf::EpubShelfView v;
    v.SetSources(FakeInfo, FakeProgress, nullptr);
    v.SetRoot(g_root);
    Check(v.Load(g_root), "books: listed");
    Check(v.PageCount() == 3, "books: 17 entries, 3 pages of 8");
    v.SetHomeButton(true);
    v.SetBattery(80, false);
    v.SetClock(21, 5);
    v.SetLastBook(g_root + "/a_long.epub");
    const int fallbacks0 = ui_font::LargeFallbackCount();
    Frame fr;
    v.Draw(fr.canvas);
    if (out != nullptr) WritePgm(fr.canvas, std::string(out) + "/books_page1.pgm");
    CheckParts(v.Parts(), v, "books page 1");
    // The taps: the folder first, then the books; the header.
    shelf::EpubShelfView::Hit h = v.HitTest(300, v.RowRect(0).y + 60);
    Check(h.kind == shelf::EpubShelfView::HitKind::Folder, "books: row 1 is the folder");
    h = v.HitTest(300, v.RowRect(1).y + 60);
    Check(h.kind == shelf::EpubShelfView::HitKind::Book && h.path == g_root + "/a_long.epub", "books: row 2 a book");
    Check(v.HitTest(20, 30).kind == shelf::EpubShelfView::HitKind::Home, "books: the house");
    bool comics = false;
    for (int x = 300; x < kW; x += 4) comics = comics || v.HitTest(x, 30).kind == shelf::EpubShelfView::HitKind::Comics;
    Check(comics, "books: the comics' icon");
    Check(v.HitTest(300, kH - 20).kind == shelf::EpubShelfView::HitKind::Pages, "books: the page dots");
    Check(v.WantedBooks().size() == 7, "books: 7 books on page 1");
    // The last page (one entry), a subfolder, the empty screens.
    Check(v.GoToPage(2) && v.Page() == 2, "books: page 3");
    Frame f3;
    v.Draw(f3.canvas);
    CheckParts(v.Parts(), v, "books page 3");
    Check(v.Load(g_root + "/folder with a long name that will not fit in the row at all ok") && !v.AtRoot(),
          "books: into the folder");
    Frame fs;
    v.Draw(fs.canvas);
    if (out != nullptr) WritePgm(fs.canvas, std::string(out) + "/books_folder.pgm");
    CheckParts(v.Parts(), v, "books folder");
    Check(v.HitTest(200, 30).kind == shelf::EpubShelfView::HitKind::Up, "books: the folder's name goes up");
    Check(v.Up() && v.AtRoot(), "books: up");
    Check(v.Page() == 0, "books: the folder's page again");
    shelf::EpubShelfView empty;
    empty.SetRoot(work + "/no_such_folder");
    Check(!empty.Load(empty.Root()), "books: no folder");
    Frame fe;
    empty.Draw(fe.canvas);
    if (out != nullptr) WritePgm(fe.canvas, std::string(out) + "/books_none.pgm");
    CheckParts(empty.Parts(), empty, "books none");
    Check(ui_font::LargeFallbackCount() == fallbacks0, "books: the large text all in the large font");
    Check(shelf::TitleHead("AB題名") == "AB" && shelf::TitleHead("題名") == "題" && shelf::TitleHead("").empty(),
          "books: the label's characters");
}

// ---- The home screen with EPUBs, the text cover ------------------------------------

void TestHome(const char* out) {
    shelf::HomeView home;
    std::vector<shelf::HomeView::Book> books;
    shelf::HomeView::Book e;
    e.path = "/sdcard/books/sub/x.epub";
    e.epub = true;
    e.title = "電子書籍の題名がとても長いときにホームの上の枠で何行になるかを見る";
    e.author = "作者の名前";
    e.permille = 437;
    e.chapter = 3;
    e.chapter_count = 33;
    e.when = "2026-11-28 21:05";
    books.push_back(e);
    shelf::HomeView::Book c;
    c.path = "/sdcard/comics/c.cbz";
    c.page = 11;
    c.page_count = 120;
    books.push_back(c);
    shelf::HomeView::Book u = e;
    u.path = "/sdcard/books/y.epub";
    u.permille = -1;
    u.author.clear();
    books.push_back(u);
    home.SetRoot("/sdcard/comics", "/sdcard/books");
    home.SetBooksButton(true);
    home.SetBooks(books);
    home.SetClock(21, 5);
    home.SetBattery(80, false);
    const int fallbacks0 = ui_font::LargeFallbackCount();
    Frame fr;
    home.Draw(fr.canvas);
    if (out != nullptr) WritePgm(fr.canvas, std::string(out) + "/home_epub.pgm");
    const auto parts = home.Parts();
    const ui::Rect screen{0, 0, kW, kH};
    bool author = false, pages = false;
    for (size_t i = 0; i < parts.size(); ++i) {
        Check(Inside(screen, parts[i].second), "home: " + parts[i].first + " on the screen");
        author = author || parts[i].first == "author";
        pages = pages || parts[i].first == "pages";
        for (size_t j = i + 1; j < parts.size(); ++j) {
            if (parts[i].first.rfind("cover", 0) == 0 && parts[j].first.rfind("cover", 0) == 0) continue;
            Check(!Overlap(parts[i].second, parts[j].second), "home: " + parts[i].first + " / " + parts[j].first);
        }
    }
    Check(author && pages, "home: an EPUB's author and its chapter");
    // The buttons: 書籍 and 本棚.
    bool books_hit = false, shelf_hit = false;
    for (int x = 300; x < kW; x += 4) {
        books_hit = books_hit || home.HitTest(x, 30).kind == shelf::HomeView::HitKind::Books;
        shelf_hit = shelf_hit || home.HitTest(x, 30).kind == shelf::HomeView::HitKind::Shelf;
    }
    Check(books_hit && shelf_hit, "home: the 書籍 and 本棚 buttons");
    Check(home.Select(2), "home: the EPUB without a share");
    Frame f2;
    home.Draw(f2.canvas);
    Check(ui_font::LargeFallbackCount() == fallbacks0, "home: the large text all in the large font");
}

void TestTextCover(const char* out) {
    const ui::Rect sizes[] = {{0, 0, kW, kH}, {40, 100, 300, 420}, {400, 100, 120, 168}, {400, 400, 84, 118}};
    for (const ui::Rect& r : sizes) {
        Frame fr;
        fr.canvas.Fill(8);  // the cover paints its own rectangle only
        ui::DrawTextCover(fr.canvas, r,
                          "とても長い題名がある本の文字の表紙はこの枠の中に何行も入りきらないことがあるのでそのときは終わりを省略する",
                          "作者の名前");
        bool outside_same = true, ink = false;
        for (int y = 0; y < kH; y += 3) {
            for (int x = 0; x < kW; x += 3) {
                const bool in = r.Contains(x, y);
                const uint8_t v = fr.canvas.GetPixel(x, y);
                if (!in && v != 8) outside_same = false;
                if (in && v < 4) ink = true;
            }
        }
        const std::string what = "text cover " + std::to_string(r.w) + "x" + std::to_string(r.h);
        Check(outside_same, what + ": nothing outside");
        Check(ink, what + ": the frame and the title drawn");
        if (out != nullptr && r.w == kW) WritePgm(fr.canvas, std::string(out) + "/text_cover_screen.pgm");
        if (out != nullptr && r.w == 300) WritePgm(fr.canvas, std::string(out) + "/text_cover_home.pgm");
    }
    Check(ui::TextCoverScale(kW) == 2 && ui::TextCoverScale(300) == 1, "text cover: the scale");
}

}  // namespace

// The EPUB bookshelf's strokes (books_stroke.h), classified as the device
// does (ui::ClassifyStroke(), 1216 px tall): vertical swipes turn its pages.
void TestBooksStrokes() {
    using shelf::BooksStroke;
#define CHECK(c) Check((c), #c)
    auto stroke = [](int x0, int y0, int x1, int y1, bool open, bool dragging = false, bool on_band = false) {
        return shelf::ClassifyBooksStroke(ui::ClassifyStroke(x0, y0, x1, y1, 1216), open, dragging, on_band);
    };
    // The slider down.
    CHECK(stroke(340, 800, 340, 400, false) == BooksStroke::Next);   // up: the next page
    CHECK(stroke(340, 400, 340, 800, false) == BooksStroke::Prev);   // down: the page before
    CHECK(stroke(500, 600, 100, 600, false) == BooksStroke::None);   // sideways: nothing
    CHECK(stroke(100, 600, 500, 600, false) == BooksStroke::None);
    CHECK(stroke(340, 10, 340, 500, false) == BooksStroke::Light);   // down from the top edge
    CHECK(stroke(340, 1200, 340, 700, false) == BooksStroke::Next);  // up from the bottom edge: a turn too
    CHECK(stroke(340, 600, 345, 603, false) == BooksStroke::Tap);
    CHECK(stroke(340, 1180, 342, 1182, false) == BooksStroke::Tap);  // the page dots: a tap (the slider)
    // The slider up (its band at the bottom).
    CHECK(stroke(340, 800, 340, 400, true) == BooksStroke::Next);     // off the band: turns, the slider stays
    CHECK(stroke(340, 400, 340, 800, true) == BooksStroke::Prev);
    CHECK(stroke(340, 10, 340, 500, true) == BooksStroke::Light);
    CHECK(stroke(340, 1000, 340, 1150, true, false, true) == BooksStroke::Slider);  // down on the band: closes it
    CHECK(stroke(500, 600, 100, 600, true) == BooksStroke::None);     // sideways: nothing
    CHECK(stroke(340, 600, 345, 603, true) == BooksStroke::Slider);   // a tap: the slider (outside: closes)
    CHECK(stroke(100, 1100, 600, 1100, true, true, true) == BooksStroke::Slider);  // a drag: the slider
    CHECK(stroke(340, 400, 340, 800, true, true, false) == BooksStroke::Slider);
}

#undef CHECK

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: epub_shelf_test WORK_DIR [OUT_DIR]\n");
        return 2;
    }
    _mkdir(argv[1]);
    // Both paths made absolute, then WORK_DIR becomes the current folder:
    // READER_DATA_DIR is relative (build.cmd), so it lands in WORK_DIR.
    char work_abs[_MAX_PATH];
    char out_abs[_MAX_PATH];
    if (_fullpath(work_abs, argv[1], sizeof(work_abs)) == nullptr) return 2;
    const char* out = nullptr;
    if (argc > 2) {
        if (_fullpath(out_abs, argv[2], sizeof(out_abs)) == nullptr) return 2;
        out = out_abs;
    }
    const std::string work = work_abs;
    if (_chdir(work.c_str()) != 0) return 2;
    TestIndex(work);
    TestPositions(work);
    TestCycle();
    TestHistory();
    TestBooksView(work, out);
    TestBooksStrokes();
    TestHome(out);
    TestTextCover(out);
    std::printf(g_failures == 0 ? "ALL OK\n" : "%d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
