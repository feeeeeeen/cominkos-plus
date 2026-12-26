// jpeg_room_test.exe IMAGE...: the hardware JPEG decode's room check and the
// retry in software (docs/page-pipeline-ja.md).
//
// 1. main/viewer/jpeg_room: CheckJpegRoom() on the reported book's page
//    (1429 x 2024, 4:4:4, about 9 MB free: software) and on usual pages
//    (hardware), its boundaries, and PpaScale() against the step hw_image.cc
//    computed before it was moved there.
// 2. main/viewer/page_render with stand-ins for the hardware (below) that
//    can decode "in hardware" and then run out of memory, or report no room:
//    the frame must be the same as the software path's, byte for byte; one
//    retry only, none after a cancel; the quality panel's kept pictures.
//
// IMAGE: pictures from image/sample/free/ only (docs/development-ja.md, 3.2).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "hw_image.h"
#include "jpeg_room.h"
#include "page_render.h"
#include "page_view.h"

// ---- Stand-ins for the firmware's hardware parts ----------------------------
namespace {
enum class HwMode {
  Decline,        // as the PC has none: everything in software
  PackedNoMemory, // the 4:4:4 decode works, then the shrink and the Y run out of memory
  NoRoom,         // the room check says no (F1)
};
HwMode g_mode = HwMode::Decline;
int g_packed_calls = 0;
int g_gray_calls = 0;
viewer::hw::JpegRoomPlan g_last_plan; // a copy: the render's own goes with it
bool g_had_plan = false;
}  // namespace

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
  w = h = pic_w = pic_h = 0;
}
page_image::GrayView PackedJpeg::View() const {
  page_image::GrayView view;
  view.base = data + 2;
  view.rowBytes = static_cast<size_t>(pic_w) * 3;
  view.pixelBytes = 3;
  view.width = w;
  view.height = h;
  return view;
}
bool PpaShrink(page_image::GrayImage&, int, int) {
  return false;
}
bool PpaShrinkArea(page_image::GrayImage&, const page_image::TrimInfo&, int, int, bool* shrunk) {
  *shrunk = false;
  return true;
}
bool DecodeJpeg(const uint8_t*, size_t, page_image::GrayImage&, page_image::DecodeInfo*, const JpegRoomPlan* plan,
                bool* no_room) {
  ++g_gray_calls;
  if (no_room != nullptr) *no_room = false;
  g_had_plan = plan != nullptr;
  if (plan != nullptr) g_last_plan = *plan;
  return false;
}
bool DecodeJpegPacked(const uint8_t* data, size_t size, PackedJpeg& out, page_image::DecodeInfo* info,
                      const JpegRoomPlan* plan, bool* no_room) {
  ++g_packed_calls;
  if (no_room != nullptr) *no_room = false;
  g_had_plan = plan != nullptr;
  if (plan != nullptr) g_last_plan = *plan;
  if (g_mode == HwMode::NoRoom) {
    if (no_room != nullptr) *no_room = true;
    return false;
  }
  if (g_mode != HwMode::PackedNoMemory) return false;
  // A packed output of the picture at full size: Y in the third byte.
  page_image::GrayImage gray;
  page_image::DecodeInfo full;
  if (!page_image::decode(data, size, 1 << 14, 1 << 14, gray, &full, nullptr)) return false;
  out.Release();
  out.w = gray.width();
  out.h = gray.height();
  out.pic_w = (out.w + 7) / 8 * 8;
  out.pic_h = (out.h + 7) / 8 * 8;
  out.data = static_cast<uint8_t*>(std::calloc(static_cast<size_t>(out.pic_w) * out.pic_h * 3, 1));
  for (int y = 0; y < out.h; ++y) {
    for (int x = 0; x < out.w; ++x) out.data[(static_cast<size_t>(y) * out.pic_w + x) * 3 + 2] = gray.row(y)[x];
  }
  if (info != nullptr) {
    *info = page_image::DecodeInfo{};
    info->format = page_image::Format::Jpeg;
    info->sourceWidth = out.w;
    info->sourceHeight = out.h;
  }
  g_hw_jpeg_times = HwJpegTimes{};
  g_hw_jpeg_times.sampling = "444";
  return true;
}
bool PpaShrinkPacked(const PackedJpeg&, const page_image::TrimInfo&, int, int, page_image::GrayImage&,
                     bool* shrunk) {
  *shrunk = false;
  return false; // "no PSRAM for the PPA output"
}
bool PackedToGray(const PackedJpeg&, page_image::GrayImage&) {
  return false; // "no memory for the page"
}
}  // namespace hw
}  // namespace viewer

