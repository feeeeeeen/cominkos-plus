// store_test.exe WORK_DIR: main/viewer/page_store on the PC (// 見開きの分割, docs/page-pipeline-ja.md): the book's file of prepared
// frames, without split as before (same key, same layout), and with split two
// entries a page (the second half, or the mark that the image is not split).
// Frames are 4 KB here (FrameBytes() below).
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "page_store.h"
#include "page_view.h"

namespace viewer {

size_t FrameBytes() {
  return 4096;
}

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

std::vector<uint8_t> Frame(int seed) {
  std::vector<uint8_t> f(viewer::FrameBytes());
  for (size_t i = 0; i < f.size(); ++i) f[i] = static_cast<uint8_t>(i * 13 + seed * 7 + (i >> 8));
  return f;
}

long FileSize(const std::string& path) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  return in.good() ? static_cast<long>(in.tellg()) : -1;
}

// KeyFor() as it was before 2026-11-25: books read without split keep their files.
uint64_t OldKey(const viewer::ViewSettings& s) {
  uint64_t h = 1469598103934665603ULL;
  const uint32_t fields[] = {2u,
                             s.tone.autoTone,
                             s.tone.darken,
                             static_cast<uint32_t>(s.tone.dither),
                             static_cast<uint32_t>(s.resample),
                             s.upscale ? 1u : 0u,
                             s.trim ? 1u : 0u,
                             static_cast<uint32_t>(s.sharpen),
                             s.gray8 ? 1u : 0u,
                             s.ppa ? 1u : 0u,
                             s.hw_jpeg ? 1u : 0u,
                             static_cast<uint32_t>(s.position)};
  const unsigned char* p = reinterpret_cast<const unsigned char*>(fields);
  for (size_t i = 0; i < sizeof(fields); ++i) {
    h ^= p[i];
    h *= 1099511628211ULL;
  }
  return h;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: store_test WORK_DIR\n");
    return 2;
  }
  _mkdir(argv[1]);
  if (_chdir(argv[1]) != 0) return 2;
  namespace ps = viewer::page_store;
  const char* book = "book.cbz";
  std::ofstream(book, std::ios::binary) << "a stand-in book";

  viewer::ViewSettings plain;
  plain.tone.autoTone = 3;
  plain.ppa = true;
  viewer::ViewSettings split = plain;
  split.split = 1;
  const uint64_t plain_key = ps::KeyFor(plain);
  const uint64_t split_key = ps::KeyFor(split);
  Check(plain_key == OldKey(plain), "no split: the key as before (stored books stay valid)");
  Check(split_key != plain_key && ps::KeyFor(viewer::ViewSettings{split}) == split_key, "split: a key of its own");
  viewer::ViewSettings left = split;
  left.split = 2;
  Check(ps::KeyFor(left) != split_key, "right first and left first: different keys");

  constexpr int kPages = 5;
  const size_t fb = viewer::FrameBytes();
  std::vector<uint8_t> back(fb);

  // Without split: one entry a page, as before.
  ps::Open(book, kPages, plain);
  std::string file;
  const auto f2 = Frame(2);
  Check(ps::Save(2, plain_key, f2.data()) && ps::Load(2, plain_key, back.data()) && back == f2,
        "no split: page stored and read back");
  Check(!ps::Load(2, plain_key, back.data(), nullptr, 1) && !ps::Save(3, plain_key, f2.data(), nullptr, 1),
        "no split: there is no second half");
  Check(!ps::MarkSingle(2, plain_key) && ps::Halves(2, plain_key) == 0, "no split: no halves kept");
  ps::Close();
  ps::Open(book, kPages, plain);
  Check(ps::Load(2, plain_key, back.data()) && back == f2 && !ps::Load(1, plain_key, back.data()),
        "no split: kept across opening the book again");

  // Split on: the settings change starts the file again, two entries a page.
  ps::SetSettings(split);
  Check(!ps::Load(2, split_key, back.data()), "split on: the frames made without it dropped");
  const auto a1 = Frame(10);
  const auto a3 = Frame(30);
  const auto b3 = Frame(31);
  Check(ps::Save(1, split_key, a1.data()) && ps::MarkSingle(1, split_key), "split: a page that is not wide");
  Check(ps::Save(3, split_key, a3.data()) && ps::Save(3, split_key, b3.data(), nullptr, 1), "split: both halves");
  Check(ps::Halves(1, split_key) == 1 && ps::Halves(3, split_key) == 2 && ps::Halves(4, split_key) == 0 &&
            ps::Halves(5, split_key) == 0,
        "split: what the store knows of each page");
  Check(!ps::Load(1, split_key, back.data(), nullptr, 1), "split: no second half of a page that is not wide");
  Check(ps::Load(3, split_key, back.data(), nullptr, 0) && back == a3 && ps::Load(3, split_key, back.data(), nullptr, 1) &&
            back == b3,
        "split: the halves read back");
  Check(!ps::MarkSingle(3, split_key) && ps::Halves(3, split_key) == 2, "split: a stored half is not overwritten");
  Check(!ps::Save(3, plain_key, a3.data()) && !ps::Load(3, plain_key, back.data()), "split: an old key refused");
  ps::Close();
  ps::Open(book, kPages, split);
  Check(ps::Halves(1, split_key) == 1 && ps::Halves(3, split_key) == 2 &&
            ps::Load(3, split_key, back.data(), nullptr, 1) && back == b3 &&
            ps::Load(1, split_key, back.data()) && back == a1,
        "split: kept across opening the book again");

  // A damaged second half is made again (its entry emptied).
  ps::Close();
  {
    // The book's file: its name is the FNV-1a of the path.
    uint64_t h = 1469598103934665603ULL;
    for (const char* p = book; *p; ++p) {
      h ^= static_cast<unsigned char>(*p);
      h *= 1099511628211ULL;
    }
    char path[200];
    std::snprintf(path, sizeof(path), "%s/pages/%016llx.pgs", READER_DATA_DIR, static_cast<unsigned long long>(h));
    file = path;
    Check(FileSize(file) == static_cast<long>(32 + 2 * kPages * 8 + 3 * fb), "split: 2 entries a page, 3 frames");
    // The last frame written is page 3's second half: spoil one byte of it.
    std::fstream io(file, std::ios::binary | std::ios::in | std::ios::out);
    io.seekp(static_cast<long>(32 + 2 * kPages * 8 + 2 * fb + 100));
    io.put(static_cast<char>(0x5A));
  }
  ps::Open(book, kPages, split);
  Check(!ps::Load(3, split_key, back.data(), nullptr, 1) && ps::Halves(3, split_key) == 0,
        "split: a damaged second half is not used (the page is made again)");

  // Split off again: one entry a page, the file as without split.
  ps::SetSettings(plain);
  Check(FileSize(file) == static_cast<long>(32 + kPages * 8), "split off: a file of one entry a page again");
  Check(ps::Save(4, plain_key, f2.data()) && ps::Load(4, plain_key, back.data()) && back == f2,
        "split off: pages stored as before");

  // 横表示 (docs/page-pipeline-ja.md): one entry a page
  // as without split, a key of its own for each of 3 and 4.
  viewer::ViewSettings sideways = plain;
  sideways.split = viewer::kSplitLandscape;
  viewer::ViewSettings sideways_all = plain;
  sideways_all.split = viewer::kSplitLandscapeAll;
  const uint64_t sideways_key = ps::KeyFor(sideways);
  const uint64_t sideways_all_key = ps::KeyFor(sideways_all);
  Check(sideways_key != plain_key && sideways_key != split_key && sideways_all_key != plain_key &&
            sideways_all_key != split_key && sideways_key != sideways_all_key,
        "横表示: keys of their own");
  ps::SetSettings(sideways);
  Check(FileSize(file) == static_cast<long>(32 + kPages * 8), "横表示: one entry a page");
  Check(!ps::Load(4, plain_key, back.data()) && !ps::Load(4, sideways_key, back.data()),
        "横表示: the frames made without it dropped");
  const auto l4 = Frame(40);
  Check(ps::Save(4, sideways_key, l4.data()) && ps::Load(4, sideways_key, back.data()) && back == l4 &&
            !ps::Save(5, sideways_key, l4.data(), nullptr, 1) && !ps::MarkSingle(4, sideways_key),
        "横表示: one frame a page, no second half");
  ps::Close();
  ps::Open(book, kPages, sideways);
  Check(ps::Load(4, sideways_key, back.data()) && back == l4, "横表示: kept across opening the book again");
  ps::SetSettings(sideways_all);
  Check(!ps::Load(4, sideways_key, back.data()) && !ps::Load(4, sideways_all_key, back.data()) &&
            FileSize(file) == static_cast<long>(32 + kPages * 8),
        "全て横表示: made again, one entry a page");
  ps::Close();

  std::printf(g_failures ? "FAILED: %d\n" : "ALL OK\n", g_failures);
  return g_failures ? 1 : 0;
}
