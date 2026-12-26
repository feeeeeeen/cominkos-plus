// render_test.exe BOOK.cbz: main/viewer/page_render on the PC (// docs/ui-ja.md). For every page of the book, a frame
// made from the kept pictures (RenderFromMemo()) after a change of the image
// quality settings must be the same, byte for byte, as one made from the
// start with the new settings (RenderImage()), and the kept pictures must be
// used where they can (shaped: 自動レベル, 濃さ, ディザ, 位置, シャープ, 8
// grays; decoded: 余白カット, 縮小, 見開き分割).
//
// The hardware JPEG decoder and the PPA are not on the PC (stand-ins below
// that decline, as the firmware does when they cannot): the software paths.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "cbz_book.h"
#include "hw_image.h"
#include "page_render.h"
#include "page_view.h"

// ---- Stand-ins for the firmware's hardware parts ----------------------------
namespace viewer {
void SetBackgroundStage(const char*) {}
namespace hw {
HwJpegTimes g_hw_jpeg_times;
bool g_bench_trim_copy = false;
bool g_bench_no_packed = false;
int g_bench_layout = 0;
void PackedJpeg::Release() {
  std::free(data);
  data = nullptr;
}
page_image::GrayView PackedJpeg::View() const {
  return page_image::GrayView{};
}
bool PpaShrink(page_image::GrayImage&, int, int) {
  return false;
}
bool PpaShrinkArea(page_image::GrayImage&, const page_image::TrimInfo&, int, int, bool* shrunk) {
  *shrunk = false;
  return true;
}
bool DecodeJpeg(const uint8_t*, size_t, page_image::GrayImage&, page_image::DecodeInfo*, const JpegRoomPlan*,
                bool* no_room) {
  if (no_room != nullptr) *no_room = false;
  return false;
}
bool DecodeJpegPacked(const uint8_t*, size_t, PackedJpeg&, page_image::DecodeInfo*, const JpegRoomPlan*,
                      bool* no_room) {
  if (no_room != nullptr) *no_room = false;
  return false;
}
bool PpaShrinkPacked(const PackedJpeg&, const page_image::TrimInfo&, int, int, page_image::GrayImage&,
                     bool* shrunk) {
  *shrunk = false;
  return false;
}
bool PackedToGray(const PackedJpeg&, page_image::GrayImage&) {
  return false;
}
}  // namespace hw
}  // namespace viewer

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    std::printf("FAIL %s\n", what.c_str());
    ++g_failures;
  }
}

constexpr size_t kFrameBytes = 1216 / 2 * 684;

using viewer::ViewSettings;

// The settings as BuildViewSettings() makes them, from field values.
struct Values {
  int tone = 3;     // 自動レベル 0..5
  int darken = 0;   // 全体の濃さ 0..6
  int dither = 0;   // 0 none, 1 Floyd-Steinberg, 2 Atkinson
  int resize = 1;   // 0 area (both cores), 1 PPA then area, 2 Lanczos
  int trim = 0;     // 余白カット
  int sharpen = 0;  // 0..2
  int position = 0; // 0..2
  bool gray8 = false;
  int split = 0;    // 見開き分割 0..2, 横表示 3 / 4
};

ViewSettings Make(const Values& v) {
  ViewSettings s;
  s.tone.contrast = 0;
  s.tone.white = 0;
  s.tone.autoTone = static_cast<uint8_t>(v.tone);
  s.tone.darken = static_cast<uint8_t>(v.darken);
  s.tone.dither = v.dither == 1   ? page_image::ToneSettings::Dither::FloydSteinberg
                  : v.dither == 2 ? page_image::ToneSettings::Dither::Atkinson
                                  : page_image::ToneSettings::Dither::None;
  switch (v.resize) {
    case 1: s.ppa = true; s.resample = page_image::Resample::AreaParallel; break;
    case 2: s.resample = page_image::Resample::Lanczos; break;
    default: s.resample = page_image::Resample::AreaParallel; break;
  }
  s.hw_jpeg = true; // the firmware's default (declined on the PC)
  s.trim = v.trim != 0;
  s.sharpen = v.sharpen == 1 ? page_image::Sharpen::Light
              : v.sharpen == 2 ? page_image::Sharpen::Strong
                               : page_image::Sharpen::None;
  s.position = v.position == 1   ? page_image::VerticalAlign::Top
               : v.position == 2 ? page_image::VerticalAlign::Bottom
                                 : page_image::VerticalAlign::Center;
  s.gray8 = v.gray8;
  s.split = static_cast<uint8_t>(v.split);
  return s;
}

