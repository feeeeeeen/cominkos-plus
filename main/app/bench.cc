/**
 * @file bench.cc
 * @brief Boot-time comparison of the page pipeline choices (build with
 *        `idf.py -DCIP_BENCH=1 build`; off in normal builds).
 *
 * For a few pages of the first books under /sdcard/comics, each choice of
 * the quality panel's resize / JPEG decode is run on the same data, and its
 * time and its frame's difference from the software reference (area
 * average, JPEGDEC) are logged: differing pixels and the mean / largest
 * level difference (0..15).
 */

#include "bench.h"

#ifdef CIP_BENCH

#include "cbz_book.h"
#include "hw_image.h"
#include "library.h"
#include "page_view.h"
#include "comic_reader.h"
#include "page_store.h"
#include "device_settings.h"
#include "simd.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "bench_jpegs.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <cstdio>

#include "SdCardManager.hpp"
#include "epd_logical.h"
#include "epdiy.h"
#include "metalio_vibe.h"
#include "panel_power.h"


#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <freertos/semphr.h>

extern "C" {
#include "local/miniz.h"
}
#include "lut_s31_fast.h"

namespace {

constexpr const char* TAG = "bench";
constexpr int kBooks = 3;
constexpr int kPages = 2;

struct Mode {
    const char* name;
    page_image::Resample resample;
    bool ppa;
    bool hw_jpeg;
    page_image::ToneSettings::Dither dither = page_image::ToneSettings::Dither::None;
};

constexpr Mode kModes[] = {
    {"area", page_image::Resample::Area, false, false},
    {"area2", page_image::Resample::AreaParallel, false, false},
    {"ppa", page_image::Resample::AreaParallel, true, false},
    {"hwjpeg", page_image::Resample::Area, false, true},
    {"hwjpeg+area2", page_image::Resample::AreaParallel, false, true},
    {"hwjpeg+ppa", page_image::Resample::AreaParallel, true, true},
    {"lanczos", page_image::Resample::Lanczos, false, false},
    {"area+fs", page_image::Resample::Area, false, false, page_image::ToneSettings::Dither::FloydSteinberg},
    {"area+atkinson", page_image::Resample::Area, false, false, page_image::ToneSettings::Dither::Atkinson},
};

void CollectBooks(const std::string& dir, std::vector<std::string>* books, int depth) {
    if (depth > 3 || static_cast<int>(books->size()) >= kBooks) return;
    std::vector<shelf::Entry> entries;
    if (!shelf::ListFolder(dir, &entries)) return;
    for (const shelf::Entry& e : entries) {
        if (static_cast<int>(books->size()) >= kBooks) return;
        if (e.dir) {
            CollectBooks(e.path, books, depth + 1);
        } else {
            books->push_back(e.path);
        }
    }
}

// Levels of the two 4 bpp frames: differing pixels, sum and largest difference.
void Compare(const uint8_t* a, const uint8_t* b, size_t bytes, int* differing, double* mean, int* largest) {
    long long sum = 0;
    int count = 0;
    int max = 0;
    for (size_t i = 0; i < bytes; ++i) {
        if (a[i] == b[i]) continue;
        for (int shift = 0; shift <= 4; shift += 4) {
            const int d = std::abs(((a[i] >> shift) & 15) - ((b[i] >> shift) & 15));
            if (d == 0) continue;
            ++count;
            sum += d;
            if (d > max) max = d;
        }
    }
    *differing = count;
    *mean = static_cast<double>(sum) / (bytes * 2);
    *largest = max;
}

} // namespace

// Hardware JPEG against JPEGDEC (gray pixels) for each candidate Y layout
// (hw_image.cc; -1 = the one in use): the right layout gives a mean
// difference of about one level.
void CompareHwJpeg(const char* label, const uint8_t* data, size_t size) {
    page_image::GrayImage sw;
    page_image::DecodeInfo info;
    if (!page_image::decode(data, size, 4096, 4096, sw, &info, nullptr)) {
        ESP_LOGI(TAG, "  %s: software decode failed", label);
        return;
    }
    for (int layout = -1; layout < 4; ++layout) {
        viewer::hw::g_bench_layout = layout;
        page_image::GrayImage hw;
        if (!viewer::hw::DecodeJpeg(data, size, hw, nullptr)) {
            ESP_LOGI(TAG, "  %s layout %d: hardware decode failed", label, layout);
            break;
        }
        if (hw.width() != sw.width() || hw.height() != sw.height()) {
            ESP_LOGI(TAG, "  %s layout %d: size %dx%d vs %dx%d", label, layout, hw.width(), hw.height(), sw.width(),
                     sw.height());
            continue;
        }
        long long diff = 0;
        int largest = 0;
        for (int y = 0; y < sw.height(); ++y) {
            for (int x = 0; x < sw.width(); ++x) {
                const int d = std::abs(sw.row(y)[x] - hw.row(y)[x]);
                diff += d;
                if (d > largest) largest = d;
            }
        }
        const double n = static_cast<double>(sw.width()) * sw.height();
        ESP_LOGI(TAG, "  %s layout %d: mean |sw-hw| %.2f max %d", label, layout, diff / n, largest);
    }
    viewer::hw::g_bench_layout = -1;
}

// ---- Quick bench (CIP_BENCH=2) ---------------------------------------------
//
// For re-applying the speed-ups one at a time (docs/development-ja.md 2.1):
// SD read speed; software and hardware JPEG decode of two pages; then two
// rounds of 60 page turns of the first book (software, then hardware JPEG)
// as a bezel key turns them, with the page store off so the worker prepares
// pages while the panel draws. Each round logs its panel update failures
// and CPU time per task; the reader logs each turn. (SD at 40 MHz and the
// SIMD diff failed by hand but never here, 2026-11-21/22: the bench does not
// catch everything; check by hand too.)

int CardClockKhz() {
    const sdmmc_card_t* card = SdCardManager::GetInstance().GetCard();
    return card != nullptr ? card->real_freq_khz : 0;
}

void SdReadSpeed(const std::string& book) {
    constexpr size_t kChunk = 256 * 1024;
    uint8_t* buf = static_cast<uint8_t*>(heap_caps_malloc(kChunk, MALLOC_CAP_SPIRAM));
    FILE* f = buf != nullptr ? std::fopen(book.c_str(), "rb") : nullptr;
    if (f != nullptr) {
        size_t total = 0;
        size_t n;
        const int64_t t0 = esp_timer_get_time();
        while ((n = std::fread(buf, 1, kChunk, f)) > 0 && total < 32u * 1024 * 1024) total += n;
        const int64_t us = esp_timer_get_time() - t0;
        std::fclose(f);
        ESP_LOGI(TAG, "sd read %u KB in %d ms = %.2f MB/s (card clock %d kHz, io errors %d)",
                 static_cast<unsigned>(total / 1024), static_cast<int>(us / 1000), total / (us / 1e6) / 1e6,
                 CardClockKhz(), SdCardManager::GetInstance().HasIoError() ? 1 : 0);
    }
    heap_caps_free(buf);
}

