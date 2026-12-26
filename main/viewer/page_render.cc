/**
 * @file page_render.cc
 * @brief Page image -> 4 bpp frame (RenderImage()), and the pictures kept
 *        while the image quality panel is open (page_render.h).
 *
 * No panel or EPDiy calls: the host tests build it (test/host/render_test).
 */

#include "page_render.h"

#include "epd_logical.h"
#include "fb_blit.h"
#include "hw_image.h"

#include <algorithm>
#include <cstring>

#include <esp_log.h>
#include <esp_timer.h>
#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#endif

namespace viewer {

namespace {

constexpr const char* TAG = "page_view";
constexpr int kLevels = 16;
// The native landscape frame: 1216 x 684 (epd_width() x epd_height()).
constexpr int kNativeW = EPD_LOGICAL_H;
constexpr int kNativeH = EPD_LOGICAL_W;

int ElapsedMs(int64_t since_us) {
    return static_cast<int>((esp_timer_get_time() - since_us) / 1000);
}

bool Cancelled(const volatile bool* cancel) {
    return cancel != nullptr && *cancel;
}

// A step of a page that ran out of memory: the picture and PSRAM.
void LogNoMemory(const char* what, int w, int h) {
#ifdef ESP_PLATFORM
    ESP_LOGE(TAG, "%s (%dx%d; PSRAM free %u KB, largest %u KB)", what, w, h,
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024));
#else
    ESP_LOGE(TAG, "%s (%dx%d)", what, w, h);
#endif
}

// The tone settings of the steps up to the layout; the page's own black and
// white are measured after the shrink, until then a usual paper white.
page_image::ToneSettings ToneFor(const ViewSettings& settings) {
    page_image::ToneSettings tone = settings.tone;
    tone.levels = settings.gray8 ? 8 : kLevels;
    tone.blackValue = 0;
    tone.whiteValue = 240;
    return tone;
}

// ---- Keeping pictures (Q1 / Q2) ---------------------------------------------

// A big PSRAM copy in 64 KB steps a panel update can hold back (the PSRAM
// gate's hooks, which page_view sets; none on the PC).
void GatedCopy(uint8_t* dst, const uint8_t* src, size_t bytes) {
    constexpr size_t kStep = 64 * 1024;
    for (size_t done = 0; done < bytes; done += kStep) {
        const size_t n = std::min(kStep, bytes - done);
        if (page_image::g_rowChunkBegin != nullptr) page_image::g_rowChunkBegin();
        std::memcpy(dst + done, src + done, n);
        if (page_image::g_rowChunkEnd != nullptr) page_image::g_rowChunkEnd();
    }
}

size_t Bytes(const page_image::GrayImage& image) {
    return static_cast<size_t>(image.width()) * image.height();
}

// Whether PSRAM keeps `keep` more bytes and still has `working` (and a
// margin) for the steps after.
bool RoomFor(size_t keep, size_t working) {
#ifdef ESP_PLATFORM
    constexpr size_t kMargin = 1u << 20;
    return heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > keep + working + kMargin &&
           heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) > std::max(keep, working);
#else
    (void)keep;
    (void)working;
    return true;
#endif
}

bool CopyImage(page_image::GrayImage& dst, const page_image::GrayImage& src) {
    if (!dst.allocate(src.width(), src.height())) return false;
    GatedCopy(dst.pixels(), src.pixels(), Bytes(src));
    return true;
}

uint64_t Fnv(uint64_t h, const void* data, size_t size) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

// What the shaped pictures depend on besides the decoded picture and the
// margins: the trim, the shrink, the split, and how it was decoded.
uint64_t ShapeKey(const ViewSettings& s, bool split_box) {
    const uint32_t fields[] = {s.trim ? 1u : 0u,
                               s.ppa ? 1u : 0u,
                               static_cast<uint32_t>(s.resample),
                               s.upscale ? 1u : 0u,
                               s.split,
                               s.hw_jpeg ? 1u : 0u,
                               split_box ? 1u : 0u};
    return Fnv(1469598103934665603ULL, fields, sizeof(fields));
}

