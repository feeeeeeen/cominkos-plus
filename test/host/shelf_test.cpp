// Host test of the bookshelf parts (main/shelf/library, thumbs): folder
// listing and order, folder covers, display names, thumbnails made from a
// real CBZ, and the clean-up of stale thumbnails.
//
// Usage: shelf_test WORKDIR SAMPLE.CBZ   (WORKDIR is emptied and used)
// Writes WORKDIR/thumb.pgm (the sample's thumbnail) to look at.

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "cbz_book.h"
#include "folder_cover.h"
#include "last_book.h"
#include "recent_books.h"
#include "resume_book.h"
#include "library.h"
#include "thumbs.h"

namespace viewer {
// comic_reader.cc (panel code) is not built here.
bool ReaderEnsureDataDir() {
  _mkdir(READER_DATA_DIR);
  return true;
}
}  // namespace viewer

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++g_failures;
}

// The books the history counts as there (recent_books::SetExistsForTest()).
std::set<std::string> g_present;
bool Present(const std::string& path) {
  return g_present.count(path) != 0;
}

void Touch(const std::string& path, const std::string& data = "x") {
  std::ofstream(path, std::ios::binary) << data;
}

bool Copy(const std::string& from, const std::string& to) {
  std::ifstream in(from, std::ios::binary);
  if (!in) return false;
  std::ofstream(to, std::ios::binary) << in.rdbuf();
  return true;
}

std::vector<std::string> Names(const std::vector<shelf::Entry>& entries) {
  std::vector<std::string> names;
  for (const auto& e : entries) names.push_back((e.dir ? "D:" : "") + e.name);
  return names;
}