struct TaskTimes {
    std::vector<TaskStatus_t> tasks;
    configRUN_TIME_COUNTER_TYPE total = 0;
};

TaskTimes SnapshotTasks() {
    TaskTimes t;
    t.tasks.resize(uxTaskGetNumberOfTasks() + 8);
    const UBaseType_t n = uxTaskGetSystemState(t.tasks.data(), t.tasks.size(), &t.total);
    t.tasks.resize(n);
    return t;
}

void LogTaskTimes(const TaskTimes& a, const TaskTimes& b) {
    const double total = static_cast<double>(b.total - a.total);
    for (const TaskStatus_t& tb : b.tasks) {
        configRUN_TIME_COUNTER_TYPE before = 0;
        bool found = false;
        for (const TaskStatus_t& ta : a.tasks) {
            if (ta.xHandle == tb.xHandle) {
                before = ta.ulRunTimeCounter;
                found = true;
            }
        }
        if (!found) continue;
        const double used = static_cast<double>(tb.ulRunTimeCounter - before);
        if (used / total < 0.01) continue;
        ESP_LOGI(TAG, "  cpu %-16s prio %2u: %5.1f%%", tb.pcTaskName, static_cast<unsigned>(tb.uxCurrentPriority),
                 100.0 * used / total);
    }
}

// Software and hardware JPEG decode of the first pages of a book: best of
// three, and how far the hardware frame is from the software one.
void DecodeCheck(const std::string& path) {
    const size_t bytes = viewer::FrameBytes();
    uint8_t* sw = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    uint8_t* hw = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    viewer::CbzBook book;
    if (sw != nullptr && hw != nullptr && book.Open(path.c_str())) {
        for (int page = 0; page < 2 && page < book.PageCount(); ++page) {
            uint8_t* data = nullptr;
            size_t size = 0;
            char name[128] = "";
            if (!book.Extract(page, &data, &size, name, sizeof(name))) continue;
            int best[2] = {1 << 30, 1 << 30};
            bool hw_used = false;
            for (int r = 0; r < 3; ++r) {
                for (int h = 0; h < 2; ++h) {
                    viewer::ViewSettings settings;
                    settings.hw_jpeg = h == 1;
                    viewer::ViewStats st;
                    viewer::RenderImage(data, size, settings, h ? hw : sw, &st, nullptr);
                    if (st.decode_ms < best[h]) best[h] = st.decode_ms;
                    if (h == 1) hw_used = st.hw_decoded;
                }
            }
            int differing = 0;
            double mean = 0;
            int largest = 0;
            Compare(sw, hw, bytes, &differing, &mean, &largest);
            ESP_LOGI(TAG, "decode %s (%u B): software %d ms, hardware %d ms%s | diff px %d mean %.3f max %d", name,
                     static_cast<unsigned>(size), best[0], best[1], hw_used ? "" : " (NOT hardware)", differing, mean,
                     largest);
            std::free(data);
        }
        book.Close();
    }
    heap_caps_free(sw);
    heap_caps_free(hw);
}

// The resize with the PIE kernels (the vertical passes, on the SIMD task)
// against the same resize with the C versions: the frames must be equal.
// Noise images, so every weight and every byte position counts.
void SimdCheck() {
    struct Case {
        int w, h, box_w, box_h;
    };
    constexpr Case kCases[] = {
        {1280, 1780, 684, 1216}, // a usual page
        {1501, 2100, 684, 1216}, // odd width
        {2000, 3000, 684, 1216},
        {333, 777, 100, 233},    // width not a multiple of 16
        {700, 6000, 684, 1216},  // a tall strip: many rows per output row
        {4000, 600, 684, 1216},
    };
    constexpr page_image::Resample kMethods[] = {page_image::Resample::AreaParallel, page_image::Resample::Lanczos};
    constexpr const char* kNames[] = {"area", "lanczos"};
    int bad = 0;
    for (const Case& c : kCases) {
        for (int m = 0; m < 2; ++m) {
            page_image::GrayImage out[2];
            int ms[2] = {0, 0};
            bool ok = true;
            for (int pie = 0; pie < 2 && ok; ++pie) {
                ok = out[pie].allocate(c.w, c.h);
                if (!ok) break;
                uint32_t seed = 12345u + static_cast<uint32_t>(c.w * 31 + c.h);
                uint8_t* p = out[pie].pixels();
                for (int i = 0; i < c.w * c.h; ++i) {
                    seed = seed * 1664525u + 1013904223u;
                    p[i] = static_cast<uint8_t>(seed >> 24);
                }
                g_simd_disable = pie ? 0 : 1;
                const int64_t t0 = esp_timer_get_time();
                ok = page_image::fitToBox(out[pie], c.box_w, c.box_h, false, kMethods[m], nullptr);
                ms[pie] = static_cast<int>((esp_timer_get_time() - t0) / 1000);
                g_simd_disable = 0;
            }
            if (!ok) {
                ESP_LOGE(TAG, "simd check %dx%d %s: resize failed (memory?)", c.w, c.h, kNames[m]);
                ++bad;
                continue;
            }
            const bool same_size = out[0].width() == out[1].width() && out[0].height() == out[1].height();
            int differing = 0;
            if (same_size) {
                const size_t n = static_cast<size_t>(out[0].width()) * out[0].height();
                for (size_t i = 0; i < n; ++i) differing += out[0].pixels()[i] != out[1].pixels()[i];
            }
            if (!same_size || differing != 0) ++bad;
            ESP_LOGI(TAG, "simd check %dx%d -> %dx%d %s: C %d ms, PIE %d ms, %s (%d px differ)", c.w, c.h,
                     out[1].width(), out[1].height(), kNames[m], ms[0], ms[1],
                     same_size && differing == 0 ? "same" : "DIFFERENT", differing);
        }
    }
    if (bad != 0) {
        ESP_LOGE(TAG, "simd check: %d case(s) FAILED", bad);
    } else {
        ESP_LOGI(TAG, "simd check: all cases the same as C");
    }
}