// The decode's box (the software decoders decode at least this large): one
// screen, or two side by side for the split; for 横表示 one that covers the
// sideways box and, for value 3, the portrait one too (the image's shape is
// known only after the decode).
struct DecodeBox {
    int w, h;
};

DecodeBox DecodeBoxFor(const ViewSettings& settings, bool split_box) {
    if (settings.split == kSplitLandscapeAll) return {kNativeW, kNativeH};
    if (settings.split == kSplitLandscape) return {kNativeW, EPD_LOGICAL_H};
    return {split_box ? 2 * EPD_LOGICAL_W : EPD_LOGICAL_W, EPD_LOGICAL_H};
}

// ---- The steps ----------------------------------------------------------------

// Trim and shrink: the decoded picture (`image`, or the hardware decoder's
// packed output when `is_packed`) becomes the screen's picture in `image`.
// `area`: the margins found (trim on).
// `landscape` (横表示): fitted to the native landscape box instead of the
// portrait screen.
bool ShapePage(page_image::GrayImage& image, hw::PackedJpeg& packed, bool is_packed, const ViewSettings& settings,
               ViewStats& st, const volatile bool* cancel, page_image::TrimInfo* area_out, bool landscape) {
    int64_t t0 = 0;
    const int box_w = landscape ? kNativeW : EPD_LOGICAL_W;
    const int box_h = landscape ? kNativeH : EPD_LOGICAL_H;
    const page_image::ToneSettings tone = ToneFor(settings);

    // With the PPA shrink, the margins are only found here: the PPA reads
    // the kept area straight out of the picture, so the trimmed page is
    // not copied out first (about 2 MB PSRAM to PSRAM, 35 ms of the 60).
    page_image::TrimInfo area;
    bool area_pending = false;
    if (settings.trim) {
        SetBackgroundStage("trim");
        // The margin is what the tone curve turns white (ComInkOS order:
        // trim before resizing).
        t0 = esp_timer_get_time();
        uint8_t lut[256];
        page_image::buildToneLut(tone, lut);
#ifdef CIP_BENCH
        const bool by_ppa = settings.ppa && !hw::g_bench_trim_copy;
#else
        const bool by_ppa = settings.ppa;
#endif
        if (by_ppa || is_packed) {
            page_image::GrayView view;
            if (is_packed) {
                view = packed.View();
            } else {
                view.base = image.pixels();
                view.rowBytes = static_cast<size_t>(image.width());
                view.width = image.width();
                view.height = image.height();
            }
            if (page_image::findMargins(view, lut, &area, cancel)) {
                area_pending = area.trimmed;
            } else if (Cancelled(cancel)) {
                return false;
            }
        } else if (!page_image::trimMargins(image, lut, &area, cancel) && Cancelled(cancel)) {
            return false;
        }
        st.trim_ms = ElapsedMs(t0);
    }
    if (area_out != nullptr) *area_out = area;

    t0 = esp_timer_get_time();
    SetBackgroundStage("resize");
    if (is_packed) {
        page_image::TrimInfo block = area;
        if (!area_pending) {
            block = page_image::TrimInfo{};
            block.width = packed.w;
            block.height = packed.h;
        }
        bool shrunk = false;
        hw::PpaShrinkPacked(packed, block, box_w, box_h, image, &shrunk);
        st.ppa_used = shrunk;
        st.ppa_ms = ElapsedMs(t0);
        if (shrunk) {
            area_pending = false;
        } else {
            // No shrink needed, or the PPA failed: the Y as an image, as
            // DecodeJpeg() gives it; the area is cut out below.
            const int64_t t_y = esp_timer_get_time();
            if (!hw::PackedToGray(packed, image)) {
                LogNoMemory("no memory for the page", packed.w, packed.h);
                return false;
            }
            st.hw_y_ms = ElapsedMs(t_y);
        }
        packed.Release();
        if (Cancelled(cancel)) return false;
    } else if (settings.ppa) {
        // Most of the shrink on the PPA; fitToBox() below does the rest.
        if (area_pending) {
            bool shrunk = false;
            hw::PpaShrinkArea(image, area, box_w, box_h, &shrunk);
            st.ppa_used = shrunk;
            area_pending = !shrunk; // not shrunk (no need, or the PPA failed): cut it out below
        } else {
            const int before_w = image.width();
            st.ppa_used = hw::PpaShrink(image, box_w, box_h) && image.width() != before_w;
        }
        st.ppa_ms = ElapsedMs(t0);
        if (Cancelled(cancel)) return false;
    }
    if (area_pending && !page_image::crop(image, area.x, area.y, area.width, area.height)) {
        ESP_LOGE(TAG, "no memory to trim the page: shown with its margins");
    }
    if (!page_image::fitToBox(image, box_w, box_h, settings.upscale, settings.resample, cancel)) {
        if (!Cancelled(cancel)) LogNoMemory("resize failed (memory)", image.width(), image.height());
        return false;
    }
    st.resize_ms = ElapsedMs(t0);
    st.shown_w = image.width();
    st.shown_h = image.height();
    st.landscape = landscape;
    return true;
}