namespace {

using viewer::hw::CheckJpegRoom;
using viewer::hw::JpegRoom;
using viewer::hw::JpegRoomPlan;
using viewer::hw::JpegSampling;

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    std::printf("FAIL %s\n", what.c_str());
    ++g_failures;
  }
}

constexpr size_t kKb = 1024;
constexpr size_t kMb = 1024 * 1024;

// The PPA step as hw_image.cc computed it before PpaScale().
bool OldPpaStep(int w, int h, int box_w, int box_h, int* k_out, int* ow, int* oh) {
  int dst_w = 0;
  int dst_h = 0;
  page_image::fitSize(w, h, box_w, box_h, &dst_w, &dst_h, false);
  if (dst_w >= w) return false;
  int k = (dst_w * 16 + w - 1) / w;
  while (k < 16 && (k * w / 16 < dst_w || k * h / 16 < dst_h)) ++k;
  if (k >= 16) return false;
  *k_out = k;
  *ow = k * w / 16;
  *oh = k * h / 16;
  return true;
}

void CheckRoom() {
  // The reported book (backup/log_home_turn_20261130.txt, 65 s): 13,933 KB
  // free before the book, 9 frames 3,655 KB, the JPEG 1,158 KB.
  const size_t free_reported = (13933 - 3655 - 1158) * kKb;
  JpegRoomPlan plan;
  plan.ppa = true;
  const JpegRoom big = CheckJpegRoom(1429, 2024, JpegSampling::Yuv444, true, 0, plan, free_reported, free_reported);
  Check(big.output == 1432u * 2024 * 3, "1429x2024 4:4:4: the output 1432 x 2024 x 3");
  Check(!big.fits, "1429x2024 4:4:4 packed, 9 MB free: software");
  std::printf("1429x2024 444: output %zu KB, need %zu KB, free %zu KB\n", big.output / kKb, big.need / kKb,
              free_reported / kKb);
  // With the bitstream's copy it needs more still.
  const JpegRoom big_copy =
      CheckJpegRoom(1429, 2024, JpegSampling::Yuv444, true, 1158 * kKb, plan, free_reported, free_reported);
  Check(!big_copy.fits && big_copy.need >= big.need, "with the copy: needs more");
  // The gray way of the same picture after the packed one said no: no room either.
  Check(!CheckJpegRoom(1429, 2024, JpegSampling::Yuv444, false, 0, plan, free_reported, free_reported).fits,
        "1429x2024 4:4:4 the gray way: software too");
  // The same size in 4:2:0 fits (1.5 bytes a pixel; Y 2.9 MB).
  Check(CheckJpegRoom(1429, 2024, JpegSampling::Yuv420, false, 0, plan, free_reported, free_reported).fits,
        "1429x2024 4:2:0: hardware");
  // Usual pages stay in hardware.
  const size_t free_usual = (13933 - 3655 - 500) * kKb;
  Check(CheckJpegRoom(1280, 1800, JpegSampling::Yuv444, true, 0, plan, free_usual, free_usual).fits,
        "1280x1800 4:4:4, 9.5 MB free: hardware");
  Check(CheckJpegRoom(1000, 1400, JpegSampling::Yuv444, true, 0, plan, free_reported, free_reported).fits,
        "1000x1400 4:4:4: hardware");
  Check(CheckJpegRoom(1000, 1400, JpegSampling::Yuv420, false, 400 * kKb, plan, free_reported, free_reported).fits,
        "1000x1400 4:2:0 with the copy: hardware");
  Check(CheckJpegRoom(1200, 1700, JpegSampling::Gray, false, 0, plan, free_reported, free_reported).fits,
        "1200x1700 gray: hardware");

  // The boundary: need + margin is enough, a byte less is not.
  for (const JpegSampling s : {JpegSampling::Gray, JpegSampling::Yuv444, JpegSampling::Yuv422, JpegSampling::Yuv420}) {
    for (const bool packed : {false, true}) {
      if (packed && s != JpegSampling::Yuv444) continue;
      for (const bool ppa : {false, true}) {
        for (const uint8_t split : {0, 1, 3, 4}) {
          JpegRoomPlan p;
          p.ppa = ppa;
          p.split = split;
          p.split_box = split == 1;
          for (const int w : {700, 1429, 2400}) {
            const int h = w == 2400 ? 1700 : 2024;
            const JpegRoom r = CheckJpegRoom(w, h, s, packed, 300 * kKb, p, 64 * kMb, 64 * kMb);
            char what[160];
            std::snprintf(what, sizeof(what), "%dx%d %s packed %d ppa %d split %d", w, h,
                          viewer::hw::SamplingName(s), packed ? 1 : 0, ppa ? 1 : 0, split);
            Check(r.fits && r.need >= r.output + 300 * kKb,
                  std::string(what) + ": counts the output, the copy and what follows");
            const size_t at = r.need + r.margin;
            Check(CheckJpegRoom(w, h, s, packed, 300 * kKb, p, at, at).fits, std::string(what) + ": fits at need + margin");
            Check(!CheckJpegRoom(w, h, s, packed, 300 * kKb, p, at - 1, at).fits,
                  std::string(what) + ": not a byte under");
            // The output in one block.
            Check(!CheckJpegRoom(w, h, s, packed, 300 * kKb, p, 64 * kMb, r.output).fits,
                  std::string(what) + ": the largest block must hold the output");
          }
        }
      }
    }
  }
  // A split (wide, 見開き分割) needs the whole Y beside the packed output;
  // 全て横表示 shrinks to the wider box: more than the portrait one.
  JpegRoomPlan split_plan = plan;
  split_plan.split = 1;
  split_plan.split_box = true;
  Check(CheckJpegRoom(2400, 1700, JpegSampling::Yuv444, true, 0, split_plan, 64 * kMb, 64 * kMb).need ==
            viewer::hw::JpegOutputBytes(2400, 1700, JpegSampling::Yuv444) + 2400u * 1700,
        "split 4:4:4: output + Y");
  JpegRoomPlan sideways = plan;
  sideways.split = 4;
  Check(CheckJpegRoom(2400, 1700, JpegSampling::Yuv444, true, 0, sideways, 64 * kMb, 64 * kMb).need >
            CheckJpegRoom(2400, 1700, JpegSampling::Yuv444, true, 0, plan, 64 * kMb, 64 * kMb).need,
        "全て横表示: a wide picture shrinks to the wider box");
  Check(!CheckJpegRoom(0, 100, JpegSampling::Gray, false, 0, plan, 64 * kMb, 64 * kMb).fits, "an empty picture");

  // The blocks taken while the output is held (hw_image.cc ProbeRoom()).
  {
    JpegRoomPlan with_ppa;
    with_ppa.ppa = true;
    // 1350x1920 to 684x1216: k = 9 of 16, 759x1080; the DMA buffer in 256s.
    const JpegRoom packed = CheckJpegRoom(1350, 1920, JpegSampling::Yuv444, true, 0, with_ppa, 64 * kMb, 64 * kMb);
    Check(packed.after[0] == (759u * 1080u + 255u) / 256u * 256u && packed.after[1] == 759u * 1080u,
          "packed with the PPA: its buffer, then the image");
    const JpegRoom gray = CheckJpegRoom(1350, 1920, JpegSampling::Yuv420, false, 0, with_ppa, 64 * kMb, 64 * kMb);
    Check(gray.after[0] == 1350u * 1920u && gray.after[1] == 0, "the gray way: the Y");
    JpegRoomPlan no_ppa;
    const JpegRoom packed_y = CheckJpegRoom(1350, 1920, JpegSampling::Yuv444, true, 0, no_ppa, 64 * kMb, 64 * kMb);
    Check(packed_y.after[0] == 1350u * 1920u && packed_y.after[1] == 0, "packed without the PPA: the Y");
    Check(packed.need >= packed.output + packed.after[0] + packed.after[1], "need covers the blocks");
  }

  // PpaScale() is the step hw_image.cc used (the same PPA output).
  int differ = 0;
  int shrinks = 0;
  for (int w = 64; w <= 4000; w += 37) {
    for (int h = 64; h <= 4000; h += 41) {
      for (const int box : {0, 1}) {
        const int bw = box ? 1216 : 684;
        const int bh = box ? 684 : 1216;
        int k = 0, ow = 0, oh = 0;
        const bool old = OldPpaStep(w, h, bw, bh, &k, &ow, &oh);
        viewer::hw::PpaStep step;
        const bool now = viewer::hw::PpaScale(w, h, bw, bh, &step);
        if (old != now || (old && (k != step.k || ow != step.out_w || oh != step.out_h))) ++differ;
        if (now) ++shrinks;
      }
    }
  }
  Check(differ == 0 && shrinks > 1000, "PpaScale() as before (" + std::to_string(shrinks) + " shrinks)");
}