std::string Join(const std::vector<std::string>& v) {
  std::string s;
  for (const auto& x : v) s += (s.empty() ? "" : ", ") + x;
  return s;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::printf("usage: shelf_test WORKDIR SAMPLE.CBZ\n");
    return 2;
  }
  const std::string work = argv[1];
  const std::string sample = argv[2];
  _mkdir(work.c_str());
  if (_chdir(work.c_str()) != 0) return 2;
  // READER_DATA_DIR is relative (build.cmd): it lands in WORKDIR (start it empty).

  // A small library.
  _mkdir("comics");
  _mkdir("comics/Vol B");
  _mkdir("comics/Vol A");
  _mkdir("comics/Vol A/inner");
  _mkdir("comics/Empty");
  Touch("comics/10.cbz");
  Touch("comics/2.cbz");
  Touch("comics/a.ZIP");
  Touch("comics/.hidden.cbz");
  Touch("comics/notes.txt");
  Touch("comics/Vol A/inner/deep.cbz");
  Touch("comics/Vol A/1.cbz");
  Copy(sample, "comics/Vol B/sample.cbz");

  std::vector<shelf::Entry> entries;
  Check(shelf::ListFolder("comics", &entries), "list the root");
  const std::string order = Join(Names(entries));
  std::printf("     %s\n", order.c_str());
  Check(order == "D:Empty, D:Vol A, D:Vol B, 2.cbz, 10.cbz, a.ZIP", "folders first, natural order, books only");
  Check(entries.size() == 6 && entries[3].path == "comics/2.cbz", "entry paths");
  Check(shelf::DisplayName(entries[4]) == "10" && shelf::DisplayName(entries[0]) == "Empty", "display names");

  // Book titles (docs/shelf-ja.md 3.): leading [..] (..) and spaces removed.
  const struct {
    const char* file;
    const char* title;
  } kTitles[] = {
      {"[作者] 題名 第01巻.cbz", "題名 第01巻"},
      {"(一般コミック) [作者] 題名 v02.zip", "題名 v02"},
      {"［作者］［出版社］題名.cbz", "題名"},
      {"題名 [完全版].cbz", "題名"},
      // The same at the end; a group of digits only is the volume and stays.
      {"[作者] 題名 第01巻 [DL版].cbz", "題名 第01巻"},
      {"題名 第02巻（書籍シリーズ名）.cbz", "題名 第02巻"},
      {"(一般) [作者] 題名 v03 (シリーズ) [DL版] .zip", "題名 v03"},
      {"題名 [前編] 第01巻.cbz", "題名 [前編] 第01巻"},
      {"題名 (2).cbz", "題名 (2)"},
      {"題名（１２）.cbz", "題名（１２）"},
      {"題名 (2) [DL版].cbz", "題名 (2)"},
      {"題名 第01巻 DL版].cbz", "題名 第01巻 DL版]"},
      {"[作者] [DL版].cbz", "[作者] [DL版]"},
      {"[作者].cbz", "[作者]"},
      {"[作者 題名.cbz", "[作者 題名"},
      {"（成年）　［作者］　題名.cbz", "題名"},
      {"[作者] (題名.cbz", "(題名"},
      {"[作者）題名].cbz", ""},  // closed by its own kind only: "]" ends it, nothing left -> whole name
      {"comics/Vol A/[作者] 題名.cbz", "題名"},
      {"題名", "題名"},
  };
  for (const auto& t : kTitles) {
    std::string want = t.title;
    if (want.empty()) want = "[作者）題名]";
    const std::string got = shelf::BookTitle(t.file);
    char what[160];
    std::snprintf(what, sizeof(what), "title of %s -> %s (got %s)", t.file, want.c_str(), got.c_str());
    Check(got == want, what);
  }
  Check(shelf::DisplayName({"[作者] 題名", "comics/[作者] 題名", true}) == "[作者] 題名", "folder names unchanged");
  Check(shelf::DisplayName({"[作者] 題名.cbz", "comics/[作者] 題名.cbz", false}) == "題名", "book display name");

  // Dot names never appear: the data folder, macOS "._" files, ".hidden.cbz".
  _mkdir("comics/.cominkos-plus");
  Touch("comics/._2.cbz");
  shelf::ListFolder("comics", &entries);
  const std::string shown = Join(Names(entries));
  std::printf("     %s\n", shown.c_str());
  Check(shown == "D:Empty, D:Vol A, D:Vol B, 2.cbz, 10.cbz, a.ZIP", "dot names hidden");

  // Books by the title the bookshelf shows, folders by name;
  // full-width digits are numbers too. Made-up names only.
  {
    struct Pair {
      const char* a;
      const char* b;
    };
    const Pair kLess[] = {
        {"2", "10"},          {"２", "１０"},          {"2", "１０"},   {"２", "10"},
        {"巻2", "巻１０"},    {"巻02", "巻３"},        {"abc", "ABD"},  {"Abc 9", "abc 10"},
        {"題名", "題名 1"},   {"題名１", "題名a"},     {"題名1", "題名a"}, {" x", "1"},
        {"9", "Ａ"},          {"１", "Ａ"},            {"０９", "10"},
    };
    for (const Pair& p : kLess) {
      char what[160];
      std::snprintf(what, sizeof(what), "name order: %s < %s", p.a, p.b);
      Check(shelf::ShelfNameLess(p.a, p.b) && !shelf::ShelfNameLess(p.b, p.a), what);
    }
    const Pair kSame[] = {{"2", "２"}, {"02", "2"}, {"ABC", "abc"}, {"巻０１２", "巻12"}, {"", ""}};
    for (const Pair& p : kSame) {
      char what[160];
      std::snprintf(what, sizeof(what), "name order: %s same as %s", p.a, p.b);
      Check(!shelf::ShelfNameLess(p.a, p.b) && !shelf::ShelfNameLess(p.b, p.a), what);
    }
    // The ASCII rule of viewer::NaturalLess() is kept for ASCII names.
    const char* kAscii[] = {"a", "A1", "a2", "a10", "B", "b01x", "z", "1", "01", "100", "_x", "x y"};
    bool same = true;
    for (const char* a : kAscii) {
      for (const char* b : kAscii) same = same && shelf::ShelfNameLess(a, b) == viewer::NaturalLess(a, b);
    }
    Check(same, "name order: ASCII names as viewer::NaturalLess()");

    _mkdir("order");
    _mkdir("order/フォルダ１０");
    _mkdir("order/フォルダ2");
    _mkdir("order/[作者] フォルダ");
    const char* kBooks[] = {
        "[作者Z] 物語 第１０巻.cbz", "(同人誌) [作者A] 物語 第2巻.cbz", "物語 第１巻 [DL版].zip",
        "[作者B] 物語 第02巻.cbz",   "[作者A] 物語 第02巻.cbz",          "(一般) alpha 3.cbz",
        "[作者C] Alpha 2.cbz",       "beta.cbz",                          "[作者] [DL版].cbz",
    };
    for (const char* b : kBooks) Touch(std::string("order/") + b);
    shelf::ListFolder("order", &entries);
    std::vector<std::string> titles;
    for (const auto& e : entries) titles.push_back((e.dir ? "D:" : "") + shelf::DisplayName(e));
    const std::string by_title = Join(titles);
    const std::string by_name = Join(Names(entries));
    std::printf("     %s\n     %s\n", by_title.c_str(), by_name.c_str());
    Check(by_title ==
              "D:[作者] フォルダ, D:フォルダ2, D:フォルダ１０, [作者] [DL版], Alpha 2, alpha 3, beta, "
              "物語 第１巻, 物語 第2巻, 物語 第02巻, 物語 第02巻, 物語 第１０巻",
          "books by title, folders by name (full-width digits as numbers)");
    Check(by_name ==
              "D:[作者] フォルダ, D:フォルダ2, D:フォルダ１０, [作者] [DL版].cbz, [作者C] Alpha 2.cbz, "
              "(一般) alpha 3.cbz, beta.cbz, 物語 第１巻 [DL版].zip, (同人誌) [作者A] 物語 第2巻.cbz, "
              "[作者A] 物語 第02巻.cbz, [作者B] 物語 第02巻.cbz, [作者Z] 物語 第１０巻.cbz",
          "the same title: by file name");
    // The same every time.
    std::vector<shelf::Entry> again;
    shelf::ListFolder("order", &again);
    Check(Join(Names(again)) == by_name, "the same order when listed again");
    // The EPUB bookshelf keeps the file names' order (viewer::NaturalLess()).
    _mkdir("order_epub");
    _mkdir("order_epub/話１０");
    _mkdir("order_epub/話2");
    for (const char* b : {"[作者Z] 話 1.epub", "[作者A] 話 2.epub", "話 １０.epub", "話 ２.epub", "b.cbz"}) {
      Touch(std::string("order_epub/") + b);
    }
    shelf::ListEpubFolder("order_epub", &entries);
    const std::string epubs = Join(Names(entries));
    std::printf("     %s\n", epubs.c_str());
    Check(epubs == "D:話2, D:話１０, [作者A] 話 2.epub, [作者Z] 話 1.epub, 話 １０.epub, 話 ２.epub",
          "EPUB listing: file names in natural order, as before");
    // A folder's automatic cover: the first book in this order.
    Touch("order/フォルダ2/[作者A] 話 2.cbz");
    Touch("order/フォルダ2/[作者Z] 話 １.cbz");
    std::string first;
    Check(shelf::FindFolderCover("order/フォルダ2", &first, nullptr) && first == "order/フォルダ2/[作者Z] 話 １.cbz",
          "folder cover: the first book by title");
  }

  std::string cover;
  Check(shelf::FindFolderCover("comics/Vol A", &cover, nullptr) && cover == "comics/Vol A/inner/deep.cbz",
        "folder cover: listing order, into subfolders as met");
  Check(shelf::FindFolderCover("comics/Vol A", &cover,
                               [](const std::string& b) { return b.find("deep") == std::string::npos; }) &&
            cover == "comics/Vol A/1.cbz",
        "folder cover: skips books that cannot have one");
  Check(!shelf::FindFolderCover("comics/Empty", &cover, nullptr), "empty folder: no cover");

  // Books chosen as folder covers (main/shelf/folder_cover).
  {
    namespace fc = shelf::folder_cover;
    const std::string record = std::string(READER_DATA_DIR) + "/folder_covers.txt";
    std::remove(record.c_str());
    fc::Invalidate();
    auto chosen = [](const std::string& dir) { return fc::Get(dir); };
    std::string (*lookup)(const std::string&) = chosen;
    Check(fc::FolderOf("comics/Vol A/1.cbz") == "comics/Vol A" && fc::Get("comics/Vol A").empty() &&
              !fc::IsChosen("comics/Vol A/1.cbz"),
          "cover record: none at first");
    Check(fc::Set("comics/Vol A/1.cbz") && fc::Get("comics/Vol A") == "comics/Vol A/1.cbz" &&
              fc::IsChosen("comics/Vol A/1.cbz") && !fc::IsChosen("comics/Vol A/inner/deep.cbz"),
          "cover record: a book chosen for its folder");
    Check(shelf::FindFolderCover("comics/Vol A", &cover, nullptr, 8, lookup) && cover == "comics/Vol A/1.cbz",
          "folder cover: the chosen book before the listing");
    Check(shelf::FindFolderCover("comics", &cover, nullptr, 8, lookup) && cover == "comics/Vol A/1.cbz",
          "folder cover: a choice in a folder inside carries up");
    Check(shelf::FindFolderCover("comics/Vol A", &cover,
                                 [](const std::string& b) { return b.find("1.cbz") == std::string::npos; }, 8,
                                 lookup) &&
              cover == "comics/Vol A/inner/deep.cbz",
          "folder cover: a chosen book without a thumbnail: automatic");
    // A choice in the folder inside; the folder's own choice comes first.
    Touch("comics/Vol A/inner/zz.cbz");
    Check(fc::Set("comics/Vol A/inner/zz.cbz") && fc::Clear("comics/Vol A") && fc::Get("comics/Vol A").empty(),
          "cover record: back to automatic");
    Check(shelf::FindFolderCover("comics/Vol A", &cover, nullptr, 8, lookup) && cover == "comics/Vol A/inner/zz.cbz",
          "folder cover: the folder inside's choice");
    Check(fc::Set("comics/Vol A/1.cbz") && shelf::FindFolderCover("comics/Vol A", &cover, nullptr, 8, lookup) &&
              cover == "comics/Vol A/1.cbz",
          "folder cover: the folder's own choice first");
    // Kept in the file; another book of the same folder replaces it.
    fc::Invalidate();
    Check(fc::Get("comics/Vol A") == "comics/Vol A/1.cbz" && fc::Get("comics/Vol A/inner") == "comics/Vol A/inner/zz.cbz",
          "cover record: read back from the file");
    Check(fc::Set("comics/Vol A/inner/deep.cbz") && fc::Get("comics/Vol A/inner") == "comics/Vol A/inner/deep.cbz",
          "cover record: another book of the folder replaces it");
    // A chosen book gone: automatic, and its line goes at the next write.
    Check(fc::Set("comics/Vol A/inner/zz.cbz"), "cover record: (set up)");
    std::remove("comics/Vol A/inner/zz.cbz");
    Check(shelf::FindFolderCover("comics/Vol A/inner", &cover, nullptr, 8, lookup) &&
              cover == "comics/Vol A/inner/deep.cbz",
          "folder cover: a chosen book gone: automatic");
    Check(fc::Set("comics/Vol A/1.cbz"), "cover record: (written again)");
    fc::Invalidate();
    Check(fc::Get("comics/Vol A/inner").empty() && fc::Get("comics/Vol A") == "comics/Vol A/1.cbz",
          "cover record: the gone book's line dropped");
    Check(!fc::Set("comics/a\tb.cbz") && !fc::Set("nofolder.cbz"), "cover record: names that cannot be written refused");
    // At most kMaxRows lines: the oldest go.
    _mkdir("covers");
    const int rows = fc::kMaxRows + 5;
    for (int i = 0; i < rows; ++i) {
      const std::string dir = "covers/f" + std::to_string(i);
      _mkdir(dir.c_str());
      Touch(dir + "/b.cbz");
      fc::Set(dir + "/b.cbz");
    }
    fc::Invalidate();
    // 1 + 505 lines: the 6 oldest (comics/Vol A, f0..f4) dropped.
    Check(fc::Get("comics/Vol A").empty() && fc::Get("covers/f4").empty() && fc::Get("covers/f5") == "covers/f5/b.cbz" &&
              fc::Get("covers/f" + std::to_string(rows - 1)) == "covers/f" + std::to_string(rows - 1) + "/b.cbz",
          "cover record: at most 500 lines, the oldest dropped");
    std::remove(record.c_str());
    fc::Invalidate();
    // A save cut between removing the file and renaming its temporary
    //: the whole temporary is read and moved.
    const std::string record_tmp = std::string(READER_DATA_DIR) + "/folder_covers.tmp";
    Touch(record_tmp, "comics/Vol A\t1.cbz\n");
    fc::Invalidate();
    Check(fc::Get("comics/Vol A") == "comics/Vol A/1.cbz" && std::ifstream(record).good() &&
              !std::ifstream(record_tmp).good(),
          "cover record: only the temporary left: read and moved into place");
    std::remove(record.c_str());
    Touch(record_tmp, "comics/Vol A\t1.cb");  // cut off while written
    fc::Invalidate();
    Check(fc::Get("comics/Vol A").empty(), "cover record: a temporary cut off while written is not read");
    std::remove(record_tmp.c_str());
    fc::Invalidate();
  }

  // Thumbnails.
  const std::string book = "comics/Vol B/sample.cbz";
  Check(!shelf::HasThumb(book), "no thumbnail yet");
  Check(shelf::MakeThumb(book, nullptr), "make a thumbnail from the sample");
  Check(shelf::HasThumb(book), "thumbnail file has the right size");
  std::vector<uint8_t> packed(shelf::kThumbBytes);
  Check(shelf::LoadThumb(book, packed.data()), "load it back");
  int dark = 0;
  int light = 0;
  for (uint8_t b : packed) {
    for (int v : {b >> 4, b & 15}) {
      dark += v < 4 ? 1 : 0;
      light += v > 11 ? 1 : 0;
    }
  }
  Check(dark > 0 && light > 0, "thumbnail has dark and light pixels");
  if (FILE* f = std::fopen("thumb.pgm", "wb")) {
    std::fprintf(f, "P5\n%d %d\n255\n", shelf::kThumbW, shelf::kThumbH);
    for (int i = 0; i < shelf::kThumbW * shelf::kThumbH; ++i) {
      const uint8_t b = packed[i / 2];
      std::fputc(((i & 1) ? (b & 15) : (b >> 4)) * 17, f);
    }
    std::fclose(f);
  }
  Check(!shelf::MakeThumb("comics/10.cbz", nullptr), "not a real archive: no thumbnail");

  // Clean-up: a stale thumbnail, a half-written one (in their subfolders,
  // thumbs/<first hex digit>/) and a stranger's file.
  const std::string dir = READER_DATA_DIR "/thumbs/";
  _mkdir((dir + "0").c_str());
  _mkdir((dir + "f").c_str());
  Touch(dir + "0/0123456789abcdef_200x280.t4");
  Touch(dir + "f/fedcba9876543210_200x280.t4.tmp");
  Touch(dir + "readme.txt");
  Check(shelf::PruneThumbs("comics", nullptr) == 2, "prune removes the stale and the half-written file");
  Check(shelf::HasThumb(book), "prune keeps the sample's thumbnail");
  Check(std::ifstream(dir + "readme.txt").good(), "prune leaves other files alone");
  // Replaced under the same name (different size): its old thumbnail is stale
  // (on the device, the PC replaces it: the sizes and times are forgotten then).
  Touch(book, "replaced");
  shelf::ForgetBookStamps();
  Check(!shelf::HasThumb(book), "a replaced book has no thumbnail (name includes size and time)");
  Check(shelf::PruneThumbs("comics", nullptr) == 1, "prune removes the replaced book's old thumbnail");
  Check(shelf::PruneThumbs("no-such-folder", nullptr) == -1, "unreadable root: nothing deleted");
  Copy(sample, "comics/Vol B/sample.cbz");
  shelf::ForgetBookStamps();
  Check(shelf::MakeThumb(book, nullptr), "make the thumbnail again");

  // The flat folder of before the split (docs/shelf-ja.md):
  // as an older firmware left it, the thumbnails at thumbs/<name> and no mark.
  {
    std::vector<uint8_t> before(shelf::kThumbBytes);
    Check(shelf::LoadThumb(book, before.data()), "the sample's thumbnail (in its subfolder)");
    const std::string book2 = "comics/Vol B/second.cbz";
    Copy(sample, book2);
    Check(shelf::MakeThumb(book2, nullptr), "a second book's thumbnail");
    // Every file of the subfolders back to the flat folder.
    std::vector<std::string> names;
    for (const char* sub : {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "a", "b", "c", "d", "e", "f"}) {
      if (DIR* d = opendir((dir + sub).c_str())) {
        while (dirent* e = readdir(d)) {
          const std::string name = e->d_name;
          if (name.size() > 20) names.push_back(std::string(sub) + "/" + name);
        }
        closedir(d);
      }
    }
    Check(names.size() == 2, "two thumbnails in the subfolders");
    if (names.size() != 2) return 1;
    for (const std::string& n : names) std::rename((dir + n).c_str(), (dir + n.substr(2)).c_str());
    std::remove((dir + "split16").c_str());
    shelf::ForgetBookStamps(); // (looks for the mark again)
    Check(shelf::HasThumb(book) && shelf::HasThumb(book2), "not moved yet: found where they were");
    std::vector<uint8_t> flat(shelf::kThumbBytes);
    Check(shelf::LoadThumb(book, flat.data()) && flat == before, "not moved yet: read where it was, the same");
    // One in both places (a move cut off by the power; which book's does not
    // matter: the two thumbnails are of the same picture), and a half-written one.
    Copy(dir + names[1].substr(2), dir + names[1]);
    Touch(dir + "aaaaaaaaaaaaaaaa_200x280_v2a2d0.t4.tmp");
    Check(shelf::MigrateThumbs(nullptr) == 1, "moved: one; the one in both places removed from both");
    Check(std::ifstream(dir + "split16").good(), "the mark: none left in the old place");
    int flat_left = 0;
    if (DIR* d = opendir(dir.c_str())) {
      while (dirent* e = readdir(d)) flat_left += std::strlen(e->d_name) > 20 ? 1 : 0;
      closedir(d);
    }
    Check(flat_left == 0, "nothing of ours left in the old place (the half-written one removed too)");
    Check(std::ifstream(dir + names[0]).good() && !std::ifstream(dir + names[1]).good() &&
              !std::ifstream(dir + names[1].substr(2)).good(),
          "the first in its subfolder; the doubled one in neither place");
    const bool book_has = shelf::HasThumb(book);
    const bool book2_has = shelf::HasThumb(book2);
    Check(book_has != book2_has, "one book keeps its thumbnail, the other's is made again");
    const std::string kept = book_has ? book : book2;
    std::vector<uint8_t> moved(shelf::kThumbBytes);
    Check(shelf::LoadThumb(kept, moved.data()) && moved == before, "the moved thumbnail reads the same");
    Check(shelf::MigrateThumbs(nullptr) == 0, "moved once: nothing more");
    std::remove(book2.c_str());
    if (!book_has) Check(shelf::MakeThumb(book, nullptr), "the sample's made again");
    shelf::PruneThumbs("comics", nullptr); // (the second book's, if it was kept)
    Check(shelf::HasThumb(book), "the sample has its thumbnail");
  }

  // Tone settings: other values, other file; the earlier one is pruned.
  auto level_sum = [&]() {
    long sum = 0;
    if (!shelf::LoadThumb(book, packed.data())) return -1L;
    for (uint8_t b : packed) sum += (b >> 4) + (b & 15);
    return sum;
  };
  Check(shelf::ThumbAutoTone() == shelf::kThumbAutoToneDefault && shelf::ThumbDarken() == shelf::kThumbDarkenDefault,
        "thumbnail tone defaults");
  shelf::SetThumbTone(0, 0);
  Check(!shelf::HasThumb(book), "tone change: the thumbnail is made again");
  Check(shelf::MakeThumb(book, nullptr), "make it with no levels");
  const long plain = level_sum();
  Check(shelf::PruneThumbs("comics", nullptr) == 1 && shelf::HasThumb(book),
        "prune removes the thumbnail of the earlier tone");
  shelf::SetThumbTone(0, 6);
  Check(shelf::MakeThumb(book, nullptr), "make it with darkness 6");
  const long dark6 = level_sum();
  Check(plain > 0 && dark6 > 0 && dark6 < plain, "darkness 6 makes the thumbnail darker");
  shelf::SetThumbTone(9, 9);
  Check(shelf::ThumbAutoTone() == shelf::kThumbAutoToneDefault && shelf::ThumbDarken() == shelf::kThumbDarkenDefault,
        "out-of-range tone -> defaults");
  Check(shelf::MakeThumb(book, nullptr), "make it with the defaults (auto levels)");
  // An old-name file (before the tone in the name) is ours and pruned.
  Touch(dir + "0123456789abcdef_200x280.t4");
  Check(shelf::PruneThumbs("comics", nullptr) == 3 && shelf::HasThumb(book),
        "prune removes the a0d0, a0d6 and old-name files, keeps the current one");
  Check(shelf::DeleteAllThumbs() == 1 && !shelf::HasThumb(book) && std::ifstream(dir + "readme.txt").good(),
        "clear the cache: every thumbnail, nothing else");

  // The books read lately (recent_books) and the book opened
  // last on top of it (last_book). Books "there" are the ones in g_present.
  namespace lb = shelf::last_book;
  namespace rb = shelf::recent_books;
  rb::SetExistsForTest(Present);
  const std::string data = std::string(READER_DATA_DIR);
  const std::string recent_file = data + "/recent.txt";
  const std::string old_file = data + "/last_book.txt";
  const auto read_text = [](const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  const auto paths = [](const std::vector<rb::Entry>& v) {
    std::vector<std::string> out;
    for (const auto& e : v) out.push_back(e.path);
    return out;
  };
  const std::string book_a = "/sdcard/comics/[作者] 題名/第01巻.cbz";
  const std::string book_b = "/sdcard/comics/b.cbz";
  const std::string book_c = "/sdcard/comics/c.cbz";
  g_present = {book_a, book_b, book_c};

  // last_book.txt (before 2026-11-28) taken over once.
  std::remove(recent_file.c_str());
  std::ofstream(old_file, std::ios::binary) << book_b << "\r\n";
  Check(lb::Load() == book_b, "last_book.txt: its book is the one opened last");
  Check(read_text(recent_file) == "comic\t-\t" + book_b + "\n" && !std::ifstream(old_file).good(),
        "last_book.txt: written into recent.txt and removed");
  Check(rb::Load().size() == 1, "last_book.txt: one book in the history");

  // Opening books: to the top, one line a book, newest first.
  Check(lb::Record(book_a, "2026-11-28 21:05") && lb::Load() == book_a, "record and read back");
  Check(rb::Touch(book_c, "-") && rb::Touch(book_a, "2026-11-28 21:30"), "two more opened");
  Check(Join(paths(rb::Load())) == Join({book_a, book_c, book_b}), "newest first, the book again moved up");
  Check(read_text(recent_file) == "comic\t2026-11-28 21:30\t" + book_a + "\ncomic\t-\t" + book_c + "\ncomic\t-\t" +
                                      book_b + "\n",
        "file: kind, time, path a line, split by tabs");
  Check(!std::ifstream(data + "/recent.tmp").good(), "no temporary file left");
  Check(!lb::Record("") && !lb::Record("a\nb") && !rb::Touch("a\tb", "-"), "empty, multi-line or tabbed paths refused");
  Check(lb::Load() == book_a, "refused paths leave the history");

  // A book that is gone: not returned, dropped at the next write.
  g_present = {book_a, book_b};
  Check(Join(paths(rb::Load())) == Join({book_a, book_b}), "a book gone is not returned");
  Check(read_text(recent_file).find(book_c) != std::string::npos, "...but its line stays until the next write");
  Check(rb::Touch(book_b, "-") && read_text(recent_file).find(book_c) == std::string::npos,
        "the next write drops it");
  g_present = {book_b};
  Check(lb::Load() == book_b, "the newest that is still there is the book opened last");
  g_present = {};
  Check(lb::Load().empty(), "none there: no book opened last");
  g_present = {book_a, book_b, book_c};

  // Broken lines skipped; a repeated path kept once (its newest line).
  std::ofstream(recent_file, std::ios::binary)
      << "comic\t-\t" << book_a << "\r\n"
      << "no tabs here\n"
      << "pdf\t-\t/sdcard/x.pdf\n"
      << "comic\t-\t\n"
      << "epub\t2026-11-27 08:00\t" << book_c << "\n"
      << "comic\t-\t" << book_a << "\n"
      << "\n"
      << "comic\t\t" << book_b;  // empty time, no line end
  const std::vector<rb::Entry> parsed = rb::Load();
  Check(Join(paths(parsed)) == Join({book_a, book_c, book_b}), "broken lines skipped, a repeat kept once");
  Check(parsed.size() == 3 && parsed[1].kind == rb::Kind::Epub && parsed[1].when == "2026-11-27 08:00" &&
            parsed[2].when == "-",
        "kind and time read (an empty time is \"-\")");

  // The limit: the oldest lines dropped.
  std::vector<rb::Entry> many;
  for (int i = 0; i < 30; ++i) many.push_back(rb::Entry{rb::Kind::Comic, "-", "/b" + std::to_string(i)});
  const std::vector<rb::Entry> capped = rb::MoveToFront(many, rb::Entry{rb::Kind::Comic, "-", "/new"}, 24);
  Check(capped.size() == 24u && capped.front().path == "/new" &&
            capped.back().path == "/b22",
        "the limit (24): the new one on top, the oldest dropped");
  const std::vector<rb::Entry> again = rb::MoveToFront(many, rb::Entry{rb::Kind::Comic, "-", "/b29"}, 24);
  Check(again.front().path == "/b29" && again.size() == 24 && again[1].path == "/b0",
        "a book past the limit opened again comes back on top");
  Check(rb::Parse(rb::Format(capped)).size() == capped.size(), "format and parse round trip");
  g_present.clear();
  for (int i = 0; i < 30; ++i) {
    g_present.insert("/b" + std::to_string(i));
    rb::Touch("/b" + std::to_string(i), "-", rb::Kind::Comic, 24);
  }
  Check(rb::Load().size() == 24u && rb::Newest() == "/b29", "touching 30 books with a limit of 24 keeps the newest 24");
  g_present.insert("/b30");
  Check(rb::Touch("/b30", "-", rb::Kind::Comic, 10) && rb::Load().size() == 10u && rb::Newest() == "/b30",
        "a smaller limit (the setting lowered) cuts the history at the next book");

  // A save cut between removing the file and renaming its temporary: the whole temporary is the history, and the next
  // save keeps its books.
  {
    const std::string recent_tmp = data + "/recent.tmp";
    const std::string kept = read_text(recent_file);
    std::rename(recent_file.c_str(), recent_tmp.c_str());
    Check(rb::Load().size() == 10u && rb::Newest() == "/b30" && read_text(recent_file) == kept &&
              !std::ifstream(recent_tmp).good(),
          "only the temporary left: read and moved into place");
    std::rename(recent_file.c_str(), recent_tmp.c_str());
    g_present.insert("/b31");
    Check(rb::Touch("/b31", "-", rb::Kind::Comic, 24) && rb::Load().size() == 11u,
          "only the temporary left: the next save keeps its books");
    std::rename(recent_file.c_str(), recent_tmp.c_str());
    Touch(recent_tmp, kept.substr(0, kept.size() - 3));  // cut off while written
    Check(rb::Load().empty(), "a temporary cut off while written is not read");
    std::remove(recent_tmp.c_str());
    // A path longer than 300 bytes (the reader's old buffer, review 1.) kept whole.
    std::string long_book = "/sdcard/comics/";
    while (long_book.size() < 420) long_book += "長いフォルダの名前/";
    long_book += "第01巻.cbz";
    g_present.insert(long_book);
    Check(rb::Touch(long_book, "-") && rb::Newest() == long_book, "a path over 300 bytes kept whole");
    Touch(recent_file, kept);  // back to the ten books for the checks below
  }

  // Removing one, clearing all.
  Check(rb::Remove("/b30") && rb::Newest() == "/b29" && rb::Load().size() == 9, "remove one book");
  Check(rb::Clear() && rb::Load().empty() && lb::Load().empty() && !std::ifstream(recent_file).good(),
        "clear the history");
  Check(rb::Clear(), "clearing nothing is fine");

  // The folder test of the bookmark.
  Check(lb::FolderContains("/sdcard/comics", book_a) && lb::FolderContains("/sdcard/comics/", book_a) &&
            lb::FolderContains("/sdcard/comics/[作者] 題名", book_a),
        "folders holding the book (directly or deeper)");
  Check(!lb::FolderContains("/sdcard/com", book_a) && !lb::FolderContains("/sdcard/comics/b.cbz", book_b) &&
            !lb::FolderContains("/sdcard/comics/other", book_a),
        "folders not holding it (name prefix, itself, another folder)");
  Check(lb::FolderContains("/", book_b), "the root holds everything");
  g_present = {book_b};
  Check(lb::Record(book_b), "one more book");
  Check(shelf::DeleteAllThumbs() == 0 && lb::Load() == book_b, "clearing the cache keeps the history");
  // (The books stay "there" by g_present for the resume checks below.)

  // The book to open at the next start (main/app/resume_book): taken once.
  {
    const std::string resume_file = std::string(READER_DATA_DIR) + "/resume.txt";
    auto exists = [](const std::string& p) { return std::ifstream(p, std::ios::binary).good(); };
    Check(resume_book::Take().empty() && !exists(resume_file), "resume: nothing recorded");
    Check(resume_book::Clear(), "resume: clearing nothing is fine");
    Check(resume_book::Record(book_a) && exists(resume_file), "resume: recorded");
    {
      std::ifstream in(resume_file, std::ios::binary);
      std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      Check(text == book_a + "\n", "resume: the path on one line");
    }
    Check(!exists(std::string(READER_DATA_DIR) + "/resume.tmp"), "resume: no temporary file left");
    Check(resume_book::Record(book_b), "resume: another book replaces it");
    Check(resume_book::Take() == book_b && !exists(resume_file), "resume: taken and removed");
    Check(resume_book::Take().empty(), "resume: a second start opens nothing");
    Check(!resume_book::Record("") && !resume_book::Record("a\nb") && !exists(resume_file),
          "resume: empty or multi-line paths refused");
    Check(resume_book::Record(book_a) && resume_book::Clear() && !exists(resume_file) && resume_book::Take().empty(),
          "resume: cleared (sleep or power off from the bookshelf)");
    std::ofstream(resume_file, std::ios::binary) << "";  // an empty file goes too
    Check(resume_book::Take().empty() && !exists(resume_file), "resume: an empty file removed");
    // A save cut between removing the file and renaming its temporary: the whole temporary is taken, and removed.
    const std::string resume_tmp = std::string(READER_DATA_DIR) + "/resume.tmp";
    std::ofstream(resume_tmp, std::ios::binary) << book_a << "\n";
    Check(resume_book::Take() == book_a && !exists(resume_tmp) && !exists(resume_file),
          "resume: only the temporary left: taken and removed");
    std::ofstream(resume_tmp, std::ios::binary) << book_a;  // cut off while written
    Check(resume_book::Take().empty() && !exists(resume_tmp), "resume: a temporary cut off while written: removed, not taken");
    std::ofstream(resume_file, std::ios::binary) << book_b << "\n";
    std::ofstream(resume_tmp, std::ios::binary) << book_a << "\n";  // a write cut before the file went
    Check(resume_book::Take() == book_b && !exists(resume_tmp) && resume_book::Take().empty(),
          "resume: the file before a temporary, and both removed");
    std::string long_book = "/sdcard/comics/";
    while (long_book.size() < 420) long_book += "長いフォルダの名前/";
    long_book += "第01巻.cbz";
    Check(resume_book::Record(long_book) && resume_book::Take() == long_book, "resume: a path over 300 bytes kept whole");
    Check(lb::Load() == book_b, "resume: the bookmark record is left alone");
  }

  std::printf(g_failures ? "FAILED: %d\n" : "ALL OK\n", g_failures);
  return g_failures ? 1 : 0;
}