// Margin trimming by the PPA (it reads the kept area out of the picture)
// against copying the area out first: the frames should be equal.
void TrimCheck(const std::vector<std::string>& books) {
    const size_t bytes = viewer::FrameBytes();
    uint8_t* after = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    uint8_t* early = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    int pages = 0;
    int bad = 0;
    viewer::hw::g_bench_no_packed = true; // gray to gray on both sides (PackedCheck() has the other)
    for (size_t b = 0; after != nullptr && early != nullptr && b < books.size() && b < 3; ++b) {
        viewer::CbzBook book;
        if (!book.Open(books[b].c_str())) continue;
        const int count = book.PageCount();
        // Pages spread over the book (covers and chapter pages differ).
        for (int i = 0; i < 6 && i < count; ++i) {
            const int page = count <= 6 ? i : i * (count - 1) / 5;
            uint8_t* data = nullptr;
            size_t size = 0;
            if (!book.Extract(page, &data, &size)) continue;
            viewer::ViewSettings settings;
            settings.hw_jpeg = true;
            settings.trim = true;
            settings.ppa = true;
            settings.resample = page_image::Resample::AreaParallel;
            viewer::ViewStats st[2];
            viewer::hw::g_bench_trim_copy = true;
            const bool ok_after = viewer::RenderImage(data, size, settings, after, &st[0], nullptr);
            viewer::hw::g_bench_trim_copy = false;
            const bool ok_early = viewer::RenderImage(data, size, settings, early, &st[1], nullptr);
            std::free(data);
            if (!ok_after || !ok_early) continue;
            int differing = 0;
            double mean = 0;
            int largest = 0;
            Compare(after, early, bytes, &differing, &mean, &largest);
            ++pages;
            if (differing != 0 || st[0].shown_w != st[1].shown_w || st[0].shown_h != st[1].shown_h) ++bad;
            ESP_LOGI(TAG,
                     "trim check book %d page %d (%dx%d -> %dx%d): copy trim %d + resize %d ms, by the PPA %d + %d ms, "
                     "%s (%d px differ, mean %.3f max %d)",
                     static_cast<int>(b), page + 1, st[1].decoded_w, st[1].decoded_h, st[1].shown_w, st[1].shown_h,
                     st[0].trim_ms, st[0].resize_ms, st[1].trim_ms, st[1].resize_ms,
                     differing == 0 ? "same" : "DIFFERENT", differing, mean, largest);
        }
        book.Close();
    }
    viewer::hw::g_bench_no_packed = false;
    heap_caps_free(after);
    heap_caps_free(early);
    if (bad != 0) {
        ESP_LOGE(TAG, "trim check: %d of %d page(s) FAILED", bad, pages);
    } else {
        ESP_LOGI(TAG, "trim check: %d page(s), all the same", pages);
    }
}

// findMargins() (one pass over the picture) against the three-pass version
// it replaced, on pages spread over the books: the areas (they may differ by
// a few pixels) and the times, on the packed 4:4:4 output or the gray image.
void MarginCheck(const std::vector<std::string>& books) {
    int pages = 0;
    int moved = 0;
    int moved_most = 0;
    for (size_t b = 0; b < books.size() && b < 4; ++b) {
        viewer::CbzBook book;
        if (!book.Open(books[b].c_str())) continue;
        const int count = book.PageCount();
        for (int i = 0; i < 8 && i < count; ++i) {
            const int page = count <= 8 ? i : i * (count - 1) / 7;
            uint8_t* data = nullptr;
            size_t size = 0;
            if (!book.Extract(page, &data, &size)) continue;
            viewer::hw::PackedJpeg packed;
            page_image::GrayImage gray;
            page_image::GrayView view;
            const char* kind = "packed 444";
            if (viewer::hw::DecodeJpegPacked(data, size, packed, nullptr)) {
                view = packed.View();
            } else if (viewer::hw::DecodeJpeg(data, size, gray, nullptr) ||
                       page_image::decode(data, size, 4096, 4096, gray, nullptr, nullptr)) {
                kind = "gray";
                view.base = gray.pixels();
                view.rowBytes = static_cast<size_t>(gray.width());
                view.width = gray.width();
                view.height = gray.height();
            } else {
                std::free(data);
                continue;
            }
            std::free(data);
            for (int contrast = 0; contrast < 2; ++contrast) {
                page_image::ToneSettings tone;
                if (contrast) tone.contrast = 3;
                uint8_t lut[256];
                page_image::buildToneLut(tone, lut);
                page_image::TrimInfo area[2];
                int best[2] = {1 << 30, 1 << 30};
                for (int r = 0; r < 3; ++r) {
                    for (int v = 0; v < 2; ++v) {
                        const int64_t t0 = esp_timer_get_time();
                        if (v == 0) {
                            page_image::findMarginsThreePass(view, lut, &area[0], nullptr);
                        } else {
                            page_image::findMargins(view, lut, &area[1], nullptr);
                        }
                        const int us = static_cast<int>(esp_timer_get_time() - t0);
                        if (us < best[v]) best[v] = us;
                    }
                }
                const int edges[4] = {std::abs(area[0].x - area[1].x), std::abs(area[0].y - area[1].y),
                                      std::abs(area[0].x + area[0].width - area[1].x - area[1].width),
                                      std::abs(area[0].y + area[0].height - area[1].y - area[1].height)};
                int most = 0;
                for (const int e : edges) most = e > most ? e : most;
                ++pages;
                if (most != 0) ++moved;
                if (most > moved_most) moved_most = most;
                ESP_LOGI(TAG,
                         "margin check book %d page %d (%s %dx%d, contrast %d): three passes %d.%d ms -> %d,%d %dx%d | "
                         "one pass %d.%d ms -> %d,%d %dx%d | %s (%d px)",
                         static_cast<int>(b), page + 1, kind, view.width, view.height, tone.contrast, best[0] / 1000,
                         best[0] / 100 % 10, area[0].x, area[0].y, area[0].width, area[0].height, best[1] / 1000,
                         best[1] / 100 % 10, area[1].x, area[1].y, area[1].width, area[1].height,
                         most == 0 ? "same" : "MOVED", most);
            }
        }
        book.Close();
    }
    ESP_LOGI(TAG, "margin check: %d cases, %d moved, at most %d px", pages, moved, moved_most);
}

