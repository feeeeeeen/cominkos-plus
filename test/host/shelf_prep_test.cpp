// shelf_prep_test.exe WORKDIR FREE_CBZ_DIR: the bookshelf's pages drawn
// ahead (main/shelf/shelf_view, docs/shelf-ja.md:
// two pages the way of the last turn, one the other way).
//
// WORKDIR is emptied and gets a bookshelf of 4 pages (two folders and 30
// books, covers from the free sample CBZs that make_free_cbz.py makes from
// image/sample/free/). Checks that a page drawn ahead and taken at a turn
// is the same frame, byte for byte, as the page drawn at once by another
// view (next, previous, the ends, a page finished at the turn, the header
// changed meanwhile), and that what may change a page (a thumbnail made,
// the bookmark or a place read moved, another folder listed, the covers
// forgotten, the frames dropped) does not show a stale one.
//
// Built with a UTF-8 manifest (build.cmd), as shelf_sample.exe.

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "canvas.h"
#include "last_book.h"
#include "library.h"
#include "shelf_view.h"
#include "thumbs.h"

namespace {
std::map<std::string, std::pair<int, int>> g_progress; // book -> page, page count
}

namespace viewer {
// comic_reader.cc (panel code) is not built here.
bool ReaderEnsureDataDir() {
  _mkdir(READER_DATA_DIR);
  return true;
}
bool ReaderReadProgress(const char* book_path, int* page, int* page_count) {
  auto it = g_progress.find(book_path);
  if (it == g_progress.end()) return false;
  *page = it->second.first;
  *page_count = it->second.second;
  return true;
}
}  // namespace viewer

namespace shelf::thumb_worker {
bool Failed(const std::string&) { return false; }
}  // namespace shelf::thumb_worker

namespace {

int g_failures = 0;

void Check(bool ok, const std::string& what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) ++g_failures;
}

bool Copy(const std::string& from, const std::string& to) {
  std::ifstream in(from, std::ios::binary);
  if (!in) return false;
  std::ofstream(to, std::ios::binary) << in.rdbuf();
  return true;
}

constexpr int kW = 684;
constexpr int kH = 1216;
using Bytes = std::vector<uint8_t>;

const std::string kRoot = "comics";

// The header state both views draw (as ShowShelf() sets it).
struct Header {
  int battery = 84;
  bool charging = false;
  int hour = 21;
  int minute = 5;
};
Header g_header;

void ApplyHeader(shelf::ShelfView& v) {
  v.SetBattery(g_header.battery, g_header.charging);
  v.SetClock(g_header.hour, g_header.minute);
  v.SetHomeButton(true);
  v.SetEpubButton(false);
}

// The page as drawn at once by a fresh view (no covers remembered, nothing ahead).
Bytes Reference(const std::string& dir, int page) {
  shelf::ShelfView r;
  r.SetRoot(kRoot);
  ApplyHeader(r);
  r.Load(dir, page);
  Bytes bytes(shelf::ShelfView::kFrameBytes, 0x5a);
  ui::Canvas canvas(bytes.data(), kH, kW);
  r.Draw(canvas);
  return bytes;
}

// What ShowShelf() puts in the framebuffer after a turn: the page drawn
// ahead when there is one, else Draw(). The buffer starts with junk (the
// last screen is in it on the device).
Bytes Shown(shelf::ShelfView& v, bool* ahead = nullptr) {
  ApplyHeader(v);
  Bytes bytes(shelf::ShelfView::kFrameBytes, 0xa5);
  ui::Canvas canvas(bytes.data(), kH, kW);
  const bool took = v.TakePrepared(canvas, bytes.data());
  if (!took) v.Draw(canvas);
  if (ahead != nullptr) *ahead = took;
  return bytes;
}

int RunAll(shelf::ShelfView& v) {
  int steps = 0;
  while (v.PrepareStep()) {
    ++steps;
    if (steps > 1000) break;
  }
  return steps;
}

const char* AheadName(shelf::ShelfView::Ahead a) {
  switch (a) {
    case shelf::ShelfView::Ahead::None: return "none";
    case shelf::ShelfView::Ahead::Ready: return "ready";
    case shelf::ShelfView::Ahead::Finished: return "finished";
  }
  return "?";
}