constexpr size_t kFrameBytes = 1216 / 2 * 684;

struct Frames {
  std::vector<uint8_t> first = std::vector<uint8_t>(kFrameBytes);
  std::vector<uint8_t> second = std::vector<uint8_t>(kFrameBytes);
  bool ok = false;
  bool split = false;
  viewer::ViewStats st;
};

viewer::ViewSettings Settings(uint8_t split, bool trim) {
  viewer::ViewSettings s;
  s.tone.autoTone = 2;
  s.ppa = true;
  s.resample = page_image::Resample::AreaParallel;
  s.hw_jpeg = true;
  s.trim = trim;
  s.split = split;
  return s;
}

Frames Render(const std::vector<uint8_t>& data, const viewer::ViewSettings& s, HwMode mode,
              const volatile bool* cancel = nullptr, viewer::RenderMemo* memo = nullptr) {
  g_mode = mode;
  g_packed_calls = g_gray_calls = 0;
  Frames f;
  f.ok = viewer::RenderImage(data.data(), data.size(), s, f.first.data(), &f.st, cancel, f.second.data(), &f.split,
                             memo);
  return f;
}

bool Same(const Frames& a, const Frames& b) {
  return a.ok && b.ok && a.split == b.split && a.first == b.first && (!a.split || a.second == b.second);
}