// C2 (docs/page-pipeline-ja.md): a 4:4:4 JPEG page shrunk by the PPA straight
// from the decoder's packed output, against its Y taken out first (as
// before): the pixels are at most 1 of 255 apart, so a few of the frame's
// 16 levels differ by one. With and without the margin trimming.
void PackedCheck(const std::vector<std::string>& books) {
    const size_t bytes = viewer::FrameBytes();
    uint8_t* before = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    uint8_t* packed = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    int pages = 0;
    int bad = 0;
    for (size_t b = 0; before != nullptr && packed != nullptr && b < books.size() && b < 4; ++b) {
        viewer::CbzBook book;
        if (!book.Open(books[b].c_str())) continue;
        const int count = book.PageCount();
        for (int i = 0; i < 6 && i < count; ++i) {
            const int page = count <= 6 ? i : i * (count - 1) / 5;
            uint8_t* data = nullptr;
            size_t size = 0;
            if (!book.Extract(page, &data, &size)) continue;
            for (int trim = 0; trim < 2; ++trim) {
                viewer::ViewSettings settings;
                settings.hw_jpeg = true;
                settings.trim = trim == 1;
                settings.ppa = true;
                settings.resample = page_image::Resample::AreaParallel;
                viewer::ViewStats st[2];
                viewer::hw::g_bench_no_packed = true;
                const bool ok_before = viewer::RenderImage(data, size, settings, before, &st[0], nullptr);
                viewer::hw::g_bench_no_packed = false;
                const bool ok_packed = viewer::RenderImage(data, size, settings, packed, &st[1], nullptr);
                if (!ok_before || !ok_packed) continue;
                if (std::strcmp(st[1].hw_sampling, "444") != 0 || !st[1].hw_decoded) break; // not this path
                int differing = 0;
                double mean = 0;
                int largest = 0;
                Compare(before, packed, bytes, &differing, &mean, &largest);
                ++pages;
                const bool same_size = st[0].shown_w == st[1].shown_w && st[0].shown_h == st[1].shown_h;
                if (!same_size || largest > 1) ++bad;
                ESP_LOGI(TAG,
                         "packed check book %d page %d%s (%dx%d -> %dx%d%s): before decode %d (y %d) trim %d resize %d "
                         "(ppa %d) = %d ms, packed decode %d (y %d) trim %d resize %d (ppa %d%s) = %d ms | %d px differ "
                         "(%.2f%%), max %d level",
                         static_cast<int>(b), page + 1, trim ? " trim" : "", st[1].decoded_w, st[1].decoded_h,
                         st[1].shown_w, st[1].shown_h, same_size ? "" : " SIZE DIFFERS", st[0].decode_ms, st[0].hw_y_ms,
                         st[0].trim_ms, st[0].resize_ms, st[0].ppa_ms,
                         st[0].decode_ms + st[0].trim_ms + st[0].resize_ms, st[1].decode_ms, st[1].hw_y_ms,
                         st[1].trim_ms, st[1].resize_ms, st[1].ppa_ms, st[1].ppa_used ? "" : " NOT used",
                         st[1].decode_ms + st[1].trim_ms + st[1].resize_ms, differing,
                         100.0 * differing / (static_cast<double>(st[1].shown_w) * st[1].shown_h), largest);
            }
            std::free(data);
        }
        book.Close();
    }
    heap_caps_free(before);
    heap_caps_free(packed);
    if (bad != 0) {
        ESP_LOGE(TAG, "packed check: %d of %d FAILED", bad, pages);
    } else {
        ESP_LOGI(TAG, "packed check: %d renders, none more than one level off", pages);
    }
}

// The parts of taking a page out of a book: reading the entry's bytes from
// the SD card, inflating them, and the CRC-32 of the result (miniz's and the
// ROM's table version). On a task like the page cache worker (core 1,
// priority 3), alone and then while the panel draws: an extract that
// overlaps a panel update takes about four times as long.
struct ExtractParts {
    mz_zip_archive* zip = nullptr;
    int entry = 0;
    SemaphoreHandle_t done = nullptr;
    bool ok = false;
    bool deflated = false;
    unsigned comp_kb = 0;
    unsigned size_kb = 0;
    int sd_ms = 0;
    int inflate_ms = 0;
    int crc_ms = 0;
    int rom_crc_ms = 0;
    bool crc_ok = false;
    bool rom_crc_same = false;
};

void ExtractPartsTask(void* arg) {
    auto* job = static_cast<ExtractParts*>(arg);
    mz_zip_archive_file_stat info;
    uint8_t* raw = nullptr;
    uint8_t* out = nullptr;
    if (mz_zip_reader_file_stat(job->zip, job->entry, &info)) {
        const size_t comp = static_cast<size_t>(info.m_comp_size);
        const size_t size = static_cast<size_t>(info.m_uncomp_size);
        job->deflated = info.m_method != 0;
        job->comp_kb = static_cast<unsigned>(comp / 1024);
        job->size_kb = static_cast<unsigned>(size / 1024);
        raw = static_cast<uint8_t*>(heap_caps_aligned_alloc(64, (comp + 127) / 64 * 64, MALLOC_CAP_SPIRAM));
        out = static_cast<uint8_t*>(heap_caps_aligned_alloc(64, (size + 127) / 64 * 64, MALLOC_CAP_SPIRAM));
        if (raw != nullptr && out != nullptr) {
            int64_t t0 = esp_timer_get_time();
            bool ok = mz_zip_reader_extract_to_mem(job->zip, job->entry, raw, comp, MZ_ZIP_FLAG_COMPRESSED_DATA);
            job->sd_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
            t0 = esp_timer_get_time();
            if (ok && job->deflated) {
                ok = tinfl_decompress_mem_to_mem(out, size, raw, comp, 0) == size;
            } else if (ok) {
                ok = comp == size;
                if (ok) std::memcpy(out, raw, size);
            }
            job->inflate_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
            t0 = esp_timer_get_time();
            const uint32_t crc = static_cast<uint32_t>(mz_crc32(MZ_CRC32_INIT, out, size));
            job->crc_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
            t0 = esp_timer_get_time();
            const uint32_t rom_crc = esp_rom_crc32_le(0, out, static_cast<uint32_t>(size));
            job->rom_crc_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
            job->crc_ok = ok && crc == info.m_crc32;
            job->rom_crc_same = rom_crc == crc;
            job->ok = ok;
        }
    }
    heap_caps_free(raw);
    heap_caps_free(out);
    xSemaphoreGive(job->done);
    vTaskDelete(nullptr);
}

bool RunExtractParts(ExtractParts* job, bool during_update) {
    job->ok = false;
    if (during_update) PanelPower_On(); // the update starts at once, next to the job
    if (xTaskCreatePinnedToCore(ExtractPartsTask, "bench_extract", 20 * 1024, job, 3, nullptr, 1) != pdPASS) return false;
    if (during_update) viewer::ShowFullRefresh(nullptr);
    xSemaphoreTake(job->done, portMAX_DELAY);
    vTaskDelay(pdMS_TO_TICKS(150)); // the task is gone, the rails are off
    return job->ok;
}

