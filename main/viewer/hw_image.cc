/**
 * @file hw_image.cc
 * @brief PPA shrink and hardware JPEG decode.
 */

#include "hw_image.h"

#include "jpeg_room.h"
#include "psram_gate.h"

#include <cstring>
#include <mutex>

#include <driver/jpeg_decode.h>
#include <driver/ppa.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_private/esp_cache_private.h>
#include <esp_timer.h>
#include <esp_memory_utils.h>

namespace viewer {
namespace hw {

namespace {

constexpr const char* TAG = "hw_image";
// Output buffers of both engines must start and end on cache lines (L1 and
// L2 for PSRAM); 256 covers both.
constexpr size_t kAlign = 256;
constexpr int kScaleSteps = 16; // PPA scale factors are k / 16 (PpaScale())

std::mutex s_mutex;
ppa_client_handle_t s_ppa = nullptr;
jpeg_decoder_handle_t s_jpeg = nullptr;

size_t AlignUp(size_t n, size_t a) {
    return (n + a - 1) / a * a;
}

int AlignUpInt(int n, int a) {
    return (n + a - 1) / a * a;
}

size_t Kb(size_t bytes) {
    return bytes / 1024;
}

// An allocation for a page that failed: what, the picture, and PSRAM.
void LogNoPsram(const char* what, size_t bytes, int w, int h, const char* format) {
    ESP_LOGE(TAG, "no PSRAM for %s (%u B; %dx%d %s; PSRAM free %u KB, largest %u KB)", what,
             static_cast<unsigned>(bytes), w, h, format, static_cast<unsigned>(Kb(heap_caps_get_free_size(MALLOC_CAP_SPIRAM))),
             static_cast<unsigned>(Kb(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM))));
}

} // namespace

#ifdef CIP_BENCH
int g_bench_layout = -1;
bool g_bench_trim_copy = false;
bool g_bench_no_packed = false;
#endif
HwJpegTimes g_hw_jpeg_times;

namespace {

// Where each pixel's Y is in the decoder's packed output: groups of `group`
// bytes hold `pixels` pixels, pixel i's Y at byte y[i] of its group.
struct YLayout {
    int group;
    int pixels;
    int y[2];
};

// Candidates per format; the first is the one in use. The decoder does not
// write the byte order color_types.h draws: for 4:4:4 the Y is the third
// byte, for 4:2:2 the second and fourth; 4:2:0 is as drawn (measured on the
// device against JPEGDEC with the bench, main/app/bench.cc).
constexpr YLayout k444[] = {{3, 1, {2, 0}}, {3, 1, {0, 0}}, {3, 1, {1, 0}}};
constexpr YLayout k422[] = {{4, 2, {1, 3}}, {4, 2, {0, 2}}, {4, 2, {3, 1}}, {4, 2, {2, 0}}};
constexpr YLayout k420[] = {{3, 2, {1, 2}}, {3, 2, {0, 1}}, {3, 2, {2, 1}}, {3, 2, {1, 0}}};

template <size_t N>
YLayout Pick(const YLayout (&candidates)[N]) {
#ifdef CIP_BENCH
    if (g_bench_layout >= 0 && static_cast<size_t>(g_bench_layout) < N) return candidates[g_bench_layout];
#endif
    return candidates[0];
}

YLayout LayoutFor(jpeg_dec_output_format_t format) {
    switch (format) {
        case JPEG_DECODE_OUT_FORMAT_YUV444: return Pick(k444);
        case JPEG_DECODE_OUT_FORMAT_YUV422: return Pick(k422);
        case JPEG_DECODE_OUT_FORMAT_YUV420: return Pick(k420);
        default: return {1, 1, {0, 0}};
    }
}

} // namespace

bool PpaShrink(page_image::GrayImage& image, int box_w, int box_h) {
    page_image::TrimInfo whole;
    whole.width = image.width();
    whole.height = image.height();
    bool shrunk = false;
    return PpaShrinkArea(image, whole, box_w, box_h, &shrunk);
}

bool PpaShrinkArea(page_image::GrayImage& image, const page_image::TrimInfo& area, int box_w, int box_h,
                   bool* shrunk) {
    *shrunk = false;
    // The block the PPA reads: `area` of the picture.
    const int w = area.width;
    const int h = area.height;
    if (w <= 0 || h <= 0 || area.x < 0 || area.y < 0 || area.x + w > image.width() ||
        area.y + h > image.height()) {
        return false;
    }
    // The smallest k / 16 that still covers the target (jpeg_room.h).
    PpaStep step;
    if (!PpaScale(w, h, box_w, box_h, &step)) return true; // no shrink, or the area average does it
    const int k = step.k;
    const int out_w = step.out_w;
    const int out_h = step.out_h;

    std::lock_guard<std::mutex> lock(s_mutex);
    if (s_ppa == nullptr) {
        ppa_client_config_t config = {};
        config.oper_type = PPA_OPERATION_SRM;
        config.max_pending_trans_num = 1;
        if (ppa_register_client(&config, &s_ppa) != ESP_OK) {
            ESP_LOGE(TAG, "PPA client not registered");
            s_ppa = nullptr;
            return false;
        }
    }
    const size_t out_bytes = AlignUp(static_cast<size_t>(out_w) * out_h, kAlign);
    uint8_t* out = static_cast<uint8_t*>(heap_caps_aligned_alloc(kAlign, out_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA));
    if (out == nullptr) {
        LogNoPsram("the PPA output", out_bytes, image.width(), image.height(), "gray");
        return false;
    }

    ppa_srm_oper_config_t op = {};
    op.in.buffer = image.pixels();
    op.in.pic_w = image.width();
    op.in.pic_h = image.height();
    op.in.block_w = w;
    op.in.block_h = h;
    op.in.block_offset_x = area.x;
    op.in.block_offset_y = area.y;
    op.in.srm_cm = PPA_SRM_COLOR_MODE_GRAY8;
    op.out.buffer = out;
    op.out.buffer_size = out_bytes;
    op.out.pic_w = out_w;
    op.out.pic_h = out_h;
    op.out.srm_cm = PPA_SRM_COLOR_MODE_GRAY8;
    op.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;
    op.scale_x = static_cast<float>(k) / kScaleSteps;
    op.scale_y = op.scale_x;
    op.mode = PPA_TRANS_MODE_BLOCKING;
    esp_err_t err;
    {
        PsramGateScope heavy; // not during a panel update (psram_gate.h)
        err = ppa_do_scale_rotate_mirror(s_ppa, &op);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "PPA shrink %dx%d -> %dx%d failed: %s", w, h, out_w, out_h, esp_err_to_name(err));
        heap_caps_free(out);
        return false;
    }