void CheckRetry(const std::vector<uint8_t>& data, const std::string& name) {
  for (const uint8_t split : {0, 1, 3, 4}) {
    for (const bool trim : {false, true}) {
      const viewer::ViewSettings s = Settings(split, trim);
      const std::string what = name + " split " + std::to_string(split) + " trim " + std::to_string(trim ? 1 : 0);
      const Frames sw = Render(data, s, HwMode::Decline);
      Check(sw.ok && sw.st.hw_fallback[0] == '\0', what + ": the software path");
      Check(g_had_plan && g_last_plan.ppa && g_last_plan.split == split &&
                g_last_plan.split_box == (split == 1),
            what + ": the plan given to the decoder");

      // F2: decoded "in hardware", then out of memory: made again in software.
      const Frames retried = Render(data, s, HwMode::PackedNoMemory);
      Check(Same(retried, sw), what + ": retried in software, the same frame");
      Check(std::strcmp(retried.st.hw_fallback, "retry") == 0 && !retried.st.hw_decoded,
            what + ": marked as retried");
      Check(std::strcmp(viewer::JpegPathName(retried.st), "sw (retry)") == 0, what + ": the log's name");
      Check(g_packed_calls == 1 && g_gray_calls == 0, what + ": the hardware tried once only");

      // F1: no room: straight to software, the gray hardware way not tried.
      const Frames no_room = Render(data, s, HwMode::NoRoom);
      Check(Same(no_room, sw), what + ": no room, the same frame");
      Check(std::strcmp(no_room.st.hw_fallback, "room") == 0 &&
                std::strcmp(viewer::JpegPathName(no_room.st), "sw (no room)") == 0,
            what + ": marked as no room");
      Check(g_packed_calls == 1 && g_gray_calls == 0, what + ": no gray hardware decode after no room");

      // Cancelled: no retry.
      const volatile bool cancel = true;
      const Frames cancelled = Render(data, s, HwMode::PackedNoMemory, &cancel);
      Check(!cancelled.ok && g_packed_calls == 1 && cancelled.st.hw_fallback[0] == '\0',
            what + ": cancelled, not retried");

      // The quality panel: a render that keeps its pictures, and the
      // preparation (PrepareMemo()), both after a retry; a change made from
      // them is the frame made from the start.
      viewer::RenderMemo memo;
      const Frames kept = Render(data, s, HwMode::PackedNoMemory, nullptr, &memo);
      Check(Same(kept, sw) && memo.shaped_valid, what + ": kept pictures after a retry");
      viewer::ViewSettings darker = s;
      darker.tone.darken = 3;
      Frames from_memo;
      const viewer::MemoRender r = viewer::RenderFromMemo(memo, darker, from_memo.first.data(), nullptr, nullptr,
                                                          from_memo.second.data(), &from_memo.split);
      from_memo.ok = r == viewer::MemoRender::Done;
      Check(Same(from_memo, Render(data, darker, HwMode::Decline)), what + ": a change from the kept pictures");
      viewer::RenderMemo prepared;
      g_mode = HwMode::PackedNoMemory;
      Check(viewer::PrepareMemo(data.data(), data.size(), s, true, prepared, nullptr, nullptr) &&
                prepared.shaped_valid,
            what + ": prepared after a retry");
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  CheckRoom();
  for (int i = 1; i < argc; ++i) {
    FILE* f = std::fopen(argv[i], "rb");
    if (f == nullptr) {
      std::printf("cannot open %s\n", argv[i]);
      return 2;
    }
    std::vector<uint8_t> data;
    unsigned char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) data.insert(data.end(), buf, buf + n);
    std::fclose(f);
    CheckRetry(data, argv[i]);
  }
  std::printf("jpeg_room_test: %d checks, %d images\n", g_checks, argc - 1);
  std::printf(g_failures ? "FAILED: %d\n" : "ALL OK\n", g_failures);
  return g_failures ? 1 : 0;
}