void ExtractCheck(const std::vector<std::string>& books) {
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    for (size_t b = 0; done != nullptr && b < books.size() && b < 3; ++b) {
        mz_zip_archive zip;
        std::memset(&zip, 0, sizeof(zip));
        if (!mz_zip_reader_init_file(&zip, books[b].c_str(), 0)) continue;
        const int files = static_cast<int>(mz_zip_reader_get_num_files(&zip));
        int shown = 0;
        // Page-sized entries spread over the archive.
        for (int i = 0; i < 4 && shown < 3; ++i) {
            int entry = files <= 4 ? i : (i * (files - 1)) / 3;
            mz_zip_archive_file_stat info;
            while (entry < files && (!mz_zip_reader_file_stat(&zip, entry, &info) || info.m_uncomp_size < 64 * 1024)) ++entry;
            if (entry >= files) continue;
            ExtractParts alone;
            alone.zip = &zip;
            alone.entry = entry;
            alone.done = done;
            ExtractParts busy = alone;
            const bool ok_alone = RunExtractParts(&alone, false);
            const bool ok_busy = RunExtractParts(&busy, true);
            ++shown;
            ESP_LOGI(TAG,
                     "extract check book %d entry %d (%u -> %u KB, %s): alone sd %d + inflate %d + crc %d ms (rom crc %d ms, %s)"
                     " | during an update sd %d + inflate %d + crc %d ms (rom crc %d ms) | %s",
                     static_cast<int>(b), entry, alone.comp_kb, alone.size_kb, alone.deflated ? "deflated" : "stored",
                     alone.sd_ms, alone.inflate_ms, alone.crc_ms, alone.rom_crc_ms,
                     alone.rom_crc_same ? "same value" : "OTHER VALUE", busy.sd_ms, busy.inflate_ms, busy.crc_ms,
                     busy.rom_crc_ms, ok_alone && ok_busy && alone.crc_ok && busy.crc_ok ? "crc ok" : "FAILED");
        }
        mz_zip_reader_end(&zip);
    }
    if (done != nullptr) vSemaphoreDelete(done);
}

// What a panel update slows down for a task like the page cache worker
// (priority 3): work in internal RAM only, PSRAM reads, PSRAM writes, and
// copies. Each kind runs for 300 ms alone, then inside a whole-screen update
// on core 1 (the worker's core) and on core 0. (An extract's SD read took 5
// times and its inflate 9 times as long inside an update.)
enum class MemKind { Cpu, PsramRead, PsramWrite, PsramCopy, InternalToPsram, PsramToInternal };
constexpr const char* kMemNames[] = {"internal RAM only", "PSRAM read", "PSRAM write", "PSRAM -> PSRAM copy",
                                     "internal -> PSRAM copy", "PSRAM -> internal copy"};

struct MemJob {
    MemKind kind = MemKind::Cpu;
    bool during_update = false;
    SemaphoreHandle_t done = nullptr;
    double mb_per_s = 0;
};

void MemJobTask(void* arg) {
    auto* job = static_cast<MemJob*>(arg);
    constexpr size_t kBig = 1024 * 1024;  // PSRAM areas, far larger than the cache
    constexpr size_t kUnit = 64 * 1024;   // bytes of one step in PSRAM
    constexpr size_t kSmall = 4096;       // internal RAM area
    uint8_t* a = static_cast<uint8_t*>(heap_caps_aligned_alloc(64, kBig, MALLOC_CAP_SPIRAM));
    uint8_t* b = static_cast<uint8_t*>(heap_caps_aligned_alloc(64, kBig, MALLOC_CAP_SPIRAM));
    uint8_t* small = static_cast<uint8_t*>(heap_caps_aligned_alloc(64, kSmall, MALLOC_CAP_INTERNAL));
    uint8_t* small2 = static_cast<uint8_t*>(heap_caps_aligned_alloc(64, kSmall, MALLOC_CAP_INTERNAL));
    if (a != nullptr && b != nullptr && small != nullptr && small2 != nullptr) {
        std::memset(a, 0x5A, kBig);
        std::memset(b, 0xA5, kBig);
        std::memset(small, 1, kSmall);
        std::memset(small2, 2, kSmall);
        // Inside the update: past the difference pass, into the phases.
        if (job->during_update) vTaskDelay(pdMS_TO_TICKS(120));
        volatile uint32_t sink = 0;
        uint64_t bytes = 0;
        size_t at = 0;
        const int64_t t0 = esp_timer_get_time();
        int64_t now = t0;
        while (now - t0 < 300000) {
            switch (job->kind) {
                case MemKind::Cpu: {
                    uint32_t sum = sink;
                    for (int pass = 0; pass < 16; ++pass) {
                        for (size_t i = 0; i < kSmall; ++i) {
                            small2[i] = static_cast<uint8_t>(small[i] + sum);
                            sum += small2[i];
                        }
                    }
                    sink = sum;
                    bytes += 16 * kSmall;
                    break;
                }
                case MemKind::PsramRead: {
                    uint32_t sum = sink;
                    const uint32_t* p = reinterpret_cast<const uint32_t*>(a + at);
                    for (size_t i = 0; i < kUnit / 4; ++i) sum += p[i];
                    sink = sum;
                    bytes += kUnit;
                    break;
                }
                case MemKind::PsramWrite:
                    std::memset(a + at, static_cast<int>(bytes >> 16), kUnit);
                    bytes += kUnit;
                    break;
                case MemKind::PsramCopy:
                    std::memcpy(b + at, a + at, kUnit);
                    bytes += kUnit;
                    break;
                case MemKind::InternalToPsram:
                    for (size_t i = 0; i < kUnit; i += kSmall) std::memcpy(a + at + i, small, kSmall);
                    bytes += kUnit;
                    break;
                case MemKind::PsramToInternal:
                    for (size_t i = 0; i < kUnit; i += kSmall) std::memcpy(small2, a + at + i, kSmall);
                    bytes += kUnit;
                    break;
            }
            at = (at + kUnit) % kBig;
            now = esp_timer_get_time();
        }
        job->mb_per_s = static_cast<double>(bytes) / (static_cast<double>(now - t0) / 1e6) / 1e6;
    }
    heap_caps_free(a);
    heap_caps_free(b);
    heap_caps_free(small);
    heap_caps_free(small2);
    xSemaphoreGive(job->done);
    vTaskDelete(nullptr);
}

double RunMemJob(MemKind kind, bool during_update, int core, SemaphoreHandle_t done) {
    MemJob job;
    job.kind = kind;
    job.during_update = during_update;
    job.done = done;
    if (during_update) PanelPower_On();
    if (xTaskCreatePinnedToCore(MemJobTask, "bench_mem", 4096, &job, 3, nullptr, core) != pdPASS) return 0;
    if (during_update) viewer::ShowFullRefresh(nullptr);
    xSemaphoreTake(done, portMAX_DELAY);
    vTaskDelay(pdMS_TO_TICKS(200)); // the task is gone, the rails are off
    return job.mb_per_s;
}