std::string Describe(const Values& v) {
  char text[128];
  std::snprintf(text, sizeof(text), "tone %d darken %d dither %d resize %d trim %d sharpen %d pos %d gray8 %d split %d",
                v.tone, v.darken, v.dither, v.resize, v.trim, v.sharpen, v.position, v.gray8 ? 1 : 0, v.split);
  return text;
}

struct Frames {
  std::vector<uint8_t> first = std::vector<uint8_t>(kFrameBytes);
  std::vector<uint8_t> second = std::vector<uint8_t>(kFrameBytes);
  bool ok = false;
  bool split = false;
};

// From the start, as without the memo.
Frames Fresh(const uint8_t* data, size_t size, const ViewSettings& s) {
  Frames f;
  f.ok = viewer::RenderImage(data, size, s, f.first.data(), nullptr, nullptr, f.second.data(), &f.split);
  return f;
}

bool Same(const Frames& a, const Frames& b) {
  return a.ok == b.ok && a.split == b.split && a.first == b.first && (!a.split || a.second == b.second);
}

// The step a change of one field may start from.
enum class From { Shaped, Decoded, Any };

uint64_t Fnv(const std::vector<uint8_t>& bytes, uint64_t h = 1469598103934665603ULL) {
  for (uint8_t b : bytes) {
    h ^= b;
    h *= 1099511628211ULL;
  }
  return h;
}

// --hashes: the frames of every page with 見開き分割 0..2 under a few
// settings, one line each, to compare with a build of the sources before
// 横表示 (-DRENDER_TEST_OLD against them: the same lines must come out).
void PrintHashes(viewer::CbzBook& book) {
  Values sets[4];
  sets[1].trim = 1;
  sets[1].dither = 1;
  sets[2].resize = 2;
  sets[2].position = 1;
  sets[3].gray8 = true;
  sets[3].resize = 0;
  sets[3].sharpen = 1;
  for (int page = 0; page < book.PageCount(); ++page) {
    uint8_t* data = nullptr;
    size_t size = 0;
    char name[128] = "";
    if (!book.Extract(page, &data, &size, name, sizeof(name))) continue;
    for (Values v : sets) {
      for (int split = 0; split <= 2; ++split) {
        v.split = split;
        const Frames f = Fresh(data, size, Make(v));
        std::printf("%s %s: ok %d split %d %016llx %016llx\n", name, Describe(v).c_str(), f.ok ? 1 : 0,
                    f.split ? 1 : 0, static_cast<unsigned long long>(Fnv(f.first)),
                    static_cast<unsigned long long>(f.split ? Fnv(f.second) : 0));
      }
    }
    std::free(data);
  }
}

#ifndef RENDER_TEST_OLD
// 横表示 (docs/page-pipeline-ja.md): which pages go
// sideways, their size (the 1216 x 684 box, filled on one side), white
// around them (centered both ways), one screen each.
int g_landscape_pages = 0;