// Levels, sharpen, quantize and layout: the shaped picture into `frame`
// (sideways when it was shaped so, `st.landscape`).
bool FinishShaped(page_image::GrayImage& image, const ViewSettings& settings, uint8_t* frame, ViewStats& st,
                  const volatile bool* cancel) {
    // 横表示: not turned, centered both ways (画像の位置 is for portrait pages).
    auto compose = [&](const uint8_t* value_levels, const uint8_t* codes) {
        if (st.landscape) {
            ComposeLandscape(image, value_levels, frame, kNativeW, kNativeH, codes);
        } else {
            ComposePage(image, value_levels, frame, kNativeW, kNativeH, codes, settings.position);
        }
    };
    int64_t t0 = 0;
    page_image::ToneSettings tone = ToneFor(settings);
    if (tone.autoTone != 0) {
        const int64_t t_levels = esp_timer_get_time();
        page_image::measureLevels(image, &tone.blackValue, &tone.whiteValue);
        st.levels_ms = ElapsedMs(t_levels);
        st.black = tone.blackValue;
        st.white = tone.whiteValue;
    }

    if (settings.sharpen != page_image::Sharpen::None) {
        SetBackgroundStage("sharpen");
        t0 = esp_timer_get_time();
        if (!page_image::sharpen(image, settings.sharpen, cancel) && Cancelled(cancel)) return false;
        st.sharpen_ms = ElapsedMs(t0);
    }

    SetBackgroundStage("quantize/layout");
    const uint8_t* codes = settings.gray8 ? kGray8Codes : nullptr;
    if (tone.dither == page_image::ToneSettings::Dither::None) {
        // Quantize, white and layout in one pass over the page (fb_blit.cc):
        // the same frame as quantize() + memset + BlitLevels().
        t0 = esp_timer_get_time();
        uint8_t levels[256];
        page_image::buildLevelLut(tone, levels);
        compose(levels, codes);
        st.blit_ms = ElapsedMs(t0);
    } else {
        t0 = esp_timer_get_time();
        if (!page_image::quantize(image, tone, cancel)) return false;
        st.quantize_ms = ElapsedMs(t0);
        t0 = esp_timer_get_time();
        compose(nullptr, codes);
        st.blit_ms = ElapsedMs(t0);
    }
    return !Cancelled(cancel);
}

// One screen: shape, keep the shaped picture (memo), finish.
bool MakeScreen(page_image::GrayImage& image, hw::PackedJpeg& packed, bool is_packed, const ViewSettings& settings,
                uint8_t* frame, ViewStats& st, const volatile bool* cancel, RenderMemo* memo, int screen,
                bool* kept, bool finish, bool landscape = false) {
    page_image::TrimInfo area;
    if (!ShapePage(image, packed, is_packed, settings, st, cancel, &area, landscape)) return false;
    if (memo != nullptr) {
        RenderMemo::Shaped& s = memo->shaped[screen];
        // Before the steps that change it in place (sharpen, quantize).
        *kept = *kept && RoomFor(Bytes(image), 0) && CopyImage(s.image, image);
        s.area = area;
        s.stats = st;
    }
    if (!finish) return !Cancelled(cancel); // only keeping (PrepareMemo())
    return FinishShaped(image, settings, frame, st, cancel);
}

