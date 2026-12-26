/**
 * @file comic_reader.cc
 * @brief First-CBZ reader used to check the image pipeline on the device.
 */

#include "comic_reader.h"

#include "canvas.h"
#include "cbz_book.h"
#include "device_settings.h"
#include "metalio_epd.h"
#include "metalio_sd.h"
#include "page_cache.h"
#include "page_store.h"
#include "panel_power.h"
#include "progress_path.h"
#include "reading_settings.h"
#include "page_view.h"
#include "spread_turn.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_rom_crc.h>
#include <epdiy.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace viewer {

namespace {

constexpr const char* TAG = "reader";

CbzBook s_book;
int s_page = 0;
// 見開きの分割 (docs/page-pipeline-ja.md): the screen of
// s_page on the panel (1 = the second half of a split image), and whether
// s_page's image is split. Page numbers stay one per image.
int s_half = 0;
bool s_page_split = false;
char s_progress_path[96] = {};  // READER_DATA_DIR/books/<x>/<hash>.bin of the open book (progress_path.h)
int s_save_ms = -1;             // the last ReaderSaveProgress()'s time (the page's log line), -1: none
// The open book ("" when none). Kept whole whatever its length: the resume,
// the return to the bookshelf and the status bar use it.
std::string s_book_path;
ViewSettings s_settings;

bool IsCbz(const char* name) {
    const size_t len = std::strlen(name);
    return len > 4 && name[0] != '.' && strcasecmp(name + len - 4, ".cbz") == 0;
}

// First CBZ in `dir` (natural order). Returns false when none or no dir.
bool FirstCbzIn(const char* dir, char* out, int out_size) {
    DIR* d = opendir(dir);
    if (d == nullptr) return false;
    char best[256] = {};
    while (dirent* e = readdir(d)) {
        if (e->d_type == DT_DIR || !IsCbz(e->d_name)) continue;
        if (best[0] == '\0' || NaturalLess(e->d_name, best)) {
            std::snprintf(best, sizeof(best), "%s", e->d_name);
        }
    }
    closedir(d);
    if (best[0] == '\0') return false;
    // A path that does not fit is no book (not a cut path to a wrong file).
    const int n = std::snprintf(out, out_size, "%s/%s", dir, best);
    return n > 0 && n < out_size;
}

// Longest wait for the worker to prepare a page that was not ready
// (a large progressive JPEG can take a few seconds).
constexpr int kTakeTimeoutMs = 30000;

constexpr const char* kSettingsFile = READER_DATA_DIR "/settings.bin";
constexpr const char* kBooksDir = READER_DATA_DIR "/books";

// Per-book file: "CIPB", version, page (u32 LE), page count (u32 LE), then
// the reading_settings override block (ComInkOS keeps the same pair in its
// progress.bin). Version 2 puts the half (u8: 1 = the second
// half of a split image) between the page count and the block; version 1
// files are read as the first half.
constexpr char kProgressMagic[4] = {'C', 'I', 'P', 'B'};
constexpr uint8_t kProgressVersion = 2;
constexpr uint8_t kProgressVersion1 = 1;
constexpr size_t kProgressHeader1 = 4 + 1 + 4 + 4;
constexpr size_t kProgressHeader = kProgressHeader1 + 1;

// The header size of a progress file's version; 0 when unknown.
size_t ProgressHeaderOf(uint8_t version) {
    return version == kProgressVersion ? kProgressHeader : version == kProgressVersion1 ? kProgressHeader1 : 0;
}

void PutU32(uint8_t* out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out[i] = static_cast<uint8_t>(v >> (8 * i));
}

uint32_t GetU32(const uint8_t* in) {
    return in[0] | (in[1] << 8) | (in[2] << 16) | (static_cast<uint32_t>(in[3]) << 24);
}

// In one of 16 folders by the hash's first digit (// docs/storage-ja.md 2.3; progress_path.h). The flat files of
// before are not read (the places they kept are left behind) and are deleted once by ReaderPruneOldPlaces().
void ProgressPathFor(const char* book_path, char* out, size_t size) {
    progress_path::PathFor(kBooksDir, book_path, out, size);
}

// Load the open book's progress: returns the saved page (0 when none) and
// sets its overrides (cleared when none); `half` the saved half (0 when none).
int LoadProgress(int* half) {
    *half = 0;
    reading_settings::ClearOverrides();
    // A save removes the file and then renames its ".tmp" into place (FAT
    // does not rename over a file). Cut between the two (the battery ran
    // out), only the finished ".tmp" is left: read that one.
    char tmp[sizeof(s_progress_path) + 4];
    std::snprintf(tmp, sizeof(tmp), "%s.tmp", s_progress_path);
    FILE* f = std::fopen(s_progress_path, "rb");
    const bool from_tmp = f == nullptr;
    if (from_tmp) f = std::fopen(tmp, "rb");
    if (f == nullptr) return 0;
    uint8_t data[kProgressHeader + reading_settings::kBlockSize + 16] = {};
    const size_t n = std::fread(data, 1, sizeof(data), f);
    std::fclose(f);
    const size_t header = n >= 5 ? ProgressHeaderOf(data[4]) : 0;
    if (header == 0 || n < header || std::memcmp(data, kProgressMagic, 4) != 0) return 0;
    if (from_tmp) {
        const bool moved = std::rename(tmp, s_progress_path) == 0;
        ESP_LOGW(TAG, "progress read from %s (a save was cut short)%s", tmp, moved ? "; moved into place" : "");
    }
    reading_settings::ReadBlock(data + header, n - header);
    const uint32_t page = GetU32(data + 5);
    if (page >= static_cast<uint32_t>(s_book.PageCount())) return 0;
    if (header == kProgressHeader && data[kProgressHeader1] == 1) *half = 1;
    return static_cast<int>(page);
}

// Image processing settings from the reading settings.
ViewSettings BuildViewSettings() {
    using reading_settings::Field;
    using reading_settings::Get;
    ViewSettings v;
    // コントラスト and 白の調整 are no longer offered (ToneSettings' "none").
    v.tone.contrast = 0;
    v.tone.white = 0;
    v.tone.autoTone = Get(Field::ImageTone);
    v.tone.darken = Get(Field::ImageDarken);
    switch (Get(Field::ImageDither)) {
        case 1: v.tone.dither = page_image::ToneSettings::Dither::FloydSteinberg; break;
        case 2: v.tone.dither = page_image::ToneSettings::Dither::Atkinson; break;
        default: v.tone.dither = page_image::ToneSettings::Dither::None; break;
    }
    switch (Get(Field::ImageResize)) {
        case 1: // PPA, then the last few percent with the area average on both cores
            v.ppa = true;
            v.resample = page_image::Resample::AreaParallel;
            break;
        case 2: v.resample = page_image::Resample::Lanczos; break;
        default: v.resample = page_image::Resample::AreaParallel; break;
    }
    v.hw_jpeg = device_settings::Get(device_settings::Setting::JpegDecoder) == 1;
    switch (Get(Field::ImagePosition)) {
        case 1: v.position = page_image::VerticalAlign::Top; break;
        case 2: v.position = page_image::VerticalAlign::Bottom; break;
        default: v.position = page_image::VerticalAlign::Center; break;
    }
    v.trim = Get(Field::ImageTrim) == 1;
    v.split = Get(Field::ImageSplit);
    v.gray8 = Get(Field::Waveform) == 2; // pages in 8 steps for the 8-gray waveform
    switch (Get(Field::ImageSharpen)) {
        case 1: v.sharpen = page_image::Sharpen::Light; break;
        case 2: v.sharpen = page_image::Sharpen::Strong; break;
        default: v.sharpen = page_image::Sharpen::None; break;
    }
    return v;
}

// The effective settings offered, on one line ("*": the book's own value),
// and the JPEG decoder from device.txt.
void FormatSettings(char* line, size_t size) {
    using reading_settings::Field;
    int n = 0;
    line[0] = '\0';
    auto add = [&](Field field) {
        if (n >= static_cast<int>(size)) return;
        n += std::snprintf(line + n, size - n, "%s%s=%s%s", n ? " " : "", reading_settings::FieldLabel(field),
                           reading_settings::ValueLabel(field, reading_settings::Get(field)),
                           reading_settings::IsOverridden(field) ? "*" : "");
    };
    for (Field field : reading_settings::kImageFields) add(field);
    for (Field field : reading_settings::kScreenFields) add(field);
    for (Field field : reading_settings::kPageFields) add(field);
    if (n < static_cast<int>(size)) {
        const auto jpeg = device_settings::Setting::JpegDecoder;
        std::snprintf(line + n, size - n, " %s=%s", device_settings::Label(jpeg),
                      device_settings::ValueLabel(jpeg, device_settings::Get(jpeg)));
    }
}

void LogSettings(const char* what) {
    char line[320];
    FormatSettings(line, sizeof(line));
    ESP_LOGI(TAG, "settings %s: %s", what, line);
}

// How the page on screen was made, for a screenshot's note (ReaderPageNote()).
char s_page_note[768] = "";

// How the page last taken was made (ReaderLastMade()).
const char* s_last_made = "";

// Pages shown with GL16 since the last GC16 (ghosting clean-up interval).
int s_since_clean = 0;

ReaderOverlay s_overlay = nullptr;
ReaderStatusDrawer s_status = nullptr;

// GC16 or GL16 for the next page from the reading settings.
Refresh NextRefresh() {
    using reading_settings::Field;
    static constexpr int kEvery[] = {1, 5, 10, 20, 0}; // CleanEvery values; 0 = never
    const int every = kEvery[reading_settings::Get(Field::CleanEvery)];
    if (every == 1 || (every > 0 && s_since_clean + 1 >= every)) return Refresh::Gc16;
    return Refresh::Gl16;
}

WaveformSet CurrentWaveforms() {
    switch (reading_settings::Get(reading_settings::Field::Waveform)) {
        case 1: return WaveformSet::Trimmed;
        case 2: return WaveformSet::Gray8;
        case 3: return WaveformSet::Strong; // pages as the standard one's (16 steps)
        default: return WaveformSet::Full;
    }
}

// Pages of the open book that were made once more after they failed: one
// more try each per opening, so a passing failure (memory, a hardware JPEG
// time-out) heals and a broken page is not made over and over.
std::vector<int> s_retried;
// The page on screen is the "cannot be shown" one (DrawUnavailable()).
bool s_unavailable = false;

// Before waiting for page `index`: a page that failed earlier (read ahead)
// gets its one more try now that the reader comes to it.
void RetryOnce(int index) {
    if (page_cache::Look(index) != page_cache::PageState::Failed ||
        std::find(s_retried.begin(), s_retried.end(), index) != s_retried.end()) {
        return;
    }
    s_retried.push_back(index);
    if (page_cache::Retry(index)) ESP_LOGI(TAG, "page %d failed before: making it once more", index + 1);
}

// page_cache::Take() for the main task, which cannot run PanelPower_Tick()
// while it waits here. A touch switched the panel's rails on ahead; left on
// over a still image, the ink drifts. The same rule as in the main loop: a
// page that comes within the warm time is shown on those rails, and
// PanelPower_Tick() switches them off when it does not (PANEL_POWER_WARM_MS
// after they went on; at the latest that long after the wait began). The
// rest of the wait is with the rails off; PanelPower_On() then keeps them
// off for PANEL_POWER_MIN_OFF_MS. `was_ready`: prepared at the first look.
bool TakeWaiting(int index, uint8_t* dest, page_cache::PageInfo* info, bool* was_ready, int timeout_ms,
                 int half = 0) {
    const int64_t t0 = esp_timer_get_time();
    const bool first_ready = page_cache::Look(index, half) == page_cache::PageState::Ready;
    const int64_t warm_until = t0 + static_cast<int64_t>(std::min(timeout_ms, PANEL_POWER_WARM_MS)) * 1000;
    while (PanelPower_IsOn() && page_cache::Look(index, half) == page_cache::PageState::Pending &&
           esp_timer_get_time() < warm_until) {
        vTaskDelay(pdMS_TO_TICKS(10));
        PanelPower_Tick();
    }
    if (page_cache::Look(index, half) == page_cache::PageState::Pending) PanelPower_Off();
    const int left_ms = timeout_ms - static_cast<int>((esp_timer_get_time() - t0) / 1000);
    const bool taken = page_cache::Take(index, dest, info, nullptr, std::max(left_ms, 0), half);
    if (was_ready != nullptr) *was_ready = taken && first_ready;
    return taken;
}

// A plain page in place of one that cannot be made.
void DrawUnavailable(uint8_t* fb, int index) {
    ui::Canvas canvas(fb, epd_width(), epd_height());
    canvas.Fill(15);
    char number[32];
    std::snprintf(number, sizeof(number), "%d / %d", index + 1, s_book.PageCount());
    const int w = canvas.Width();
    const int mid = canvas.Height() / 2;
    canvas.DrawTextIn(ui::Rect{0, mid - 60, w, 56}, "このページは表示できません", 0);
    canvas.DrawTextIn(ui::Rect{0, mid + 4, w, 56}, number, 6);
}

// The half of a split image ShowPage() is asked for: the first, the second,
// or the last one the image has (a turn back onto it).
constexpr int kFirstHalf = 0;
constexpr int kSecondHalf = 1;
constexpr int kLastHalf = -1;

// How the page on screen was made, kept for a screenshot's note
// (ReaderPageNote()): the settings, then where the page came from.
void NotePage(int index, int shown_half, bool taken, const page_cache::PageInfo& info) {
    char line[320];
    FormatSettings(line, sizeof(line));
    const ViewStats& ns = info.stats;
    int n = std::snprintf(s_page_note, sizeof(s_page_note), "book: %s\npage: %d/%d%s %s\nsettings: %s\n",
                          s_book_path.c_str(), index + 1, s_book.PageCount(),
                          !s_page_split ? "" : shown_half == kSecondHalf ? " (second half)" : " (first half)",
                          info.name, line);
    if (n < 0 || n >= static_cast<int>(sizeof(s_page_note))) n = static_cast<int>(sizeof(s_page_note)) - 1;
    if (!taken) {
        std::snprintf(s_page_note + n, sizeof(s_page_note) - n, "made: unavailable\n");
    } else if (info.stored) {
        std::snprintf(s_page_note + n, sizeof(s_page_note) - n,
                      "made: read from the page store (not decoded now)\n");
    } else {
        std::snprintf(s_page_note + n, sizeof(s_page_note) - n,
                      "made: %u B, src %dx%d 1/%d%s%s -> decoded %dx%d -> shown %dx%d%s, jpeg %s, ppa %s, "
                      "black %d white %d\n",
                      static_cast<unsigned>(info.bytes), ns.decode.sourceWidth, ns.decode.sourceHeight,
                      ns.decode.jpegScale, ns.decode.progressive ? " progressive" : "",
                      ns.decode.coarse ? " coarse" : "", ns.decoded_w, ns.decoded_h, ns.shown_w, ns.shown_h,
                      ns.landscape ? " landscape" : "", JpegPathName(ns), ns.ppa_used ? "used" : "not used", ns.black,
                      ns.white);
    }
}

// Show page `index` and make it the current one. A page that cannot be made
// (or does not come within kTakeTimeoutMs) is shown as a plain page saying
// so, and is the current page all the same: the next turn moves on from it.
// `half` (見開きの分割): which screen of a split image; an image that is not
// split has only the first. Returns whether the panel shows the page (or
// that plain page) now.
bool ShowPage(int index, bool force_clean = false, int half = kFirstHalf) {
    const int64_t t0 = esp_timer_get_time();
    page_cache::SetCurrent(index);
    RetryOnce(index);
    page_cache::PageInfo info;
    bool was_ready = false;
    uint8_t* fb = epd_hl_get_framebuffer(MetalioEpd_Hl());
    const bool taken = TakeWaiting(index, fb, &info, &was_ready, kTakeTimeoutMs);
    // The second half: made with the first, so there by now. Without split
    // (or an image that is not wide) the first half is the page.
    int shown_half = kFirstHalf;
    if (taken && info.split && half != kFirstHalf) {
        page_cache::PageInfo second_info;
        if (TakeWaiting(index, fb, &second_info, nullptr, kTakeTimeoutMs, kSecondHalf)) shown_half = kSecondHalf;
    }
    if (!taken) {
        ESP_LOGE(TAG, "page %d/%d (%s) %s: shown as unavailable", index + 1, s_book.PageCount(),
                 info.name[0] ? info.name : "?",
                 page_cache::Look(index) == page_cache::PageState::Failed ? "failed" : "did not come in time");
        DrawUnavailable(fb, index);
    }
    s_unavailable = !taken;
    const int wait_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
    if (s_status != nullptr) s_status(fb, index, s_book.PageCount(), s_book_path.c_str());
    if (s_overlay != nullptr) s_overlay(fb);
    int update_ms = 0;
    const Refresh refresh = force_clean ? Refresh::Gc16 : NextRefresh();
    const WaveformSet waveforms = CurrentWaveforms();
    const bool ok = ShowFrame(nullptr, &update_ms, refresh, waveforms);
    s_since_clean = refresh == Refresh::Gc16 ? 0 : s_since_clean + 1;
    const bool moved = s_page != index || s_half != shown_half;
    s_page = index;
    s_half = shown_half;
    s_page_split = taken && info.split;
    // The page is on screen; keep the place (a small SD write, not flash).
    if (moved && !ReaderSaveProgress()) ESP_LOGW(TAG, "cannot save progress");
    // " save N ms" on the page's line when the place was written for it.
    char save_note[24] = "";
    if (moved && s_save_ms >= 0) std::snprintf(save_note, sizeof(save_note), " save %d ms", s_save_ms);
    NotePage(index, shown_half, taken, info);
    if (!taken) return ok;
    if (info.stored) {
        ESP_LOGI(TAG, "page %d/%d%s stored | %s wait %d + %s/%s %d ms (power on %d)%s (read in %d ms) | ready %d/%d",
                 index + 1, s_book.PageCount(), !s_page_split ? "" : shown_half == kSecondHalf ? "b" : "a",
                 was_ready ? "cached" : "loaded", wait_ms, RefreshName(refresh),
                 WaveformSetName(waveforms), update_ms, LastPowerOnMs(), save_note, info.store_ms,
                 page_cache::ReadyCount(), page_cache::kSlots);
        return ok;
    }
    const ViewStats& st = info.stats;
    char ppa_note[24] = "";
    if (st.ppa_used) std::snprintf(ppa_note, sizeof(ppa_note), " (ppa %d)", st.ppa_ms);
    ESP_LOGI(TAG,
             "page %d/%d%s %s %u B: src %dx%d 1/%d%s -> %dx%d -> %dx%d | %s wait %d + %s/%s %d ms (power on %d)%s "
             "(prepared in: extract %d decode %d%s resize %d%s quantize %d layout %d ms) | ready %d/%d | "
             "psram free %u KB",
             index + 1, s_book.PageCount(), !s_page_split ? "" : shown_half == kSecondHalf ? "b" : "a", info.name,
             static_cast<unsigned>(info.bytes),
             st.decode.sourceWidth, st.decode.sourceHeight, st.decode.jpegScale,
             st.decode.progressive ? " prog" : "", st.decoded_w, st.decoded_h, st.shown_w, st.shown_h,
             was_ready ? "cached" : "loaded", wait_ms, RefreshName(refresh), WaveformSetName(waveforms),
             update_ms, LastPowerOnMs(), save_note, info.extract_ms, st.decode_ms, st.hw_decoded ? " (hw)" : "",
             st.resize_ms, ppa_note, st.quantize_ms, st.blit_ms, page_cache::ReadyCount(), page_cache::kSlots,
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    return ok;
}

} // namespace

const char* ReaderPageNote() {
    return s_page_note;
}

bool FindFirstCbz(char* out, int out_size) {
    if (!MetalioSd_Ok()) return false;
    return FirstCbzIn(METALIO_SD_MOUNT_POINT "/comics", out, out_size) ||
           FirstCbzIn(METALIO_SD_MOUNT_POINT, out, out_size);
}

namespace {

// ReaderOpen() up to its first page: the archive, the saved place and the
// book's own settings, the page store, the read-ahead around the page.
// `half`: the saved half.
bool OpenBookFiles(const char* path, int* half) {
    if (!ReaderClose()) return false; // the book before this one is still in use
    if (!s_book.Open(path)) return false;
    ProgressPathFor(path, s_progress_path, sizeof(s_progress_path));
    s_book_path = path;
    *half = kFirstHalf;
    const int64_t t_place = esp_timer_get_time();
    s_page = LoadProgress(half);
    const int place_ms = static_cast<int>((esp_timer_get_time() - t_place) / 1000);
    s_half = 0;
    s_page_split = false;
    s_save_ms = -1;
    if (s_page > 0 || *half != kFirstHalf || reading_settings::HasOverrides()) {
        ESP_LOGI(TAG, "resume at page %d%s%s (place read in %d ms)", s_page + 1,
                 *half != kFirstHalf ? " (second half)" : "",
                 reading_settings::HasOverrides() ? " with its own settings" : "", place_ms);
    } else {
        ESP_LOGI(TAG, "no saved place (looked in %d ms)", place_ms);
    }
    s_settings = BuildViewSettings();
    page_store::Open(path, s_book.PageCount(), s_settings);
    if (!page_cache::Start(&s_book, s_book.PageCount(), s_settings, s_page)) {
        page_store::Close();
        s_book.Close();
        s_progress_path[0] = '\0';
        s_book_path.clear();
        return false;
    }
    return true;
}

} // namespace

bool ReaderOpen(const char* path) {
    int half = kFirstHalf;
    if (!OpenBookFiles(path, &half)) return false;
    return ShowPage(s_page, /*force_clean=*/true, half); // whatever was on screen goes
}

bool ReaderOpenQuiet(const char* path, uint8_t* work, QuietOpen* result) {
    *result = QuietOpen{};
    const int64_t t0 = esp_timer_get_time();
    int half = kFirstHalf;
    if (!OpenBookFiles(path, &half)) return false;
    result->page = s_page;
    page_cache::SetCurrent(s_page);
    RetryOnce(s_page);
    page_cache::PageInfo info;
    bool was_ready = false;
    result->taken = TakeWaiting(s_page, work, &info, &was_ready, kTakeTimeoutMs);
    int shown_half = kFirstHalf;
    if (result->taken && info.split && half != kFirstHalf) {
        page_cache::PageInfo second_info;
        result->taken = TakeWaiting(s_page, work, &second_info, nullptr, kTakeTimeoutMs, kSecondHalf);
        shown_half = kSecondHalf;
    }
    result->half = shown_half;
    result->split = result->taken && info.split;
    if (result->taken) result->crc = esp_rom_crc32_le(0, work, static_cast<uint32_t>(FrameBytes()));
    // As ShowPage() leaves it, for the page the caller has on the panel (a
    // full GC16): when the frame differs, the caller redraws (ReaderRedraw()).
    s_half = shown_half;
    s_page_split = result->split;
    s_unavailable = false;
    s_since_clean = 0;
    s_last_made = result->taken ? info.made : "";
    NotePage(s_page, shown_half, result->taken, info);
    ESP_LOGI(TAG, "page %d/%d%s opened without an update: %s%s in %d ms", s_page + 1, s_book.PageCount(),
             !s_page_split ? "" : shown_half == kSecondHalf ? "b" : "a",
             result->taken ? (info.stored ? "stored" : "made") : "not taken",
             was_ready ? " (cached)" : "", static_cast<int>((esp_timer_get_time() - t0) / 1000));
    return true;
}

bool ReaderKeepPage(uint8_t* dest, int timeout_ms) {
    if (!s_book.IsOpen() || s_unavailable) return false;
    page_cache::SetCurrent(s_page);
    page_cache::PageInfo info;
    if (!TakeWaiting(s_page, dest, &info, nullptr, timeout_ms, s_half)) return false;
    return s_half == kFirstHalf || info.split;
}

int ReaderHalf() {
    return s_half;
}

bool ReaderPageSplit() {
    return s_page_split;
}

WaveformSet ReaderWaveforms() {
    return CurrentWaveforms();
}

bool ReaderClose() {
    // The worker reads the archive: stop it before the file is closed. When
    // it does not end in time it is still inside the archive and the store:
    // nothing is closed or freed under it, and the book stays open as it is
    // (the caller may call again; the worker ends after its page).
    if (!page_cache::Stop()) {
        ESP_LOGE(TAG, "book not closed: the page worker is still busy");
        return false;
    }
    page_store::Close(); // after the worker, its only other user
    s_book.Close();
    s_retried.clear();
    s_unavailable = false;
    s_page = 0;
    s_half = 0;
    s_page_split = false;
    s_progress_path[0] = '\0';
    s_book_path.clear();
    s_overlay = nullptr; // the page slider belonged to this book
    // The next book (or none) starts from the global settings.
    reading_settings::ClearOverrides();
    return true;
}

bool ReaderReadProgress(const char* book_path, int* page, int* page_count) {
    char path[96];
    ProgressPathFor(book_path, path, sizeof(path));
    FILE* f = std::fopen(path, "rb");
    if (f == nullptr) {
        // Only the ".tmp" of a cut-off save (see LoadProgress(), which moves
        // it into place when the book opens).
        char tmp[sizeof(path) + 4];
        std::snprintf(tmp, sizeof(tmp), "%s.tmp", path);
        f = std::fopen(tmp, "rb");
    }
    if (f == nullptr) return false;
    uint8_t data[kProgressHeader];
    const size_t n = std::fread(data, 1, sizeof(data), f);
    std::fclose(f);
    const size_t header = n >= 5 ? ProgressHeaderOf(data[4]) : 0;
    if (header == 0 || n < header || std::memcmp(data, kProgressMagic, 4) != 0) return false;
    *page = static_cast<int>(GetU32(data + 5));
    *page_count = static_cast<int>(GetU32(data + 9));
    return true;
}

const char* ReaderBookPath() {
    return s_book_path.c_str();
}

bool ReaderSaveProgress() {
    if (!s_book.IsOpen() || s_progress_path[0] == '\0') return false;
    const int64_t t0 = esp_timer_get_time();
    if (!ReaderEnsureDataDir()) return false;
    struct stat st;
    if (stat(kBooksDir, &st) != 0 && mkdir(kBooksDir, 0775) != 0) return false;
    char folder[sizeof(s_progress_path)];
    progress_path::FolderFor(kBooksDir, s_book_path.c_str(), folder, sizeof(folder));
    if (stat(folder, &st) != 0 && mkdir(folder, 0775) != 0) return false;
    uint8_t data[kProgressHeader + reading_settings::kBlockSize];
    std::memcpy(data, kProgressMagic, 4);
    data[4] = kProgressVersion;
    PutU32(data + 5, static_cast<uint32_t>(s_page));
    PutU32(data + 9, static_cast<uint32_t>(s_book.PageCount()));
    data[kProgressHeader1] = static_cast<uint8_t>(s_half);
    reading_settings::WriteBlock(data + kProgressHeader);
    char tmp[sizeof(s_progress_path) + 4];
    std::snprintf(tmp, sizeof(tmp), "%s.tmp", s_progress_path);
    FILE* f = std::fopen(tmp, "wb");
    if (f == nullptr) return false;
    const bool written = std::fwrite(data, 1, sizeof(data), f) == sizeof(data);
    const bool closed = std::fclose(f) == 0;
    if (!written || !closed) {
        std::remove(tmp);
        return false;
    }
    std::remove(s_progress_path);
    const bool ok = std::rename(tmp, s_progress_path) == 0;
    s_save_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
    return ok;
}

bool ReaderPruneOldPlaces(const volatile bool* cancel) {
    if (progress_path::FlatPruned(kBooksDir)) return true;
    const int64_t t0 = esp_timer_get_time();
    int removed = 0;
    int failed = 0;
    const bool done = progress_path::PruneFlat(kBooksDir, cancel, &removed, &failed);
    ESP_LOGI(TAG, "places of before (books/ flat): %d removed, %d not removed%s (%lld ms)", removed, failed,
             done ? "; done" : "; the rest later", static_cast<long long>((esp_timer_get_time() - t0) / 1000));
    return done;
}

bool ReaderIsOpen() {
    return s_book.IsOpen();
}

bool ReaderTurn(int delta) {
    if (!s_book.IsOpen()) return false;
    // 見開きの分割: within a split image first (docs/page-pipeline-ja.md).
    const TurnTarget target = NextScreen(s_page, s_half, s_page_split, delta, s_book.PageCount());
    if (target.page == s_page && target.half == s_half) {
        ESP_LOGI(TAG, "%s of book", delta < 0 ? "start" : "end");
        return false;
    }
    // Back onto the image before: its last half when it is split (known
    // once its first half is made, usually already by the read-ahead).
    const bool back_onto = target.page != s_page && delta < 0 && SplitsSpreads(s_settings.split);
    return ShowPage(target.page, false, back_onto ? kLastHalf : target.half);
}

bool ReaderJump(int index) {
    if (!s_book.IsOpen()) return false;
    index = std::clamp(index, 0, s_book.PageCount() - 1);
    if (index == s_page) return true;
    ESP_LOGI(TAG, "jump %d -> %d", s_page + 1, index + 1);
    return ShowPage(index);
}

void ReaderPrefetch(int index) {
    if (!s_book.IsOpen()) return;
    index = std::clamp(index, 0, s_book.PageCount() - 1);
    ESP_LOGI(TAG, "prefetch %d", index + 1);
    page_cache::SetCurrent(index); // ShowPage() and ReaderComposeCurrent() set it back
}

void ReaderSetFocusOnly(bool on) {
    if (s_book.IsOpen()) page_cache::SetFocusOnly(on);
}

int ReaderPage() {
    return s_page;
}

int ReaderPageCount() {
    return s_book.IsOpen() ? s_book.PageCount() : 0;
}

void ReaderSetOverlay(ReaderOverlay overlay) {
    s_overlay = overlay;
}

void ReaderSetStatusDrawer(ReaderStatusDrawer drawer) {
    s_status = drawer;
}

bool ReaderEnsureDataDir() {
    if (!MetalioSd_Ok()) return false;
    struct stat st;
    if (stat(READER_DATA_DIR, &st) == 0) return S_ISDIR(st.st_mode);
    return mkdir(READER_DATA_DIR, 0775) == 0;
}

void ReaderLoadSettings() {
    const bool loaded = MetalioSd_Ok() && reading_settings::LoadGlobal(kSettingsFile);
    LogSettings(loaded ? "loaded" : "defaults");
    // A file of the format before the 2026-11-23 cleanup: keep it converted.
    if (loaded && reading_settings::LoadedOlderFormat() && reading_settings::SaveGlobal(kSettingsFile)) {
        ESP_LOGI(TAG, "settings converted to the current format");
    }
}

bool ReaderSaveSettings() {
    if (!ReaderEnsureDataDir()) return false;
    const bool ok = reading_settings::SaveGlobal(kSettingsFile);
    if (!ok) ESP_LOGE(TAG, "cannot save %s", kSettingsFile);
    return ok;
}

void ReaderApplySettings() {
    LogSettings("applied");
    if (!s_book.IsOpen()) return;
    const ViewSettings next = BuildViewSettings();
    if (next != s_settings) {
        s_settings = next;
        page_store::SetSettings(s_settings);
        page_cache::SetSettings(s_settings);
    }
    ShowPage(s_page, /*force_clean=*/true, s_half);
}

bool ReaderComposeCurrent(int timeout_ms) {
    if (!s_book.IsOpen()) return false;
    page_cache::SetCurrent(s_page);
    uint8_t* fb = epd_hl_get_framebuffer(MetalioEpd_Hl());
    if (s_unavailable) {
        // What the screen shows, so the panels work over this page too.
        DrawUnavailable(fb, s_page);
    } else {
        page_cache::PageInfo info;
        const bool taken = TakeWaiting(s_page, fb, &info, nullptr, timeout_ms, s_half);
        if (taken) s_last_made = info.made;
        if (!taken) {
            // The second half of an image that is no longer split (the
            // setting changed): its only screen.
            if (s_half == 0 || !TakeWaiting(s_page, fb, nullptr, nullptr, timeout_ms)) return false;
            s_half = 0;
            s_page_split = false;
        }
    }
    if (s_status != nullptr) s_status(fb, s_page, s_book.PageCount(), s_book_path.c_str());
    return true;
}

bool ReaderComposePage(int index, int timeout_ms) {
    if (!s_book.IsOpen() || index < 0 || index >= s_book.PageCount()) return false;
    page_cache::SetCurrent(index);
    RetryOnce(index);
    // 横表示: the cover stays portrait (so does its mark). The read-ahead
    // makes the page once more without it and goes back to the book's
    // settings after; the page store keeps the book's settings (their key
    // differs from these, so it neither gives nor keeps this page).
    const bool sideways = LandscapeMode(s_settings.split);
    if (sideways) {
        ViewSettings portrait = s_settings;
        portrait.split = 0;
        page_cache::SetSettings(portrait);
    }
    // TakeWaiting() keeps the panel's rails off while it waits.
    const bool ok = TakeWaiting(index, epd_hl_get_framebuffer(MetalioEpd_Hl()), nullptr, nullptr, timeout_ms);
    if (sideways) page_cache::SetSettings(s_settings);
    return ok;
}

void ReaderSetQualityMemo(bool on) {
    page_cache::SetMemoPage(on && s_book.IsOpen() ? s_page : -1);
}

const char* ReaderLastMade() {
    return s_last_made;
}

void ReaderUpdateSettings() {
    LogSettings("changed");
    if (!s_book.IsOpen()) return;
    const ViewSettings next = BuildViewSettings();
    if (next != s_settings) {
        s_settings = next;
        page_store::SetSettings(s_settings);
        page_cache::SetSettings(s_settings);
        if (!SplitsSpreads(s_settings.split)) {
            s_half = 0; // split off: the image's one screen
            s_page_split = false;
        }
    }
}

bool ReaderRedraw() {
    if (!s_book.IsOpen()) return false;
    // Asked for by the user: a page that could not be shown is tried again.
    s_retried.erase(std::remove(s_retried.begin(), s_retried.end(), s_page), s_retried.end());
    // An explicit redraw also clears ghosting.
    return ShowPage(s_page, /*force_clean=*/true, s_half);
}

} // namespace viewer