    page_image::GrayImage result;
    const bool ok = result.allocate(out_w, out_h);
    if (ok) {
        std::memcpy(result.pixels(), out, static_cast<size_t>(out_w) * out_h);
        image = std::move(result);
        *shrunk = true;
    } else {
        LogNoPsram("the shrunk page", static_cast<size_t>(out_w) * out_h, image.width(), image.height(), "gray");
    }
    heap_caps_free(out);
    return ok;
}

namespace {

// The decoder's packed output of one picture.
struct Raw {
    uint8_t* data = nullptr;
    jpeg_dec_output_format_t format = JPEG_DECODE_OUT_FORMAT_GRAY;
    int w = 0;
    int h = 0;
    int stride_px = 0; // the width padded to whole MCUs
    int rows = 0;      // the height, likewise
    int bytes_x2 = 2;  // bytes per pixel x 2 (4:2:0 is 1.5)
};

// Whether the bitstream goes to the 2D-DMA as it is: 16-byte aligned, in RAM
// (not flash); else it is copied (jpeg_alloc_decoder_mem()).
bool StreamUsable(const uint8_t* data) {
    return (reinterpret_cast<uintptr_t>(data) & 15) == 0 && (esp_ptr_internal(data) || esp_ptr_external_ram(data));
}

// Whether the decoder's output and the blocks taken while it is held
// (room.after) can each be had in one piece now: taken and given back, in
// the order the decode and the shrink take them. Microseconds; another task
// may still take memory before the real ones (the render then makes the
// page again in software, as before).
bool ProbeRoom(const JpegRoom& room) {
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    void* blocks[3] = {nullptr, nullptr, nullptr};
    const size_t sizes[3] = {room.output, room.after[0], room.after[1]};
    bool ok = true;
    for (int i = 0; i < 3 && ok; ++i) {
        if (sizes[i] == 0) continue;
        blocks[i] = heap_caps_aligned_alloc(kAlign, AlignUp(sizes[i], kAlign), caps);
        ok = blocks[i] != nullptr;
    }
    for (int i = 2; i >= 0; --i) heap_caps_free(blocks[i]);
    return ok;
}

// Decode a baseline JPEG into `raw` (free raw->data with heap_caps_free()).
// `only_444`: false for any other sampling, before decoding.
// `plan`: when given, first whether the decode and the steps after it fit in
// PSRAM (jpeg_room.h); false with *no_room set when they do not.
bool DecodeRaw(const uint8_t* data, size_t size, bool only_444, Raw* raw, const JpegRoomPlan* plan,
               bool* no_room) {
    if (page_image::probeJpeg(data, size) != page_image::JpegKind::Baseline) return false;
    jpeg_decode_picture_info_t pic = {};
    if (jpeg_decoder_get_info(data, static_cast<uint32_t>(size), &pic) != ESP_OK || pic.width == 0 || pic.height == 0) {
        return false;
    }
    if (only_444 && pic.sample_method != JPEG_DOWN_SAMPLING_YUV444) return false;

    // Output: the packed format the JPEG has (no colour conversion), padded
    // to whole MCUs; bytes per pixel x 2 to keep 4:2:0's 1.5 whole.
    jpeg_dec_output_format_t format;
    int mcu_w = 8;
    int mcu_h = 8;
    int bytes_x2 = 2;
    switch (pic.sample_method) {
        case JPEG_DOWN_SAMPLING_GRAY: format = JPEG_DECODE_OUT_FORMAT_GRAY; break;
        case JPEG_DOWN_SAMPLING_YUV444: format = JPEG_DECODE_OUT_FORMAT_YUV444; bytes_x2 = 6; break;
        case JPEG_DOWN_SAMPLING_YUV422: format = JPEG_DECODE_OUT_FORMAT_YUV422; bytes_x2 = 4; mcu_w = 16; break;
        case JPEG_DOWN_SAMPLING_YUV420:
            format = JPEG_DECODE_OUT_FORMAT_YUV420;
            bytes_x2 = 3;
            mcu_w = 16;
            mcu_h = 16;
            break;
        default: return false;
    }
    const int w = static_cast<int>(pic.width);
    const int h = static_cast<int>(pic.height);
    const int stride_px = AlignUpInt(w, mcu_w);
    const int rows = AlignUpInt(h, mcu_h);
    const size_t want = static_cast<size_t>(stride_px) * rows * bytes_x2 / 2;

    const JpegSampling sampling = pic.sample_method == JPEG_DOWN_SAMPLING_GRAY     ? JpegSampling::Gray
                                  : pic.sample_method == JPEG_DOWN_SAMPLING_YUV444 ? JpegSampling::Yuv444
                                  : pic.sample_method == JPEG_DOWN_SAMPLING_YUV422 ? JpegSampling::Yuv422
                                                                                   : JpegSampling::Yuv420;
    if (plan != nullptr) {
        // F1 (docs/page-pipeline-ja.md): a decode that would leave
        // too little for the shrink goes to the software decoders, which
        // decode at a scale near the screen.
        const size_t free_total = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        const size_t free_largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
        const JpegRoom room = CheckJpegRoom(w, h, sampling, only_444, StreamUsable(data) ? 0 : size, *plan,
                                            free_total, free_largest);
        if (!room.fits) {
            if (no_room != nullptr) *no_room = true;
            ESP_LOGI(TAG, "%dx%d %s: hardware decode needs %u KB, PSRAM free %u KB (largest %u KB): in software",
                     w, h, SamplingName(sampling), static_cast<unsigned>(Kb(room.need + room.margin)),
                     static_cast<unsigned>(Kb(free_total)), static_cast<unsigned>(Kb(free_largest)));
            return false;
        }
        // The sums fit; the blocks must each be had in one piece too. PSRAM
        // in pieces let the output in and then had no block for the shrunk
        // page: a decode thrown away and made again in software.
        if (!ProbeRoom(room)) {
            if (no_room != nullptr) *no_room = true;
            ESP_LOGI(TAG,
                     "%dx%d %s: no single pieces for the hardware decode (%u KB, then %u and %u KB; PSRAM free %u KB, "
                     "largest %u KB): in software",
                     w, h, SamplingName(sampling), static_cast<unsigned>(Kb(room.output)),
                     static_cast<unsigned>(Kb(room.after[0])), static_cast<unsigned>(Kb(room.after[1])),
                     static_cast<unsigned>(Kb(free_total)), static_cast<unsigned>(Kb(free_largest)));
            return false;
        }
    }

    std::lock_guard<std::mutex> lock(s_mutex);
    if (s_jpeg == nullptr) {
        jpeg_decode_engine_cfg_t config = {};
        config.timeout_ms = 3000;
        if (jpeg_new_decoder_engine(&config, &s_jpeg) != ESP_OK) {
            ESP_LOGE(TAG, "JPEG decoder not started");
            s_jpeg = nullptr;
            return false;
        }
    }

    // The bitstream goes to the 2D-DMA: 16-byte aligned, in RAM (not flash).
    uint8_t* in = nullptr;
    const uint8_t* stream = data;
    if (!StreamUsable(data)) {
        jpeg_decode_memory_alloc_cfg_t mem = {};
        mem.buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER;
        size_t got = 0;
        in = static_cast<uint8_t*>(jpeg_alloc_decoder_mem(size, &mem, &got));
        if (in == nullptr) {
            LogNoPsram("the JPEG's copy", size, w, h, SamplingName(sampling));
            return false;
        }
        std::memcpy(in, data, size);
        stream = in;
    }
    // Output buffer: what jpeg_alloc_decoder_mem() gives (start and size on
    // the PSRAM cache line and 16 bytes) without its calloc: zeroing the
    // 7 MB of a 4:4:4 page cost about 70 ms, and the decoder writes it all.
    size_t line = 0;
    if (esp_cache_get_alignment(MALLOC_CAP_SPIRAM, &line) != ESP_OK || line < 64) line = 64;
    const size_t out_bytes = AlignUp(want, line);
    uint8_t* out = static_cast<uint8_t*>(heap_caps_aligned_alloc(line, out_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    bool ok = out != nullptr;
    if (!ok) LogNoPsram("the JPEG decoder's output", out_bytes, w, h, SamplingName(sampling));
    uint32_t written = 0;
    const int64_t t_decode = esp_timer_get_time();
    if (ok) {
        jpeg_decode_cfg_t cfg = {};
        cfg.output_format = format;
        const esp_err_t err = jpeg_decoder_process(s_jpeg, &cfg, stream, static_cast<uint32_t>(size), out,
                                                   static_cast<uint32_t>(out_bytes), &written);
        ok = err == ESP_OK;
        if (!ok) ESP_LOGE(TAG, "JPEG decode %dx%d failed: %s", w, h, esp_err_to_name(err));
    }
    if (ok && written != want) {
        ESP_LOGE(TAG, "JPEG output %u B, expected %u B (%dx%d, stride %d)", static_cast<unsigned>(written),
                 static_cast<unsigned>(want), w, h, stride_px);
        ok = false;
    }
    g_hw_jpeg_times.decode_ms = static_cast<int>((esp_timer_get_time() - t_decode) / 1000);
    g_hw_jpeg_times.y_ms = 0;
    g_hw_jpeg_times.sampling = SamplingName(sampling);
    heap_caps_free(in);
    if (!ok) {
        heap_caps_free(out);
        return false;
    }
    raw->data = out;
    raw->format = format;
    raw->w = w;
    raw->h = h;
    raw->stride_px = stride_px;
    raw->rows = rows;
    raw->bytes_x2 = bytes_x2;
    return true;
}

// Y of each pixel out of the packed output, into `out`.
bool TakeY(const Raw& raw, page_image::GrayImage& out) {
    if (!out.allocate(raw.w, raw.h)) return false;
    // For a group of `group` bytes holding `pixels` pixels, the byte offset
    // of each pixel's Y (YLayout()).
    const YLayout layout = LayoutFor(raw.format);
    const size_t row_bytes = static_cast<size_t>(raw.stride_px) * raw.bytes_x2 / 2;
    const int w = raw.w;
    for (int y = 0; y < raw.h; ++y) {
        const uint8_t* src = raw.data + static_cast<size_t>(y) * row_bytes;
        uint8_t* dst = out.row(y);
        if (layout.group == 1) {
            std::memcpy(dst, src, w);
        } else if (layout.pixels == 1) {
            const uint8_t* p = src + layout.y[0];
            for (int x = 0; x < w; ++x, p += layout.group) dst[x] = *p;
        } else {
            const uint8_t* p = src;
            int x = 0;
            for (; x + 1 < w; x += 2, p += layout.group) {
                dst[x] = p[layout.y[0]];
                dst[x + 1] = p[layout.y[1]];
            }
            if (x < w) dst[x] = p[layout.y[0]];
        }
    }
    return true;
}

void FillInfo(const Raw& raw, page_image::DecodeInfo* info) {
    if (info == nullptr) return;
    *info = page_image::DecodeInfo{};
    info->format = page_image::Format::Jpeg;
    info->sourceWidth = raw.w;
    info->sourceHeight = raw.h;
    info->jpegScale = 1;
}

// The Y byte of a 4:4:4 pixel (LayoutFor()); the PPA's RGB888 has its R there.
constexpr int kPackedY = 2;
constexpr int kPackedBytes = 3;

} // namespace

bool DecodeJpeg(const uint8_t* data, size_t size, page_image::GrayImage& out, page_image::DecodeInfo* info,
                const JpegRoomPlan* plan, bool* no_room) {
    out.release();
    if (no_room != nullptr) *no_room = false;
    Raw raw;
    if (!DecodeRaw(data, size, false, &raw, plan, no_room)) return false;
    const int64_t t_y = esp_timer_get_time();
    const bool ok = TakeY(raw, out);
    if (!ok) LogNoPsram("the Y", static_cast<size_t>(raw.w) * raw.h, raw.w, raw.h, g_hw_jpeg_times.sampling);
    g_hw_jpeg_times.y_ms = static_cast<int>((esp_timer_get_time() - t_y) / 1000);
    heap_caps_free(raw.data);
    if (!ok) {
        out.release();
        return false;
    }
    FillInfo(raw, info);
    return true;
}

void PackedJpeg::Release() {
    heap_caps_free(data);
    data = nullptr;
    w = h = pic_w = pic_h = 0;
}

page_image::GrayView PackedJpeg::View() const {
    page_image::GrayView view;
    view.base = data + kPackedY;
    view.rowBytes = static_cast<size_t>(pic_w) * kPackedBytes;
    view.pixelBytes = kPackedBytes;
    view.width = w;
    view.height = h;
    return view;
}

bool DecodeJpegPacked(const uint8_t* data, size_t size, PackedJpeg& out, page_image::DecodeInfo* info,
                      const JpegRoomPlan* plan, bool* no_room) {
    out.Release();
    if (no_room != nullptr) *no_room = false;
#ifdef CIP_BENCH
    if (g_bench_no_packed) return false;
    if (g_bench_layout > 0) return false; // the layout candidates are for TakeY()
#endif
    Raw raw;
    if (!DecodeRaw(data, size, true, &raw, plan, no_room)) return false;
    out.data = raw.data;
    out.w = raw.w;
    out.h = raw.h;
    out.pic_w = raw.stride_px;
    out.pic_h = raw.rows;
    FillInfo(raw, info);
    return true;
}

bool PackedToGray(const PackedJpeg& packed, page_image::GrayImage& image) {
    image.release();
    if (packed.data == nullptr) return false;
    Raw raw;
    raw.data = packed.data;
    raw.format = JPEG_DECODE_OUT_FORMAT_YUV444;
    raw.w = packed.w;
    raw.h = packed.h;
    raw.stride_px = packed.pic_w;
    raw.rows = packed.pic_h;
    raw.bytes_x2 = kPackedBytes * 2;
    return TakeY(raw, image);
}

bool PpaShrinkPacked(const PackedJpeg& packed, const page_image::TrimInfo& area, int box_w, int box_h,
                     page_image::GrayImage& image, bool* shrunk) {
    *shrunk = false;
    const int w = area.width;
    const int h = area.height;
    if (packed.data == nullptr || w <= 0 || h <= 0 || area.x < 0 || area.y < 0 || area.x + w > packed.w ||
        area.y + h > packed.h) {
        return false;
    }
    // As PpaShrinkArea().
    PpaStep step;
    if (!PpaScale(w, h, box_w, box_h, &step)) return true;
    const int k = step.k;
    const int out_w = step.out_w;
    const int out_h = step.out_h;

    std::lock_guard<std::mutex> lock(s_mutex);
    if (s_ppa == nullptr) {
        ppa_client_config_t config = {};
        config.oper_type = PPA_OPERATION_SRM;
        config.max_pending_trans_num = 1;
        if (ppa_register_client(&config, &s_ppa) != ESP_OK) {
            ESP_LOGE(TAG, "PPA client not registered");
            s_ppa = nullptr;
            return false;
        }
    }
    // gray = (r * R + g * G + b * B) >> 8, the weights 256 in all: nearly
    // all of it from the R byte, which is the Y. (As YUV444 the driver only
    // takes limited range, 16..235: the tones of a JPEG would be stretched.)
    if (ppa_set_rgb2gray_formula(255, 1, 0) != ESP_OK) return false;
    const size_t out_bytes = AlignUp(static_cast<size_t>(out_w) * out_h, kAlign);
    uint8_t* out = static_cast<uint8_t*>(heap_caps_aligned_alloc(kAlign, out_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA));
    if (out == nullptr) {
        LogNoPsram("the PPA output", out_bytes, packed.w, packed.h, "444 packed");
        return false;
    }

    ppa_srm_oper_config_t op = {};
    op.in.buffer = packed.data;
    op.in.pic_w = packed.pic_w;
    op.in.pic_h = packed.pic_h;
    op.in.block_w = w;
    op.in.block_h = h;
    op.in.block_offset_x = area.x;
    op.in.block_offset_y = area.y;
    op.in.srm_cm = PPA_SRM_COLOR_MODE_RGB888;
    op.out.buffer = out;
    op.out.buffer_size = out_bytes;
    op.out.pic_w = out_w;
    op.out.pic_h = out_h;
    op.out.srm_cm = PPA_SRM_COLOR_MODE_GRAY8;
    op.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;
    op.scale_x = static_cast<float>(k) / kScaleSteps;
    op.scale_y = op.scale_x;
    op.mode = PPA_TRANS_MODE_BLOCKING;
    esp_err_t err;
    {
        PsramGateScope heavy; // not during a panel update (psram_gate.h)
        err = ppa_do_scale_rotate_mirror(s_ppa, &op);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "PPA shrink (packed) %dx%d -> %dx%d failed: %s", w, h, out_w, out_h, esp_err_to_name(err));
        heap_caps_free(out);
        return false;
    }

    page_image::GrayImage result;
    const bool ok = result.allocate(out_w, out_h);
    if (ok) {
        // (255 * Y + chroma) >> 8 is Y - 1 for a Y over the chroma (about
        // 128): put the 1 back, so that white is 255.
        // Four pixels a word (a byte at a time took 28 ms of PSRAM to PSRAM
        // against the copy's few): +1 for the bytes 129..254. 255 stays (a
        // Y of 255 under a chroma of 255).
        const size_t n = static_cast<size_t>(out_w) * out_h;
        uint8_t* dst = result.pixels();
        // (Copying a block at a time and fixing it in the cache was no
        // faster: 74 ms for the PPA and this against 69 ms.)
        size_t i = 0;
        for (; i + 4 <= n; i += 4) {
            uint32_t v;
            std::memcpy(&v, out + i, 4);
            const uint32_t high = v & 0x80808080u;
            const uint32_t low = v & 0x7F7F7F7Fu;
            const uint32_t over = (low + 0x7F7F7F7Fu) & high; // 0x80 where the byte is over 128
            const uint32_t full = (low + 0x01010101u) & high; // 0x80 where it is 255
            v += (over & ~full) >> 7;
            std::memcpy(dst + i, &v, 4);
        }
        for (; i < n; ++i) dst[i] = static_cast<uint8_t>(out[i] + (out[i] > 128 && out[i] < 255 ? 1 : 0));
        image = std::move(result);
        *shrunk = true;
    } else {
        LogNoPsram("the shrunk page", static_cast<size_t>(out_w) * out_h, packed.w, packed.h, "444 packed");
    }
    heap_caps_free(out);
    return ok;
}

} // namespace hw
} // namespace viewer