// The split's two screens of a picture `w` wide: which part comes first.
struct SplitParts {
    int first_x, first_w, second_x, second_w;
};

SplitParts PartsOf(int w, const ViewSettings& settings) {
    const int left_w = w / 2;
    const bool right_first = settings.split == 1;
    return {right_first ? left_w : 0, right_first ? w - left_w : left_w, right_first ? 0 : left_w,
            right_first ? left_w : w - left_w};
}

// From the decoded picture to the frame(s): the split, then each screen
// (MakeScreen()). `st` holds the decode's part. Shaped pictures go to `memo`.
bool RenderDecoded(page_image::GrayImage& image, hw::PackedJpeg& packed, bool is_packed,
                   const ViewSettings& settings, uint8_t* frame, ViewStats& st, const volatile bool* cancel,
                   uint8_t* second, bool* split, RenderMemo* memo, bool split_box, bool finish) {
    bool kept = memo != nullptr;
    if (memo != nullptr) memo->shaped_valid = false;
    auto keep = [&](int screens) {
        if (memo == nullptr || !kept) return;
        memo->screens = screens;
        memo->shape_key = ShapeKey(settings, split_box);
        page_image::buildToneLut(ToneFor(settings), memo->trim_lut);
        memo->shaped_valid = true;
    };

    if (!split_box || !IsSpread(st.decoded_w, st.decoded_h)) {
        // 横表示: one screen, sideways (by the decoded size, as the split).
        const bool landscape = ShowsLandscape(settings.split, st.decoded_w, st.decoded_h);
        if (!MakeScreen(image, packed, is_packed, settings, frame, st, cancel, memo, 0, &kept, finish, landscape)) {
            return false;
        }
        keep(1);
        return true;
    }

    // A wide image, split: each half made as a page of its own (its own
    // margins, levels), the first one into `frame`, the other into `second`.
    if (is_packed) {
        // The PPA's read of the packed output covers one area; the halves go
        // the gray way.
        const bool converted = hw::PackedToGray(packed, image);
        const int packed_w = packed.w;
        const int packed_h = packed.h;
        packed.Release();
        is_packed = false;
        if (!converted) {
            LogNoMemory("no memory for the page", packed_w, packed_h);
            return false;
        }
    }
    const int h = image.height();
    const SplitParts parts = PartsOf(image.width(), settings);
    ViewStats second_st = st;
    {
        page_image::GrayImage half;
        if (!half.allocate(parts.first_w, h)) {
            LogNoMemory("no memory for the half page", parts.first_w, h);
            return false;
        }
        for (int y = 0; y < h; ++y) std::memcpy(half.row(y), image.row(y) + parts.first_x, parts.first_w);
        if (!MakeScreen(half, packed, false, settings, frame, st, cancel, memo, 0, &kept, finish)) return false;
    } // its buffers freed before the second half
    if (!page_image::crop(image, parts.second_x, 0, parts.second_w, h)) {
        LogNoMemory("no memory for the half page", parts.second_w, h);
        return false;
    }
    if (!MakeScreen(image, packed, false, settings, second, second_st, cancel, memo, 1, &kept, finish)) return false;
    // The log's times: both halves.
    st.trim_ms += second_st.trim_ms;
    st.resize_ms += second_st.resize_ms;
    st.ppa_ms += second_st.ppa_ms;
    st.sharpen_ms += second_st.sharpen_ms;
    st.levels_ms += second_st.levels_ms;
    st.quantize_ms += second_st.quantize_ms;
    st.blit_ms += second_st.blit_ms;
    if (split != nullptr) *split = true;
    keep(2);
    return true;
}