// A turn, then the frame shown against the reference of the page it went to.
void TurnAndCompare(shelf::ShelfView& v, int delta, shelf::ShelfView::Ahead want, const std::string& what) {
  const bool turned = v.Turn(delta);
  bool took = false;
  const Bytes shown = Shown(v, &took);
  const shelf::ShelfView::Ahead got = v.LastStats().ahead;
  const bool want_take = want != shelf::ShelfView::Ahead::None;
  Check(turned && got == want && took == want_take,
        what + ": turned to page " + std::to_string(v.Page() + 1) + ", ahead " + AheadName(got) + " (want " +
            AheadName(want) + ")");
  Check(shown == Reference(v.Dir(), v.Page()), what + ": the same frame as drawn at once");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::printf("usage: shelf_prep_test WORKDIR FREE_CBZ_DIR\n");
    return 2;
  }
  std::string free_dir = argv[2];
  _mkdir(argv[1]);
  if (_chdir(argv[1]) != 0) return 2;
  // (a relative FREE_CBZ_DIR is taken from the start folder: make it absolute first)
  std::vector<std::string> covers;
  for (int i = 1; i <= 3; ++i) {
    char name[32];
    std::snprintf(name, sizeof(name), "/free_%02d.cbz", i);
    covers.push_back(free_dir + name);
  }

  _mkdir(kRoot.c_str());
  const std::string folder_a = kRoot + "/Series A";
  const std::string folder_b = kRoot + "/Series B";
  _mkdir(folder_a.c_str());
  _mkdir(folder_b.c_str());
  std::vector<std::string> books;
  for (int i = 1; i <= 30; ++i) {
    char name[64];
    std::snprintf(name, sizeof(name), "/Book %02d.cbz", i);
    books.push_back(kRoot + name);
  }
  bool copied = Copy(covers[0], folder_a + "/A 1.cbz") && Copy(covers[1], folder_a + "/A 2.cbz") &&
                Copy(covers[2], folder_b + "/B 1.cbz");
  for (size_t i = 0; i < books.size(); ++i) copied = Copy(covers[i % covers.size()], books[i]) && copied;
  Check(copied, "the library made from the free sample CBZs");
  if (!copied) return 1;
  // Thumbnails for all but three books on page 4 (entries 27.. : books 26..30).
  const std::string late1 = books[26];
  const std::string late2 = books[27];
  const std::string late3 = books[28];
  int made = 0;
  for (const std::string& b : books) {
    if (b == late1 || b == late2 || b == late3) continue;
    made += shelf::MakeThumb(b, nullptr) ? 1 : 0;
  }
  made += shelf::MakeThumb(folder_a + "/A 1.cbz", nullptr) ? 1 : 0;
  made += shelf::MakeThumb(folder_b + "/B 1.cbz", nullptr) ? 1 : 0;
  Check(made == 29, "thumbnails made (" + std::to_string(made) + " of 29)");
  g_progress[books[3]] = {2, 9};
  g_progress[books[10]] = {8, 9};
  shelf::last_book::Record(folder_a + "/A 2.cbz"); // the bookmark on the folder (page 1)

  shelf::ShelfView v;
  v.SetRoot(kRoot);
  ApplyHeader(v);
  Check(v.Load(kRoot) && v.PageCount() == 4, "4 pages (2 folders and 30 books)");

  // Two pages ahead (a page is 19 steps: the base, 9 tiles made, 9 drawn).
  int steps = RunAll(v);
  Check(steps == 2 * 19, "page 1: pages 2 and 3 drawn ahead in 38 steps: " + std::to_string(steps));
  Check(RunAll(v) == 0, "nothing more to do (no page before page 1)");
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Ready, "1 -> 2");
  Check(v.LastStats().kept == 2, "pages 2 and 3 were in the window at the turn (" +
                                     std::to_string(v.LastStats().kept) + ")");
  Check(v.LastStats().times.drawn == 0 && v.LastStats().times.books == 0, "a page ready: no work at the turn");

  // The window after a turn: page 3 kept, pages 4 and 1 drawn.
  steps = RunAll(v);
  Check(steps == 11 + 19, "page 2: page 3 kept, pages 4 (5 entries: 11 steps) and 1 drawn (" + std::to_string(steps) + " steps)");
  TurnAndCompare(v, -1, shelf::ShelfView::Ahead::Ready, "2 -> 1 (the previous page)");
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::None, "1 -> 2 right away (not drawn ahead yet)");

  // Forward to the end: the last page has 5 entries (and the books without thumbnails).
  RunAll(v);
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Ready, "2 -> 3");
  RunAll(v);
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Ready, "3 -> 4 (the last page, 5 entries)");
  steps = RunAll(v);
  Check(steps == 19, "page 4: only page 3 (" + std::to_string(steps) + " steps)");
  Check(!v.Turn(+1), "no page after the last");

  // A page partly drawn ahead: finished at the turn.
  v.Load(kRoot);
  for (int i = 0; i < 4; ++i) v.PrepareStep();
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Finished, "1 -> 2, 4 of 19 steps done ahead");
  Check(v.LastStats().finished == 15, "the 15 steps left done at the turn: " +
                                          std::to_string(v.LastStats().finished));

  // Turning on without waiting: the second page ahead is ready too.
  v.Load(kRoot);
  RunAll(v);
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Ready, "1 -> 2 (drawn ahead)");
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Ready, "2 -> 3 right away (two pages ahead)");
  // The drawing order: the turn's way first (one, then two pages), then the other way.
  v.Load(kRoot);
  RunAll(v);
  v.Turn(+1);
  Shown(v); // page 2: page 3 kept; page 4 (11 steps), then page 1
  for (int i = 0; i < 11; ++i) v.PrepareStep();
  TurnAndCompare(v, -1, shelf::ShelfView::Ahead::None, "2 -> 1 after 11 steps (page 4 was drawn first)");
  v.Load(kRoot);
  RunAll(v);
  v.Turn(+1);
  Shown(v);
  for (int i = 0; i < 11; ++i) v.PrepareStep();
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Ready, "2 -> 3 (kept)");
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Ready, "3 -> 4 (drawn in those 11 steps)");

  // The work counted for a page drawn at once.
  v.Load(kRoot, 1);
  Shown(v);
  {
    const shelf::ShelfView::Times& t = v.LastStats().times;
    Check(t.books == 9 && t.folders == 0 && t.drawn == 9 && t.thumbs == 9 && t.progress_found == 1,
          "page 2 drawn at once: 9 progress files asked (1 found), 9 tiles drawn, 9 thumbnails read");
    char text[192];
    shelf::ShelfView::FormatTimes(t, text, sizeof(text));
    std::printf("     %s\n", text);
  }
  v.Load(kRoot, 0);
  {
    const shelf::ShelfView::Times& t = v.LastStats().times;
    Check(t.folders == 2 && t.books == 7 && t.covers_picked == 0 && t.counts_listed == 0,
          "page 1: 2 folders (covers and counts remembered from before), 7 books");
  }
  v.ForgetCovers();
  v.Load(kRoot, 0);
  Check(v.LastStats().times.covers_picked == 2 && v.LastStats().times.counts_listed == 2,
        "after ForgetCovers(): 2 covers picked and 2 folders listed on the card");

  v.Load(kRoot, 1); // (page 2, as the checks below start)

  // The header changed after the page was drawn ahead (battery, clock).
  RunAll(v);
  g_header.battery = 37;
  g_header.charging = true;
  g_header.minute = 6;
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Ready, "2 -> 3 with another battery and clock");

  // A thumbnail made after page 4 was drawn ahead. Without saying so, the
  // page drawn ahead is stale (the check's own check: the test sees it)...
  RunAll(v);
  Check(shelf::MakeThumb(late1, nullptr), "a thumbnail made for a page 4 book");
  {
    v.Turn(+1);
    const Bytes stale = Shown(v);
    Check(v.LastStats().ahead == shelf::ShelfView::Ahead::Ready && stale != Reference(v.Dir(), v.Page()),
          "without InvalidatePrepared() the stale page would show (what the app's calls are for)");
    v.Turn(-1);
  }
  // ... and with InvalidatePrepared() (PollThumbs() on TakeMade()), drawn at once.
  RunAll(v);
  Check(shelf::MakeThumb(late2, nullptr), "another thumbnail made for a page 4 book");
  v.InvalidatePrepared();
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::None, "3 -> 4 after a thumbnail came (invalidated)");
  RunAll(v);
  TurnAndCompare(v, -1, shelf::ShelfView::Ahead::Ready, "4 -> 3, drawn ahead again after it");

  // The bookmark moved (a book opened: HistoryChanged()), and a place read.
  v.Load(kRoot);
  RunAll(v);
  const Bytes before = Reference(kRoot, 1);
  shelf::last_book::Record(books[9]); // a book on page 2
  g_progress[books[12]] = {4, 9};
  // (a book read: the bookshelf was left, so the frames and the places
  // remembered went; HistoryChanged() says so too)
  v.DropPrepared();
  v.InvalidatePrepared();
  Check(Reference(kRoot, 1) != before, "page 2 changed (the bookmark, a progress bar)");
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::None, "1 -> 2 after the bookmark moved (invalidated)");

  // Another folder listed (Load(), Up(), Reload()): the pages drawn ahead are stale.
  v.Load(kRoot);
  RunAll(v);
  Check(v.Load(folder_a) && v.PageCount() == 1, "into a folder of one page");
  Check(RunAll(v) == 0, "one page: nothing drawn ahead");
  v.Load(kRoot);
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::None, "back at the top, 1 -> 2 (listed again)");

  // The covers forgotten (the folder cover menu, the card back from the PC).
  v.Load(kRoot);
  RunAll(v);
  v.ForgetCovers();
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::None, "1 -> 2 after ForgetCovers()");

  // Freed (leaving the bookshelf, a book opened, a sleep).
  v.Load(kRoot);
  RunAll(v);
  v.DropPrepared();
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::None, "1 -> 2 after DropPrepared()");

  // The slider's jump to a page that is not a neighbour; to one that is.
  v.Load(kRoot);
  RunAll(v);
  Check(v.GoToPage(3), "jump 1 -> 4");
  {
    bool took = false;
    const Bytes shown = Shown(v, &took);
    Check(!took && shown == Reference(kRoot, 3), "a jump to a page not drawn ahead: drawn at once, the same");
  }
  RunAll(v);
  Check(v.GoToPage(2), "jump 4 -> 3 (a neighbour)");
  {
    bool took = false;
    const Bytes shown = Shown(v, &took);
    Check(took && shown == Reference(kRoot, 2), "a jump to a page drawn ahead: taken, the same");
  }

  // Taken at a turn but drawn with Draw() (not TakePrepared()): the slot is
  // free again, and the pages after it still right.
  v.Load(kRoot);
  RunAll(v);
  v.ShowEntry(books[10]); // on page 2
  {
    ApplyHeader(v);
    Bytes bytes(shelf::ShelfView::kFrameBytes, 0);
    ui::Canvas canvas(bytes.data(), kH, kW);
    v.Draw(canvas);
    Check(v.Page() == 1 && bytes == Reference(kRoot, 1), "ShowEntry() to a page drawn ahead, then Draw(): the same");
  }
  steps = RunAll(v);
  Check(steps == 11 + 19, "then page 3 kept, pages 4 and 1 drawn (" + std::to_string(steps) + " steps)");
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Ready, "2 -> 3 after that");
  TurnAndCompare(v, -1, shelf::ShelfView::Ahead::None, "3 -> 2 (page 2 was shown, not drawn ahead)");
  RunAll(v);
  TurnAndCompare(v, -1, shelf::ShelfView::Ahead::Ready, "2 -> 1");

  // Both slots empty at page 1 (taken, dropped): page 2 is still drawn ahead
  // (an empty slot is not taken for the missing page before page 1).
  v.Load(kRoot, 1);
  RunAll(v);
  TurnAndCompare(v, -1, shelf::ShelfView::Ahead::Ready, "2 -> 1");
  v.DropPrepared();
  steps = RunAll(v);
  Check(steps == 19, "page 1 with the slots empty, the last turn backward: page 2 drawn ahead (" +
                         std::to_string(steps) + " steps)");
  TurnAndCompare(v, +1, shelf::ShelfView::Ahead::Ready, "1 -> 2 after that");

  // The places read are remembered on this visit (not read again for a
  // page drawn again), forgotten with DropPrepared().
  v.Load(kRoot, 1);
  Check(v.LastStats().times.progress_remembered == 9, "page 2 listed again: its 9 places remembered (" +
                                                          std::to_string(v.LastStats().times.progress_remembered) + ")");
  g_progress[books[8]] = {1, 9};
  v.DropPrepared();
  v.Load(kRoot, 1);
  Check(v.LastStats().times.progress_remembered == 0, "after DropPrepared(): read again");
  Check(Shown(v) == Reference(kRoot, 1), "and the new place shows");

  // Missing thumbnails counted (the app waits for the thumbnail task then).
  v.Load(kRoot, 3);
  Shown(v);
  Check(v.MissingThumbs() == 1, "page 4: one thumbnail missing (" + std::to_string(v.MissingThumbs()) + ")");
  Check(v.LastStats().times.thumbs == 4, "page 4: 4 thumbnails read (" + std::to_string(v.LastStats().times.thumbs) + ")");

  std::printf("%s (%d failure%s)\n", g_failures == 0 ? "PASS" : "FAILED", g_failures, g_failures == 1 ? "" : "s");
  return g_failures == 0 ? 0 : 1;
}