void MemoryCheck() {
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    if (done == nullptr) return;
    for (int k = 0; k < 6; ++k) {
        const MemKind kind = static_cast<MemKind>(k);
        const double alone1 = RunMemJob(kind, false, 1, done);
        const double alone0 = RunMemJob(kind, false, 0, done);
        const double busy1 = RunMemJob(kind, true, 1, done);
        const double busy0 = RunMemJob(kind, true, 0, done);
        ESP_LOGI(TAG,
                 "mem check %-24s: alone %.1f MB/s (core 1) %.1f (core 0) | during an update %.1f MB/s = %.0f%% (core 1), "
                 "%.1f MB/s = %.0f%% (core 0)",
                 kMemNames[k], alone1, alone0, busy1, alone1 > 0 ? 100.0 * busy1 / alone1 : 0.0, busy0,
                 alone0 > 0 ? 100.0 * busy0 / alone0 : 0.0);
    }
    vSemaphoreDelete(done);
}

// The panel update's line conversion with the marks of lut_s31_fast.h
// (groups of pixels a phase need not read) against the plain loop: the same
// bytes, and the time a line takes, on a whole difference frame in PSRAM as
// in an update.
void ConvertCheck() {
    const int width = epd_width();
    const int height = epd_height();
    const int stride = EPD_LUT_IDLE_BYTES(width);
    uint8_t* frame = static_cast<uint8_t*>(heap_caps_aligned_alloc(64, static_cast<size_t>(width) * height, MALLOC_CAP_SPIRAM));
    uint8_t* want = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, width / 4 + 16, MALLOC_CAP_INTERNAL));
    uint8_t* got = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, width / 4 + 16, MALLOC_CAP_INTERNAL));
    uint8_t* lut = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, 1024, MALLOC_CAP_INTERNAL));
    uint8_t* marks[2] = {static_cast<uint8_t*>(heap_caps_malloc(static_cast<size_t>(stride) * height, MALLOC_CAP_INTERNAL)),
                         static_cast<uint8_t*>(heap_caps_malloc(static_cast<size_t>(stride) * height, MALLOC_CAP_INTERNAL))};
    if (frame == nullptr || want == nullptr || got == nullptr || lut == nullptr || marks[0] == nullptr ||
        marks[1] == nullptr) {
        ESP_LOGE(TAG, "convert check: no memory");
    } else {
        uint32_t seed = 4711;
        auto next = [&seed] {
            seed = seed * 1664525u + 1013904223u;
            return seed >> 8;
        };
        constexpr const char* kFrames[] = {"a page turn (white stays white but for blocks)", "noise", "nothing changes"};
        constexpr const char* kLuts[] = {"no unchanged pixel driven", "white on white left alone", "all driven"};
        int bad = 0;
        for (int f = 0; f < 3; ++f) {
            for (int y = 0; y < height; ++y) {
                uint8_t* row = frame + static_cast<size_t>(y) * width;
                for (int x = 0; x < width; ++x) {
                    if (f == 0) {
                        // Three blocks of changed pixels a line, about a third of it.
                        const bool block = ((x + y * 7) / 140) % 3 == 0;
                        row[x] = block ? static_cast<uint8_t>(next()) : 0xFF;
                    } else if (f == 1) {
                        row[x] = static_cast<uint8_t>(next());
                    } else {
                        row[x] = static_cast<uint8_t>((next() % 16) * 0x11);
                    }
                }
            }
            // The marks, as an update makes them once.
            uint32_t marked[2] = {0, 0};
            const int64_t t_marks = esp_timer_get_time();
            for (int y = 0; y < height; ++y) {
                const uint32_t counts =
                    epd_lut_idle_bits(reinterpret_cast<const uint32_t*>(frame + static_cast<size_t>(y) * width),
                                      static_cast<uint32_t>(width), marks[0] + static_cast<size_t>(y) * stride,
                                      marks[1] + static_cast<size_t>(y) * stride, nullptr);
                marked[0] += counts & 0xFFFFu;
                marked[1] += counts >> 16;
            }
            const int marks_ms = static_cast<int>((esp_timer_get_time() - t_marks) / 1000);
            const uint32_t groups = static_cast<uint32_t>(width / EPD_LUT_IDLE_GROUP) * height;
            for (int k = 0; k < 3; ++k) {
                for (int v = 0; v < 256; ++v) lut[v] = static_cast<uint8_t>(next() & 3);
                for (int g = 0; g < 16; ++g) {
                    if (k == 0) lut[g * 0x11] = 0;
                    if (k == 1) lut[g * 0x11] = static_cast<uint8_t>(g == 15 ? 0 : 1 + next() % 3);
                    if (k == 2) lut[g * 0x11] = static_cast<uint8_t>(1 + next() % 3);
                }
                for (int t = 1; t < 4; ++t) {
                    for (int v = 0; v < 256; ++v) lut[t * 256 + v] = static_cast<uint8_t>(lut[v] << (2 * t));
                }
                const int kind = epd_lut_idle_kind(lut);
                const uint8_t* use = kind == EPD_LUT_IDLE_UNCHANGED ? marks[0] : kind == EPD_LUT_IDLE_WHITE ? marks[1] : nullptr;
                auto idle_of = [&](int y) { return use != nullptr ? use + static_cast<size_t>(y) * stride : nullptr; };
                int differing = 0;
                for (int y = 0; y < height; ++y) {
                    const uint32_t* line = reinterpret_cast<const uint32_t*>(frame + static_cast<size_t>(y) * width);
                    epd_lut_1ppB_1k_s31_reference(line, want, lut, static_cast<uint32_t>(width));
                    epd_lut_1ppB_1k_s31(line, got, lut, static_cast<uint32_t>(width), idle_of(y));
                    differing += std::memcmp(want, got, width / 4) != 0;
                }
                int us[2] = {0, 0};
                for (int fast = 0; fast < 2; ++fast) {
                    int best = 1 << 30;
                    for (int r = 0; r < 3; ++r) {
                        const int64_t t0 = esp_timer_get_time();
                        for (int y = 0; y < height; ++y) {
                            const uint32_t* line = reinterpret_cast<const uint32_t*>(frame + static_cast<size_t>(y) * width);
                            if (fast) {
                                epd_lut_1ppB_1k_s31(line, got, lut, static_cast<uint32_t>(width), idle_of(y));
                            } else {
                                epd_lut_1ppB_1k_s31_reference(line, want, lut, static_cast<uint32_t>(width));
                            }
                        }
                        best = std::min(best, static_cast<int>(esp_timer_get_time() - t0));
                    }
                    us[fast] = best;
                }
                if (differing != 0) ++bad;
                ESP_LOGI(TAG,
                         "convert check %s, table: %s: plain %d.%d us a line, with marks %d.%d us (%d%%), %s | marks: %u%% "
                         "unchanged, %u%% white, made in %d ms",
                         kFrames[f], kLuts[k], us[0] / height, us[0] * 10 / height % 10, us[1] / height,
                         us[1] * 10 / height % 10, us[0] > 0 ? us[1] * 100 / us[0] : 0,
                         differing == 0 ? "same" : "DIFFERENT", static_cast<unsigned>(marked[0] * 100 / groups),
                         static_cast<unsigned>(marked[1] * 100 / groups), marks_ms);
            }
        }
        if (bad != 0) {
            ESP_LOGE(TAG, "convert check: %d case(s) FAILED", bad);
        } else {
            ESP_LOGI(TAG, "convert check: all the same");
        }
    }
    heap_caps_free(frame);
    heap_caps_free(want);
    heap_caps_free(got);
    heap_caps_free(lut);
    heap_caps_free(marks[0]);
    heap_caps_free(marks[1]);
}