// Whether the margins under `lut` come out as the kept screens' margins
// (found on the kept decoded picture, as the first render found them).
bool MarginsSame(const RenderMemo& memo, const ViewSettings& settings, const uint8_t lut[256],
                 const volatile bool* cancel) {
    const page_image::GrayImage& d = memo.decoded;
    int xs[2] = {0, 0};
    int ws[2] = {d.width(), 0};
    if (memo.screens == 2) {
        const SplitParts parts = PartsOf(d.width(), settings);
        xs[0] = parts.first_x;
        ws[0] = parts.first_w;
        xs[1] = parts.second_x;
        ws[1] = parts.second_w;
    }
    for (int i = 0; i < memo.screens; ++i) {
        page_image::GrayView view;
        view.base = d.pixels() + xs[i];
        view.rowBytes = static_cast<size_t>(d.width());
        view.width = ws[i];
        view.height = d.height();
        page_image::TrimInfo area;
        if (!page_image::findMargins(view, lut, &area, cancel)) return false;
        const page_image::TrimInfo& kept = memo.shaped[i].area;
        if (area.trimmed != kept.trimmed) return false;
        if (area.trimmed && (area.x != kept.x || area.y != kept.y || area.width != kept.width ||
                             area.height != kept.height)) {
            return false;
        }
    }
    return true;
}

} // namespace

void RenderMemo::Clear() {
    decoded_valid = false;
    decoded_packed = false;
    decoded.release();
    decode_stats = ViewStats{};
    shaped_valid = false;
    screens = 0;
    for (Shaped& s : shaped) {
        s.image.release();
        s.area = page_image::TrimInfo{};
        s.stats = ViewStats{};
    }
    last = "full";
}