void CheckLandscape(const uint8_t* data, size_t size, const char* name) {
  constexpr int kNativeW = 1216;
  constexpr int kNativeH = 684;
  for (int split = 3; split <= 4; ++split) {
    for (int position = 0; position <= 2; ++position) {
      Values v;
      v.split = split;
      v.position = position; // not used sideways
      viewer::ViewStats st;
      Frames f;
      f.ok = viewer::RenderImage(data, size, Make(v), f.first.data(), &st, nullptr, f.second.data(), &f.split);
      const std::string what = std::string(name) + ": " + Describe(v);
      Check(f.ok && !f.split, what + ": one screen");
      const bool wide = st.decoded_w > st.decoded_h;
      Check(st.landscape == (split == 4 || wide), what + ": sideways when it should be");
      if (!st.landscape) continue;
      if (position == 0) ++g_landscape_pages;
      Check(st.shown_w <= kNativeW && st.shown_h <= kNativeH && (st.shown_w == kNativeW || st.shown_h == kNativeH),
            what + ": fills the sideways box");
      // Aspect kept (within a pixel of rounding).
      const long long cross = static_cast<long long>(st.shown_w) * st.decoded_h -
                              static_cast<long long>(st.shown_h) * st.decoded_w;
      Check(cross <= std::max(st.decoded_w, st.decoded_h) && -cross <= std::max(st.decoded_w, st.decoded_h),
            what + ": aspect kept");
      const int ox = (kNativeW - st.shown_w) / 2;
      const int oy = (kNativeH - st.shown_h) / 2;
      bool white = true;
      for (int y = 0; y < kNativeH && white; ++y) {
        for (int x = 0; x < kNativeW; ++x) {
          const bool inside = x >= ox && x < ox + st.shown_w && y >= oy && y < oy + st.shown_h;
          const uint8_t byte = f.first[static_cast<size_t>(y) * (kNativeW / 2) + x / 2];
          const int level = (x & 1) ? byte >> 4 : byte & 0x0F;
          if (!inside && level != 15) {
            white = false;
            break;
          }
        }
      }
      Check(white, what + ": white around the picture, centered");
      if (position > 0) {
        // 画像の位置 does not move a sideways page.
        Values center = v;
        center.position = 0;
        Check(Same(f, Fresh(data, size, Make(center))), what + ": same as centered");
      }
    }
  }
  // Value 3 leaves a portrait page portrait (as 0 shows it, give or take the
  // decode's scale: its box covers both shapes).
  Values v3;
  v3.split = 3;
  viewer::ViewStats st;
  Frames f;
  f.ok = viewer::RenderImage(data, size, Make(v3), f.first.data(), &st, nullptr, f.second.data(), &f.split);
  if (!st.landscape) {
    viewer::ViewStats st0;
    Frames f0;
    Values v0;
    f0.ok = viewer::RenderImage(data, size, Make(v0), f0.first.data(), &st0, nullptr, f0.second.data(), &f0.split);
    Check(st.shown_w == st0.shown_w && st.shown_h == st0.shown_h, std::string(name) + ": 横表示, portrait as without");
    std::printf("%s: 横表示 portrait page %s the one without (decoded %dx%d / %dx%d)\n", name,
                Same(f, f0) ? "is the same as" : "differs from", st.decoded_w, st.decoded_h, st0.decoded_w,
                st0.decoded_h);
  }
}
#endif

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: render_test BOOK.cbz\n");
    return 2;
  }
  viewer::CbzBook book;
  if (!book.Open(argv[1])) {
    std::printf("cannot open %s\n", argv[1]);
    return 2;
  }
  if (argc > 2 && std::strcmp(argv[2], "--hashes") == 0) {
    PrintHashes(book);
    return 0;
  }
  // From each start, one field changed at a time (and a few changed together).
  struct Change {
    const char* what;
    Values (*apply)(Values);
    From from;
  };
  static const Change kChanges[] = {
      {"自動レベル", [](Values v) { v.tone = v.tone == 0 ? 3 : (v.tone == 5 ? 0 : v.tone + 2 > 5 ? 1 : v.tone + 2); return v; },
       From::Any},
      {"全体の濃さ", [](Values v) { v.darken = (v.darken + 3) % 7; return v; }, From::Any},
      {"ディザ", [](Values v) { v.dither = (v.dither + 1) % 3; return v; }, From::Shaped},
      {"ディザ 2", [](Values v) { v.dither = (v.dither + 2) % 3; return v; }, From::Shaped},
      {"画像の位置", [](Values v) { v.position = (v.position + 1) % 3; return v; }, From::Shaped},
      {"シャープ", [](Values v) { v.sharpen = (v.sharpen + 1) % 3; return v; }, From::Shaped},
      {"8 階調", [](Values v) { v.gray8 = !v.gray8; return v; }, From::Shaped},
      {"余白カット", [](Values v) { v.trim = !v.trim; return v; }, From::Decoded},
      {"縮小 面積", [](Values v) { v.resize = 0; return v; }, From::Any},
      {"縮小 Lanczos", [](Values v) { v.resize = 2; return v; }, From::Any},
      {"縮小 PPA", [](Values v) { v.resize = 1; return v; }, From::Any},
      {"見開き 右から", [](Values v) { v.split = 1; return v; }, From::Any},
      {"見開き 左から", [](Values v) { v.split = 2; return v; }, From::Any},
      {"見開き なし", [](Values v) { v.split = 0; return v; }, From::Any},
      {"横表示", [](Values v) { v.split = 3; return v; }, From::Any},
      {"横表示 ディザ", [](Values v) { v.dither = (v.dither + 1) % 3; return v; }, From::Shaped},
      {"横表示 位置", [](Values v) { v.position = (v.position + 1) % 3; return v; }, From::Shaped},
      {"全て横表示", [](Values v) { v.split = 4; return v; }, From::Any},
      {"全て横表示 余白カット", [](Values v) { v.trim = !v.trim; return v; }, From::Decoded},
      {"全て横表示 濃さ", [](Values v) { v.darken = (v.darken + 2) % 7; return v; }, From::Any},
      {"横表示から右から", [](Values v) { v.split = 1; return v; }, From::Any},
      {"見開き なし 2", [](Values v) { v.split = 0; return v; }, From::Any},
      {"濃さとディザ", [](Values v) { v.darken = (v.darken + 1) % 7; v.dither = 1; return v; }, From::Any},
  };
  Values starts[8];
  starts[6].split = 3;
  starts[6].trim = 1;
  starts[7].split = 4;
  starts[7].resize = 2;
  starts[7].gray8 = true;
  starts[1].trim = 1;
  starts[2].trim = 1;
  starts[2].tone = 0;
  starts[2].darken = 4;
  starts[3].split = 1;
  starts[3].trim = 1;
  starts[4].resize = 2;
  starts[4].sharpen = 2;
  starts[4].dither = 2;
  starts[5].split = 2;
  starts[5].gray8 = true;
  starts[5].position = 2;

  int shaped = 0;
  int decoded = 0;
  int full = 0;
  int prepared = 0;
  for (int page = 0; page < book.PageCount(); ++page) {
    uint8_t* data = nullptr;
    size_t size = 0;
    char name[128] = "";
    if (!book.Extract(page, &data, &size, name, sizeof(name))) continue;
    for (int mode = 0; mode < 2; ++mode)
    for (const Values& start : starts) {
      viewer::RenderMemo memo;
      const ViewSettings s0 = Make(start);
      if (mode == 0) {
        // The first render keeps the pictures (and is the same as without).
        Frames kept;
        kept.ok = viewer::RenderImage(data, size, s0, kept.first.data(), nullptr, nullptr, kept.second.data(),
                                      &kept.split, &memo);
        Check(Same(kept, Fresh(data, size, s0)),
              std::string(name) + ": the first render with the memo, " + Describe(start));
      } else {
        // The quality panel opened: the pictures prepared without a frame
        // (PrepareMemo()); the first change is made from them.
        Check(viewer::PrepareMemo(data, size, s0, true, memo, nullptr, nullptr) && memo.shaped_valid,
              std::string(name) + ": prepared, " + Describe(start));
        ++prepared;
      }
      Values now = start;
      for (const Change& c : kChanges) {
        const Values next = c.apply(now);
        const ViewSettings s = Make(next);
        Frames from_memo;
        const viewer::MemoRender r = viewer::RenderFromMemo(memo, s, from_memo.first.data(), nullptr, nullptr,
                                                            from_memo.second.data(), &from_memo.split);
        if (r == viewer::MemoRender::Miss) {
          ++full;
          // What the worker then does: from the book, keeping again.
          from_memo.ok = viewer::RenderImage(data, size, s, from_memo.first.data(), nullptr, nullptr,
                                             from_memo.second.data(), &from_memo.split, &memo);
        } else {
          from_memo.ok = r == viewer::MemoRender::Done;
          (std::strcmp(memo.last, "shaped") == 0 ? shaped : decoded)++;
        }
        const std::string what = std::string(name) + (mode == 1 ? " (prepared)" : "") + ": " + c.what + " (" +
                                 Describe(now) + " -> " + Describe(next) +
                                 ", made " + (r == viewer::MemoRender::Miss ? "full" : memo.last) + ")";
        Check(Same(from_memo, Fresh(data, size, s)), what);
        // Where a change must not need the book again.
        if (c.from == From::Shaped) {
          Check(r == viewer::MemoRender::Done && std::strcmp(memo.last, "shaped") == 0, what + ": from the shrunk picture");
        } else if (c.from == From::Decoded) {
          Check(r == viewer::MemoRender::Done, what + ": without the book");
        }
        now = next;
      }
    }
    {
      // A preparation cut short (a change came first): nothing usable is
      // claimed, and the change is made from the book, the same.
      viewer::RenderMemo memo;
      const volatile bool cancel = true;
      const bool kept = viewer::PrepareMemo(data, size, Make(starts[0]), true, memo, nullptr, &cancel);
      Values next = starts[0];
      next.darken = 2;
      Frames f;
      const viewer::MemoRender r = viewer::RenderFromMemo(memo, Make(next), f.first.data(), nullptr, nullptr,
                                                          f.second.data(), &f.split);
      Check(!kept && r == viewer::MemoRender::Miss, std::string(name) + ": a preparation cut short is not used");
    }
#ifndef RENDER_TEST_OLD
    CheckLandscape(data, size, name);
#endif
    std::free(data);
  }
  std::printf("render_test: %d checks; prepared %d; made from the shrunk pictures %d, from the decoded %d, from the "
              "book %d\n",
              g_checks, prepared, shaped, decoded, full);
#ifndef RENDER_TEST_OLD
  std::printf("render_test: %d pages sideways (centered)\n", g_landscape_pages);
#endif
  std::printf(g_failures ? "FAILED: %d\n" : "ALL OK\n", g_failures);
  return g_failures ? 1 : 0;
}