// A resize that is cancelled midway, then at once a whole resize of the same
// picture, on a task like the page cache worker: the whole one must come out
// as the reference (C versions, never cancelled). A page came out striped
// once after a settings change had cancelled the page in work, and its
// resize had taken seven times as long.
struct CancelJob {
    const page_image::GrayImage* source = nullptr;
    const page_image::GrayImage* reference = nullptr;
    page_image::Resample method = page_image::Resample::Lanczos;
    int rounds = 0;
    SemaphoreHandle_t done = nullptr;
    volatile bool cancel = false;
    esp_timer_handle_t timer = nullptr;
    int bad = 0;
    int cancelled = 0;
    int slow = 0;
    int usual_ms = 0;
};

void CancelTimer(void* arg) {
    static_cast<CancelJob*>(arg)->cancel = true;
}

bool CopyImage(const page_image::GrayImage& from, page_image::GrayImage& to) {
    if (!to.allocate(from.width(), from.height())) return false;
    std::memcpy(to.pixels(), from.pixels(), static_cast<size_t>(from.width()) * from.height());
    return true;
}

void CancelJobTask(void* arg) {
    auto* job = static_cast<CancelJob*>(arg);
    uint32_t seed = 99;
    for (int round = 0; round < job->rounds; ++round) {
        // A resize cancelled after 5 to 300 ms (somewhere in its two passes).
        seed = seed * 1664525u + 1013904223u;
        const uint64_t after_us = 5000 + (seed >> 8) % 295000;
        page_image::GrayImage work;
        if (!CopyImage(*job->source, work)) break;
        job->cancel = false;
        esp_timer_start_once(job->timer, after_us);
        const bool finished = page_image::fitToBox(work, EPD_LOGICAL_W, EPD_LOGICAL_H, false, job->method, &job->cancel);
        esp_timer_stop(job->timer);
        if (!finished) ++job->cancelled;
        work.release();

        // At once, the whole resize.
        page_image::GrayImage whole;
        if (!CopyImage(*job->source, whole)) break;
        job->cancel = false;
        const int64_t t0 = esp_timer_get_time();
        const bool ok = page_image::fitToBox(whole, EPD_LOGICAL_W, EPD_LOGICAL_H, false, job->method, &job->cancel);
        const int ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
        int differing = -1;
        int first_row = -1;
        int rows_bad = 0;
        if (ok && whole.width() == job->reference->width() && whole.height() == job->reference->height()) {
            differing = 0;
            for (int y = 0; y < whole.height(); ++y) {
                int in_row = 0;
                for (int x = 0; x < whole.width(); ++x) in_row += whole.row(y)[x] != job->reference->row(y)[x];
                if (in_row != 0) {
                    if (first_row < 0) first_row = y;
                    ++rows_bad;
                }
                differing += in_row;
            }
        }
        if (job->usual_ms == 0 && differing == 0) job->usual_ms = ms;
        const bool is_slow = job->usual_ms > 0 && ms > job->usual_ms * 2;
        if (is_slow) ++job->slow;
        if (differing != 0) ++job->bad;
        if (differing != 0 || is_slow) {
            ESP_LOGE(TAG, "cancel check round %d (cancelled after %d ms: %s): whole resize %d ms, %d px differ in %d rows (first row %d)",
                     round, static_cast<int>(after_us / 1000), finished ? "it had finished" : "cancelled", ms, differing,
                     rows_bad, first_row);
        }
    }
    xSemaphoreGive(job->done);
    vTaskDelete(nullptr);
}