namespace {

// One try of RenderCore(). `allow_hw` false keeps off the hardware decoder
// (the retry). `retry` receives whether a failure came after a hardware
// decode and not from `cancel`: past the decode, every failure is memory.
bool RenderAttempt(const uint8_t* data, size_t size, const ViewSettings& settings, ViewStats& st,
                   const volatile bool* cancel, uint8_t* frame, uint8_t* second, bool* split, RenderMemo* memo,
                   bool split_box, bool finish, bool allow_hw, bool* retry) {
    st = ViewStats{};
    *retry = false;

    if (split != nullptr) *split = false;
    if (memo != nullptr) {
        memo->Clear(); // this render replaces what was kept
        memo->last = "full";
    }

    page_image::GrayImage image;
    int64_t t0 = esp_timer_get_time();
    SetBackgroundStage("decode");
    // Hardware JPEG decoder for baseline JPEG when chosen; anything it
    // cannot do (other formats, failures) goes to the software decoders.
    // A 4:4:4 one stays in the decoder's packed form when the PPA shrinks:
    // the PPA reads the Y from there (hw_image.h).
    // Before decoding, whether it fits in PSRAM with the steps after it
    // (jpeg_room.h, F1); when not, the software decoders.
    hw::PackedJpeg packed;
    hw::JpegRoomPlan plan;
    plan.ppa = settings.ppa;
    plan.split = settings.split;
    plan.split_box = split_box;
    const bool use_hw = allow_hw && settings.hw_jpeg;
    bool no_room = false;
    const bool is_packed =
        use_hw && settings.ppa && hw::DecodeJpegPacked(data, size, packed, &st.decode, &plan, &no_room);
    st.hw_decoded =
        is_packed || (use_hw && !no_room && hw::DecodeJpeg(data, size, image, &st.decode, &plan, &no_room));
    if (no_room) st.hw_fallback = "room";
    if (st.hw_decoded) {
        st.hw_decode_ms = hw::g_hw_jpeg_times.decode_ms;
        st.hw_y_ms = hw::g_hw_jpeg_times.y_ms;
        st.hw_sampling = hw::g_hw_jpeg_times.sampling;
    }
    if (Cancelled(cancel)) return false;
    const DecodeBox box = DecodeBoxFor(settings, split_box);
    if (!st.hw_decoded &&
        !page_image::decode(data, size, box.w, box.h, image, &st.decode, cancel)) {
        if (!Cancelled(cancel)) {
            ESP_LOGE(TAG, "decode failed: %s (%d)", st.decode.error ? st.decode.error : "?",
                     st.decode.errorCode);
        }
        return false;
    }
    st.decode_ms = ElapsedMs(t0);
    st.decoded_w = is_packed ? packed.w : image.width();
    st.decoded_h = is_packed ? packed.h : image.height();

    if (memo != nullptr) {
        // Q2: the decoded picture, when it fits. A packed one's Y only to
        // check the margins later (with the trim on).
        const size_t bytes = static_cast<size_t>(st.decoded_w) * st.decoded_h;
        if (bytes <= RenderMemo::kMaxDecodedBytes && RoomFor(bytes, bytes)) {
            if (!is_packed) {
                memo->decoded_valid = CopyImage(memo->decoded, image);
            } else if (settings.trim) {
                memo->decoded_valid = hw::PackedToGray(packed, memo->decoded);
            }
        }
        if (memo->decoded_valid) {
            memo->decoded_packed = is_packed;
            memo->hw_jpeg = settings.hw_jpeg;
            memo->ppa = settings.ppa;
            memo->split_box = split_box;
            memo->decode_box_w = box.w;
            memo->decode_box_h = box.h;
            memo->decode_stats = st;
        } else {
            memo->decoded.release();
        }
    }
    if (RenderDecoded(image, packed, is_packed, settings, frame, st, cancel, second, split, memo, split_box,
                      finish)) {
        return true;
    }
    *retry = st.hw_decoded && !Cancelled(cancel);
    return false;
}

// RenderImage() and PrepareMemo(): decode, then RenderDecoded(); `finish`
// false stops each screen at its shaped picture (kept in `memo`).
// F2 (docs/page-pipeline-ja.md): a page the hardware decoded that
// then ran out of memory (another task took PSRAM after the check, or the
// heap was cut up) is made once more with the software decoders, after the
// first try's pictures are freed (they are RenderAttempt()'s own).
bool RenderCore(const uint8_t* data, size_t size, const ViewSettings& settings, uint8_t* frame, ViewStats* stats,
                const volatile bool* cancel, uint8_t* second, bool* split, RenderMemo* memo, bool split_box,
                bool finish) {
    ViewStats local;
    ViewStats& st = stats ? *stats : local;
    bool retry = false;
    if (RenderAttempt(data, size, settings, st, cancel, frame, second, split, memo, split_box, finish, true, &retry)) {
        return true;
    }
    if (!retry) return false;
    const int w = st.decode.sourceWidth;
    const int h = st.decode.sourceHeight;
    const char* sampling = st.hw_sampling;
    if (memo != nullptr) memo->Clear(); // what the first try kept
#ifdef ESP_PLATFORM
    ESP_LOGW(TAG,
             "%dx%d %s: out of memory after the hardware decode, made again in software (PSRAM free %u KB, "
             "largest %u KB)",
             w, h, sampling, static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024));
#else
    ESP_LOGW(TAG, "%dx%d %s: out of memory after the hardware decode, made again in software", w, h, sampling);
#endif
    const bool ok =
        RenderAttempt(data, size, settings, st, cancel, frame, second, split, memo, split_box, finish, false, &retry);
    st.hw_fallback = "retry";
    return ok;
}

} // namespace

bool RenderImage(const uint8_t* data, size_t size, const ViewSettings& settings, uint8_t* frame,
                 ViewStats* stats, const volatile bool* cancel, uint8_t* second, bool* split, RenderMemo* memo) {
    // 見開きの分割: decoded for two screens side by side (a picture that is
    // not wide is shrunk to one screen all the same).
    const bool split_box = SplitsSpreads(settings.split) && second != nullptr;
    return RenderCore(data, size, settings, frame, stats, cancel, second, split, memo, split_box, true);
}

