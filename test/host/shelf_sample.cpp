// shelf_sample.exe WORKDIR SAMPLE.CBZ OUT_PREFIX: the bookshelf as the
// firmware draws it (main/shelf/shelf_view with the real thumbnails, fonts
// and canvas), for looking at before writing to the device.
//
// WORKDIR is emptied and gets a small library: books with and without
// thumbnails, a long title, reading progress, folders (one holding the book
// opened last two levels down), enough for two pages. Writes
//   OUT_PREFIX_root1.pgm  the top folder, page 1 (bookmarks, dots)
//   OUT_PREFIX_root2.pgm  page 2
//   OUT_PREFIX_sub.pgm    a subfolder ("← name" header, one page: no dots)
//   OUT_PREFIX_slider.pgm the page slider over page 2 (page 1 on the left, the first name)
// and checks the layout: taps land on the right tiles, titles stay in their
// cells, the header band holds the header alone.
//
// Built with a UTF-8 manifest (build.cmd) so the Japanese file names work
// with the narrow file calls on Windows.

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "canvas.h"
#include "item_menu.h"
#include "page_slider.h"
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

void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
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

struct Frame {
  std::vector<uint8_t> bytes = std::vector<uint8_t>(static_cast<size_t>(kH) / 2 * kW);
  ui::Canvas canvas{bytes.data(), kH, kW};
};