void CancelCheck() {
    // A page-sized noise picture, and its resize with the C versions.
    page_image::GrayImage source;
    if (!source.allocate(1280, 1808)) return;
    uint32_t seed = 31337;
    for (int i = 0; i < 1280 * 1808; ++i) {
        seed = seed * 1664525u + 1013904223u;
        source.pixels()[i] = static_cast<uint8_t>(seed >> 24);
    }
    constexpr page_image::Resample kMethods[] = {page_image::Resample::Lanczos, page_image::Resample::AreaParallel};
    constexpr const char* kNames[] = {"lanczos", "area"};
    for (int m = 0; m < 2; ++m) {
        page_image::GrayImage reference;
        if (!CopyImage(source, reference)) return;
        g_simd_disable = 1;
        const bool ok = page_image::fitToBox(reference, EPD_LOGICAL_W, EPD_LOGICAL_H, false, kMethods[m], nullptr);
        g_simd_disable = 0;
        if (!ok) return;
        CancelJob job;
        job.source = &source;
        job.reference = &reference;
        job.method = kMethods[m];
        job.rounds = 40;
        job.done = xSemaphoreCreateBinary();
        esp_timer_create_args_t args = {};
        args.callback = &CancelTimer;
        args.arg = &job;
        args.name = "bench_cancel";
        if (job.done == nullptr || esp_timer_create(&args, &job.timer) != ESP_OK) return;
        if (xTaskCreatePinnedToCore(CancelJobTask, "bench_cancel", 24 * 1024, &job, 3, nullptr, 1) == pdPASS) {
            xSemaphoreTake(job.done, portMAX_DELAY);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_timer_delete(job.timer);
        vSemaphoreDelete(job.done);
        if (job.bad != 0 || job.slow != 0) {
            ESP_LOGE(TAG, "cancel check %s: %d rounds (%d cancelled midway), %d WRONG, %d slow (usual %d ms)", kNames[m],
                     job.rounds, job.cancelled, job.bad, job.slow, job.usual_ms);
        } else {
            ESP_LOGI(TAG, "cancel check %s: %d rounds (%d cancelled midway), all the same as C, about %d ms", kNames[m],
                     job.rounds, job.cancelled, job.usual_ms);
        }
    }
}

void QuickBench(const std::vector<std::string>& books) {
    ESP_LOGI(TAG, "quick bench: %d books", static_cast<int>(books.size()));
    MarginCheck(books);
    PackedCheck(books);
    ConvertCheck();
    CancelCheck();
    SimdCheck();
    TrimCheck(books);
    if (false) {
        // Measured 2026-11-22 (docs/development-ja.md 2.1); about two minutes of whole-screen updates.
        ExtractCheck(books);
        MemoryCheck();
    }
    if (books.empty()) return;
    SdReadSpeed(books[0]);
    DecodeCheck(books[0]);
    esp_log_level_set("epdiy", ESP_LOG_INFO); // diff / draw / buffer update times
    // Page turns as with a bezel key (rails up at touch down, a vibration
    // pulse, the turn at touch up), one about every 0.5 s with the page store
    // off, so the worker prepares pages while the panel draws. Round 1 with
    // the software JPEG decoder, round 2 with the hardware one.
    const auto kJpeg = device_settings::Setting::JpegDecoder;
    const uint8_t jpeg_setting = device_settings::Get(kJpeg);
    viewer::page_store::SetEnabled(false);
    for (int round = 1; round <= 2; ++round) {
        device_settings::Set(kJpeg, round == 2 ? 1 : 0); // not saved
        const std::string& book = books[0];
        ESP_LOGI(TAG, "turn round %d (store off, %s JPEG): %s", round, round == 2 ? "hardware" : "software",
                 book.c_str());
        if (!viewer::ReaderOpen(book.c_str())) {
            ESP_LOGE(TAG, "open failed");
            continue;
        }
        const TaskTimes before = SnapshotTasks();
        const int failures_before = viewer::g_update_failures;
        constexpr int kTurns = 60;
        for (int i = 0; i < kTurns; ++i) {
            PanelPower_Warm();
            MetalioVibe_Pulse();
            vTaskDelay(pdMS_TO_TICKS(120));
            viewer::ReaderTurn(round == 2 ? -1 : +1); // forth, then back in the book
            vTaskDelay(pdMS_TO_TICKS(300));
        }
        LogTaskTimes(before, SnapshotTasks());
        ESP_LOGI(TAG, "round %d: %d turns, %d panel update failures", round, kTurns,
                 viewer::g_update_failures - failures_before);
        vTaskDelay(pdMS_TO_TICKS(2000));
        viewer::ReaderClose();
    }
    device_settings::Set(kJpeg, jpeg_setting);
    viewer::page_store::SetEnabled(true);
    esp_log_level_set("epdiy", ESP_LOG_WARN);
    ESP_LOGI(TAG, "quick bench done");
}

void Bench_Run() {
#if CIP_BENCH == 2
    {
        std::vector<std::string> books;
        CollectBooks(shelf::kRoot, &books, 0);
        QuickBench(books);
        return;
    }
#endif
    std::vector<std::string> books;
    CollectBooks(shelf::kRoot, &books, 0);
    const size_t bytes = viewer::FrameBytes();
    uint8_t* reference = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    uint8_t* frame = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    if (reference == nullptr || frame == nullptr) {
        ESP_LOGE(TAG, "no memory");
        heap_caps_free(reference);
        heap_caps_free(frame);
        return;
    }
    ESP_LOGI(TAG, "start: %d books", static_cast<int>(books.size()));
    for (const BenchJpeg& j : kBenchJpegs) CompareHwJpeg(j.name, j.data, j.size);
    for (const std::string& path : books) {
        viewer::CbzBook book;
        if (!book.Open(path.c_str())) continue;
        for (int page = 0; page < kPages && page < book.PageCount(); ++page) {
            uint8_t* data = nullptr;
            size_t size = 0;
            char name[128] = "";
            if (!book.Extract(page, &data, &size, name, sizeof(name))) continue;
            ESP_LOGI(TAG, "%s | %s (%u B)", path.c_str(), name, static_cast<unsigned>(size));
            CompareHwJpeg("page", data, size);
            for (const Mode& mode : kModes) {
                viewer::ViewSettings settings;
                settings.resample = mode.resample;
                settings.ppa = mode.ppa;
                settings.hw_jpeg = mode.hw_jpeg;
                settings.tone.dither = mode.dither;
                viewer::ViewStats st;
                uint8_t* out = &mode == &kModes[0] ? reference : frame;
                const int64_t t0 = esp_timer_get_time();
                const bool ok = viewer::RenderImage(data, size, settings, out, &st, nullptr);
                const int total_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
                int differing = 0;
                double mean = 0;
                int largest = 0;
                if (ok && out != reference) Compare(reference, out, bytes, &differing, &mean, &largest);
                ESP_LOGI(TAG,
                         "  %-13s %s total %4d ms: decode %4d%s resize %4d (ppa %d%s) quantize %3d layout %3d | "
                         "%dx%d -> %dx%d | diff px %d mean %.3f max %d",
                         mode.name, ok ? "ok  " : "FAIL", total_ms, st.decode_ms, st.hw_decoded ? " hw" : "   ",
                         st.resize_ms, st.ppa_ms, st.ppa_used ? " used" : "", st.quantize_ms, st.blit_ms,
                         st.decoded_w, st.decoded_h, st.shown_w, st.shown_h, differing, mean, largest);
                if (mode.resample == page_image::Resample::Lanczos) {
                    ESP_LOGI(TAG, "    lanczos passes: first %u us, second %u us",
                             static_cast<unsigned>(page_image::g_lanczosPassUs[0]),
                             static_cast<unsigned>(page_image::g_lanczosPassUs[1]));
                }
            }
            std::free(data);
        }
        book.Close();
    }
    heap_caps_free(reference);
    heap_caps_free(frame);
    ESP_LOGI(TAG, "pipeline done");

    // Page store and refresh under load. Round 1 starts with nothing stored
    // and turns pages at once, so the worker prepares (and stores) the next
    // pages while the panel refreshes; round 2 opens the book again and
    // turns over the stored pages. The reader log has the times.
    if (!books.empty()) {
        viewer::page_store::DeleteAll();
        for (int round = 1; round <= 2; ++round) {
            ESP_LOGI(TAG, "store round %d: %s", round, books[0].c_str());
            if (!viewer::ReaderOpen(books[0].c_str())) break;
            for (int i = 0; i < 5; ++i) viewer::ReaderTurn(+1);
            for (int i = 0; i < 5; ++i) viewer::ReaderTurn(-1);
            vTaskDelay(pdMS_TO_TICKS(3000)); // let the worker finish storing
            viewer::ReaderClose();
        }
    }
    ESP_LOGI(TAG, "done");
}

#else

void Bench_Run() {}

#endif