bool PrepareMemo(const uint8_t* data, size_t size, const ViewSettings& settings, bool two_screens, RenderMemo& memo,
                 ViewStats* stats, const volatile bool* cancel) {
    const bool split_box = SplitsSpreads(settings.split) && two_screens;
    const bool ok = RenderCore(data, size, settings, nullptr, stats, cancel, nullptr, nullptr, &memo, split_box, false);
    memo.last = "prepared";
    return ok && (memo.shaped_valid || memo.decoded_valid);
}

MemoRender RenderFromMemo(RenderMemo& memo, const ViewSettings& settings, uint8_t* frame, ViewStats* stats,
                          const volatile bool* cancel, uint8_t* second, bool* split) {
    ViewStats local;
    ViewStats& st = stats ? *stats : local;
    if (split != nullptr) *split = false;
    const bool split_box = SplitsSpreads(settings.split) && second != nullptr;
    const bool decode_match = memo.decoded_valid && memo.hw_jpeg == settings.hw_jpeg &&
                              memo.ppa == settings.ppa && memo.split_box == split_box &&
                              memo.decode_box_w == DecodeBoxFor(settings, split_box).w &&
                              memo.decode_box_h == DecodeBoxFor(settings, split_box).h;

    // Q1: the shaped pictures, when the trim, the shrink and the split are
    // the same and so are the margins (the trim's tone curve, or the margins
    // found again on the decoded picture).
    if (memo.shaped_valid && memo.shape_key == ShapeKey(settings, split_box)) {
        bool same = true;
        if (settings.trim) {
            uint8_t lut[256];
            page_image::buildToneLut(ToneFor(settings), lut);
            if (std::memcmp(lut, memo.trim_lut, sizeof(lut)) != 0) {
                same = decode_match && MarginsSame(memo, settings, lut, cancel);
                if (same) std::memcpy(memo.trim_lut, lut, sizeof(lut));
            }
        }
        if (Cancelled(cancel)) return MemoRender::Failed;
        if (same) {
            for (int i = 0; i < memo.screens; ++i) {
                const RenderMemo::Shaped& s = memo.shaped[i];
                ViewStats screen_st = s.stats;
                // Only what is done now is timed.
                screen_st.decode_ms = screen_st.trim_ms = screen_st.resize_ms = screen_st.ppa_ms = 0;
                screen_st.hw_decode_ms = screen_st.hw_y_ms = 0;
                page_image::GrayImage work;
                if (!RoomFor(0, Bytes(s.image)) || !CopyImage(work, s.image)) return MemoRender::Miss;
                if (!FinishShaped(work, settings, i == 0 ? frame : second, screen_st, cancel)) {
                    return MemoRender::Failed;
                }
                if (i == 0) {
                    st = screen_st;
                } else {
                    st.levels_ms += screen_st.levels_ms;
                    st.sharpen_ms += screen_st.sharpen_ms;
                    st.quantize_ms += screen_st.quantize_ms;
                    st.blit_ms += screen_st.blit_ms;
                }
            }
            if (split != nullptr) *split = memo.screens == 2;
            memo.last = "shaped";
            return MemoRender::Done;
        }
    }

    // Q2: the decoded picture, when it was decoded as these settings decode
    // and not left packed (that one is shaped from the packed output).
    if (decode_match && !memo.decoded_packed) {
        page_image::GrayImage work;
        if (!RoomFor(0, Bytes(memo.decoded)) || !CopyImage(work, memo.decoded)) return MemoRender::Miss;
        st = memo.decode_stats;
        st.decode_ms = st.hw_decode_ms = st.hw_y_ms = 0; // not decoded now
        hw::PackedJpeg packed;
        if (!RenderDecoded(work, packed, false, settings, frame, st, cancel, second, split, &memo, split_box, true)) {
            return MemoRender::Failed;
        }
        memo.last = "decoded";
        return MemoRender::Done;
    }
    return MemoRender::Miss;
}

} // namespace viewer