void WritePgm(const ui::Canvas& c, const std::string& path) {
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (f == nullptr) {
    Check(false, ("write " + path).c_str());
    return;
  }
  std::fprintf(f, "P5\n%d %d\n255\n", kW, kH);
  for (int y = 0; y < kH; ++y)
    for (int x = 0; x < kW; ++x) std::fputc(c.GetPixel(x, y) * 17, f);
  std::fclose(f);
  std::printf("     wrote %s\n", path.c_str());
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 4) {
    std::printf("usage: shelf_sample WORKDIR SAMPLE.CBZ OUT_PREFIX\n");
    return 2;
  }
  const std::string sample = argv[2];
  const std::string out = argv[3];
  _mkdir(argv[1]);
  if (_chdir(argv[1]) != 0) return 2;

  const std::string root = "comics";
  _mkdir(root.c_str());
  const std::string series = root + "/[作者A] 冒険の物語";
  _mkdir(series.c_str());
  _mkdir((series + "/外伝").c_str());
  _mkdir((root + "/とても長い名前のフォルダの例・その二").c_str());
  _mkdir((root + "/空のフォルダ").c_str());
  const std::vector<std::string> books = {
      series + "/[作者A] 冒険の物語 第01巻.cbz",
      series + "/[作者A] 冒険の物語 第02巻.cbz",
      series + "/外伝/[作者A] 冒険の物語 外伝 第01巻.cbz",
      root + "/とても長い名前のフォルダの例・その二/本.cbz",
      root + "/[作者B] 星の図書館 第03巻.cbz",
      root + "/(一般コミック) [作者C] 海辺の町の、とても長い題名の物語 特装版 第12巻.cbz",
      root + "/［作者D］［出版社］雨の日.cbz",
      root + "/Long English Title Example Vol.2.cbz",
      root + "/まだ表紙のない本.cbz",
      root + "/次のページの本 1.cbz",
      root + "/次のページの本 2.cbz",
  };
  for (const std::string& b : books) Copy(sample, b);
  // Thumbnails for all but the "no cover yet" books (their title shows in the frame).
  for (const std::string& b : books) {
    if (b.find("まだ表紙") != std::string::npos || b.find("雨の日") != std::string::npos) continue;
    shelf::MakeThumb(b, nullptr);
  }
  g_progress[root + "/[作者B] 星の図書館 第03巻.cbz"] = {2, 9};
  g_progress[root + "/(一般コミック) [作者C] 海辺の町の、とても長い題名の物語 特装版 第12巻.cbz"] = {8, 9};
  g_progress[root + "/［作者D］［出版社］雨の日.cbz"] = {0, 9};
  shelf::last_book::Record(series + "/外伝/[作者A] 冒険の物語 外伝 第01巻.cbz");

  shelf::ShelfView view;
  view.SetRoot(root);
  view.SetBattery(84, false);
  Check(view.Load(root), "load the top folder");
  Check(view.PageCount() == 2, "two pages (11 entries)");

  Frame f1;
  view.Draw(f1.canvas);
  WritePgm(f1.canvas, out + "_root1.pgm");

  // Taps: cells of the 3 x 3 grid, header, the dots band.
  const shelf::ShelfView::Hit first = view.HitTest(114, 72 + 186);
  Check(first.kind == shelf::ShelfView::HitKind::Folder && first.path == series, "tap the first cell: the series folder");
  const shelf::ShelfView::Hit title = view.HitTest(114, 72 + 2 * 372 - 20);  // title line of the fourth cell
  // The first book by title (by file name it was the "(一般コミック)" one).
  Check(title.kind == shelf::ShelfView::HitKind::Book && title.path.find("Long English") != std::string::npos,
        "tap a title: its book");
  const shelf::ShelfView::Hit folder_title = view.HitTest(570, 72 + 372 - 20);  // under the third cell
  Check(folder_title.kind == shelf::ShelfView::HitKind::Folder, "tap a folder's name: the folder");
  const shelf::ShelfView::Hit last_row = view.HitTest(114, 72 + 2 * 372 + 10);
  Check(last_row.kind != shelf::ShelfView::HitKind::None, "tap the last row");
  // The page dots (2 pages): the page slider, 64 px up from the bottom edge
  // (over the last row's titles); above that, the last row's book.
  Check(view.HitTest(342, 1216 - 10).kind == shelf::ShelfView::HitKind::Pages, "the dots band: the page slider");
  Check(view.HitTest(114, 1216 - 64).kind == shelf::ShelfView::HitKind::Pages &&
            view.HitTest(114, 1216 - 65).kind != shelf::ShelfView::HitKind::Pages &&
            view.HitTest(114, 1216 - 65).kind != shelf::ShelfView::HitKind::None,
        "the slider's tap area: 64 px; the last row above it");
  {
    // A page's first entry, as the bookshelf names it (no card access).
    std::vector<shelf::Entry> listing;
    shelf::ListFolder(root, &listing);
    Check(listing.size() > 9 && view.FirstName(0) == shelf::DisplayName(listing[0]) &&
              view.FirstName(1) == shelf::DisplayName(listing[9]) && view.FirstName(2).empty(),
          "the first name of each page");
  }
  Check(view.HitTest(342, 20).kind == shelf::ShelfView::HitKind::None, "header at the top folder: no going up");

  // Ink stays inside the grid and the dots band; the gap between rows and
  // cells stays white where nothing is drawn.
  long header_ink = 0;
  for (int y = 0; y < 62; ++y)
    for (int x = 0; x < 300; ++x) header_ink += 15 - f1.canvas.GetPixel(x, y);
  Check(header_ink > 0, "header title drawn");
  bool dots = false;
  for (int x = 0; x < kW; ++x) dots |= f1.canvas.GetPixel(x, 1216 - 14) == 0;
  Check(dots, "page dots drawn");

  // Redrawing the header alone (battery change) leaves the grid as it was.
  Frame f2;
  view.Draw(f2.canvas);
  view.SetBattery(83, true);
  view.SetClock(21, 5);  // the clock left of the battery
  view.DrawHeader(f2.canvas);
  WritePgm(f2.canvas, out + "_header_clock.pgm");
  bool grid_same = true;
  for (int y = view.HeaderRect().h; y < kH && grid_same; ++y)
    for (int x = 0; x < kW; ++x)
      if (f1.canvas.GetPixel(x, y) != f2.canvas.GetPixel(x, y)) grid_same = false;
  Check(grid_same, "header redraw touches the header band only");
  view.SetBattery(84, false);
  view.SetClock(-1, -1);

  // The book menu (ui/item_menu, a book held; docs/shelf-ja.md):
  // only the items that work; none: not opened.
  {
    ui::ItemMenu menu;
    Check(!menu.Open("題名", {}) && !menu.IsOpen(), "menu: no item, not opened");
    const std::string title = "海辺の町の、とても長い題名の物語 特装版 第12巻・限定カバー付き";
    Check(menu.Open(title, {{1, "フォルダのサムネイルに使用"}}), "menu: one item");
    const ui::Rect box = menu.BoxRect();
    Check(box.x > 0 && box.x + box.w < kW && box.y > 72 && box.y + box.h < kH && box.h == 76 + 76 + 16,
          "menu: in the middle, a title and a row");
    Frame fm;
    view.Draw(fm.canvas);
    menu.Draw(fm.canvas);
    WritePgm(fm.canvas, out + "_menu.pgm");
    Check(menu.HandleTap(box.x + box.w / 2, box.y + 30) == ui::ItemMenu::kNothing && menu.IsOpen(),
          "menu: the title does nothing");
    Check(menu.HandleTap(box.x + box.w / 2, box.y + 76 + 30) == 1 && !menu.IsOpen(), "menu: the item picked, closed");
    Check(menu.Open(title, {{1, "フォルダのサムネイルに使用"}, {2, "サムネイルを自動に戻す"}}) &&
              menu.BoxRect().h == 76 + 2 * 76 + 16 &&
              menu.HandleTap(box.x + box.w / 2, menu.BoxRect().y + 76 + 76 + 30) == 2,
          "menu: two items, the second picked");
    Check(menu.Open(title, {{1, "フォルダのサムネイルに使用"}}) && menu.HandleTap(10, 10) == ui::ItemMenu::kClosed &&
              !menu.IsOpen(),
          "menu: a tap outside closes");
  }

  Check(view.Turn(1), "page 2");
  Frame f3;
  view.Draw(f3.canvas);
  WritePgm(f3.canvas, out + "_root2.pgm");
  // Going to a page by number (the slider's jump), without listing again.
  Check(!view.GoToPage(1) && view.GoToPage(0) && view.Page() == 0 && view.GoToPage(5) && view.Page() == 1,
        "go to a page (clamped; false when shown)");
  {
    // The bookshelf with its page slider up (page 1 on the left, the first name).
    static shelf::ShelfView* s_view = &view;
    ui::PageSlider slider;
    slider.SetFirstOnLeft(true);
    slider.SetCaption([](int page) { return s_view->FirstName(page); });
    slider.Open(view.Page(), view.PageCount());
    Frame fs;
    view.Draw(fs.canvas);
    slider.Draw(fs.canvas);
    WritePgm(fs.canvas, out + "_slider.pgm");
    Check(slider.PanelRect().y + slider.PanelRect().h == kH, "slider: along the bottom edge");
  }

  Check(view.Load(series), "open the series folder");
  Check(view.PageCount() == 1, "subfolder: one page");
  Check(view.HitTest(342, 1216 - 10).kind == shelf::ShelfView::HitKind::None, "one page: the bottom edge does nothing");
  Check(view.HitTest(342, 20).kind == shelf::ShelfView::HitKind::Up, "subfolder header: go up");
  Frame f4;
  view.Draw(f4.canvas);
  WritePgm(f4.canvas, out + "_sub.pgm");
  bool no_dots = true;
  for (int x = 0; x < kW; ++x) no_dots &= f4.canvas.GetPixel(x, 1216 - 14) == 15;
  Check(no_dots, "one page: no dots");

  std::printf(g_failures ? "FAILED: %d\n" : "ALL OK\n", g_failures);
  return g_failures ? 1 : 0;
}
