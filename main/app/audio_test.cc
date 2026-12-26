/**
 * @file audio_test.cc
 * @brief Audio test build (see audio_test.h). The BH1098 steps follow the
 *        vendor's MetalioAudio ModeWorker() / ApplyMode() (v2.0.80,
 *        reference/.../periph/metalio_audio.cc, MIT): "AT+RX=2", 700 ms,
 *        "AT+MODE=1" (ack "SET MODE 1" within 1 s), up to 3 retries a
 *        second apart, a power reset of the chip (P14) when it never answers.
 *
 * Screen text is drawn in the small size only, and this file is left out of
 * the large font's collection (components/ui_font/CMakeLists.txt), so the
 * test does not grow the font of every build (as ghost_test.cc).
 */

#include "audio_test.h"

#ifdef CIP_AUDIOTEST

#include "audio_out.h"
#include "bh1098.h"
#include "bq27220_gauge.h"
#include "clock_fields.h"
#include "key_sound.h"
#include "key_sound_player.h"
#include "light.h"
#include "canvas.h"
#include "config.h"
#include "epd_board_metalio_eink4_plus.h"
#include "epd_highlevel.h"
#include "metalio_epd.h"
#include "metalio_keys.h"
#include "metalio_sd.h"
#include "metalio_touch.h"
#include "metalio_vibe.h"
#include "page_view.h"
#include "panel_power.h"
#include "power_off.h"
#include "rtc_clock.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>

#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "AudioTest"

// The panel's waveform phase timing of the last update (render_lcd.c), us.
extern "C" void epd_lcd_get_timing(int* average, int* minimum, int* maximum);

namespace audio_test {

namespace {

// Keys (MetalioKeys indices, as app_main).
constexpr int kKeyBoot = 0;

constexpr int kRate = audio_out::kSampleRateHz;
constexpr int kBlock = audio_out::kDmaFrames;   // frames generated and written at a time
constexpr int kWriteTimeoutMs = 200;            // per block (15 ms of sound): no clock if it runs out

// BH1098 (as the vendor's MetalioAudio).
constexpr int kModeTries = 4;          // the first and 3 retries
constexpr int kRxSettleMs = 700;       // after "AT+RX=2"
constexpr int kAckTimeoutMs = 1000;    // "SET MODE 1"
constexpr int kRetryGapMs = 1000;
constexpr int kBootSettleMs = 700;     // the chip's start after its rail comes back

// Amplitudes (full scale 32767): -24, -12, -6 dBFS.
constexpr int kAmpM24 = 2063;
constexpr int kAmpM12 = 8231;
constexpr int kAmpM6 = 16423;

// ---- The screen ----------------------------------------------------------------

constexpr int kLineH = 40;
constexpr int kTitleTop = 120;
constexpr int kHelpTop = 200;
constexpr int kStatusTop = 440;     // the tone test's screen
constexpr int kStatusLines = 8;

char s_status[kStatusLines][112];
int s_status_top = kStatusTop;

ui::Canvas MakeCanvas() {
    return ui::Canvas(epd_hl_get_framebuffer(MetalioEpd_Hl()), epd_width(), epd_height());
}

void DrawStatus(ui::Canvas& c) {
    const int w = c.Width();
    c.FillRect({0, s_status_top, w, kStatusLines * kLineH}, 15);
    for (int i = 0; i < kStatusLines; ++i) {
        c.DrawTextIn({24, s_status_top + i * kLineH, w - 48, kLineH}, s_status[i], 0, ui::Align::Left,
                     ui_font::Size::Small);
    }
}

void ShowScreen() {
    if (!MetalioEpd_Ready()) return;
    s_status_top = kStatusTop;
    ui::Canvas c = MakeCanvas();
    const int w = c.Width();
    c.Fill(15);
    c.DrawTextIn({24, kTitleTop, w - 48, 56}, "音声の試験版 (スピーカー)", 0, ui::Align::Left, ui_font::Size::Small,
                 ui_font::Weight::Regular);
    static const char* const kHelp[] = {
        "音: 1kHz を 3 段の大きさ、上がる音、チャイム",
        "鳴り終わると、操作音の試聴の画面に移ります",
        "電源の長押し (3 秒): 電源オフ",
    };
    for (size_t i = 0; i < sizeof(kHelp) / sizeof(kHelp[0]); ++i) {
        c.DrawTextIn({24, kHelpTop + static_cast<int>(i) * kLineH, w - 48, kLineH}, kHelp[i], 4, ui::Align::Left,
                     ui_font::Size::Small);
    }
    DrawStatus(c);
    viewer::ShowFrame(nullptr, nullptr, viewer::Refresh::Gc16);
}

// One status line changed (never while the amplifier is on).
void SetStatus(int line, const char* text) {
    std::snprintf(s_status[line], sizeof(s_status[line]), "%s", text);
    if (!MetalioEpd_Ready()) return;
    ui::Canvas c = MakeCanvas();
    DrawStatus(c);
    viewer::ShowArea(0, s_status_top, c.Width(), kStatusLines * kLineH, viewer::Refresh::Gl16);
}

enum StatusLine { kLineChip = 0, kLineI2s, kLineClock, kLinePlay, kLineAmp, kLineNote, kLineK1, kLineK1b };

// ---- BH1098 --------------------------------------------------------------------

long long NowMs() {
    return static_cast<long long>(esp_timer_get_time() / 1000);
}

// One mode 1 attempt, every step logged.
bool TryMode1(int attempt, char* reply, int reply_size) {
    const long long t0 = NowMs();
    ESP_LOGI(TAG, "BH1098 try %d: -> AT+RX=2 @%lld ms", attempt, t0);
    if (!Bh1098_TestSend("AT+RX=2\r\n")) {
        ESP_LOGW(TAG, "BH1098 try %d: UART send failed", attempt);
        std::snprintf(reply, reply_size, "(send failed)");
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(kRxSettleMs));
    const long long t1 = NowMs();
    ESP_LOGI(TAG, "BH1098 try %d: -> AT+MODE=1 @%lld ms", attempt, t1);
    const bool ok = Bh1098_TestExchange("AT+MODE=1\r\n", "SET MODE 1", kAckTimeoutMs, reply, reply_size);
    const long long t2 = NowMs();
    if (ok) {
        ESP_LOGI(TAG, "BH1098 try %d: <- '%s' after %lld ms (ack)", attempt, reply, t2 - t1);
    } else if (reply[0] != 0) {
        ESP_LOGW(TAG, "BH1098 try %d: <- '%s' after %lld ms (not the ack)", attempt, reply, t2 - t1);
    } else {
        ESP_LOGW(TAG, "BH1098 try %d: no reply in %d ms", attempt, kAckTimeoutMs);
    }
    return ok;
}

bool TryMode1Rounds(int first_attempt, char* reply, int reply_size) {
    for (int i = 0; i < kModeTries; ++i) {
        if (TryMode1(first_attempt + i, reply, reply_size)) return true;
        if (i + 1 < kModeTries) vTaskDelay(pdMS_TO_TICKS(kRetryGapMs));
    }
    return false;
}

void SetUpChip() {
    char line[112];
    char reply[128] = "";
    SetStatus(kLineChip, "BH1098: 準備中...");
    if (!Bh1098_Open()) {
        ESP_LOGE(TAG, "BH1098: UART not opened");
        SetStatus(kLineChip, "BH1098: UART を開けない");
        return;
    }
    Bh1098_TestLogLines(true);
    // The chip's start after its rail came on in the board init.
    const int64_t since_boot_ms = esp_timer_get_time() / 1000;
    if (since_boot_ms < 1500) vTaskDelay(pdMS_TO_TICKS(1500 - since_boot_ms));

    long long t0 = NowMs();
    ESP_LOGI(TAG, "BH1098: -> AT+GVER=1 @%lld ms", t0);
    char version[64] = "";
    if (Bh1098_TestExchange("AT+GVER=1\r\n", "AT+GVER=", 1000, reply, sizeof(reply))) {
        ESP_LOGI(TAG, "BH1098: <- '%s' after %lld ms", reply, NowMs() - t0);
        const char* v = std::strstr(reply, "AT+GVER=");
        std::snprintf(version, sizeof(version), "%s", v != nullptr ? v + 8 : reply);
    } else {
        ESP_LOGW(TAG, "BH1098: version: reply '%s' after %lld ms", reply, NowMs() - t0);
    }

    reply[0] = 0;
    bool ok = TryMode1Rounds(1, reply, sizeof(reply));
    bool reset = false;
    if (!ok) {
        // As the vendor's start before v2.0.83: the chip's power off and on
        // (P14, shared with the amplifier; about 3 s, the motor pulses to
        // drain the rail), then the mode again.
        SetStatus(kLineChip, "BH1098: 応答なし、電源を入れ直します");
        ESP_LOGW(TAG, "BH1098: no mode 1 ack after %d tries; power reset (P14)", kModeTries);
        t0 = NowMs();
        const esp_err_t err = epd_board_metalio_eink4_plus_bt_power_reset();
        ESP_LOGI(TAG, "BH1098: power reset %s in %lld ms", esp_err_to_name(err), NowMs() - t0);
        reset = true;
        vTaskDelay(pdMS_TO_TICKS(POWER_RAIL_SETTLE_MS + kBootSettleMs));
        reply[0] = 0;
        ok = TryMode1Rounds(kModeTries + 1, reply, sizeof(reply));
    }
    if (ok) {
        ESP_LOGI(TAG, "BH1098: mode 1 ready%s, firmware '%s'", reset ? " after the power reset" : "", version);
        std::snprintf(line, sizeof(line), "BH1098: モード 1 OK%s  版 %s", reset ? " (電源の入れ直し後)" : "",
                      version[0] != 0 ? version : "?");
    } else {
        ESP_LOGW(TAG, "BH1098: mode 1 never acknowledged (last reply '%s'); playing anyway", reply);
        std::snprintf(line, sizeof(line), "BH1098: モード 1 の応答なし (%s)  版 %s",
                      reply[0] != 0 ? reply : "無応答", version[0] != 0 ? version : "?");
    }
    SetStatus(kLineChip, line);
}

// ---- Sound ---------------------------------------------------------------------

constexpr int kTableBits = 10;
int16_t s_sine[1 << kTableBits];
bool s_table_ready = false;

void BuildTable() {
    if (s_table_ready) return;
    for (int i = 0; i < (1 << kTableBits); ++i) {
        s_sine[i] = static_cast<int16_t>(std::lrintf(32767.0f * std::sinf(6.2831853f * i / (1 << kTableBits))));
    }
    s_table_ready = true;
}

// A part of the sequence: a tone (f0 == f1), a sweep (exponential from f0
// to f1) or silence (amp 0); decay: the level falls by half every decay_ms.
struct Segment {
    const char* name;
    int f0, f1;
    int ms;
    int amp;
    int decay_ms;
};

struct PlayResult {
    size_t frames = 0;
    size_t written = 0;
    esp_err_t err = ESP_OK;
    int64_t us = 0;
};

constexpr int kFadeFrames = kRate / 100; // 10 ms in and out

PlayResult PlaySegment(const Segment& s) {
    PlayResult r;
    r.frames = static_cast<size_t>(s.ms) * kRate / 1000;
    const int64_t t0 = esp_timer_get_time();
    const uint32_t s0 = audio_out::SentBuffers();
    int16_t block[kBlock];
    uint32_t phase = 0;
    const float ratio = s.f1 != s.f0 ? std::log(static_cast<float>(s.f1) / s.f0) : 0.0f;
    for (size_t at = 0; at < r.frames;) {
        const size_t n = std::min<size_t>(kBlock, r.frames - at);
        // Per block: the frequency (sweep) and the decay.
        const float t = static_cast<float>(at) / r.frames;
        const float f = s.f0 * std::exp(ratio * t);
        const uint32_t step = static_cast<uint32_t>(f * 4294967296.0f / kRate);
        int amp = s.amp;
        if (s.decay_ms > 0) {
            amp = static_cast<int>(amp * std::exp2(-static_cast<float>(at) * 1000.0f / kRate / s.decay_ms));
        }
        for (size_t i = 0; i < n; ++i) {
            const size_t k = at + i;
            int a = amp;
            if (k < static_cast<size_t>(kFadeFrames)) a = a * static_cast<int>(k) / kFadeFrames;
            const size_t left = r.frames - k;
            if (left < static_cast<size_t>(kFadeFrames)) a = a * static_cast<int>(left) / kFadeFrames;
            block[i] = static_cast<int16_t>((s_sine[phase >> (32 - kTableBits)] * a) >> 15);
            phase += step;
        }
        esp_err_t err = ESP_OK;
        const size_t w = audio_out::Write(block, n, kWriteTimeoutMs, &err);
        r.written += w;
        at += n;
        if (err != ESP_OK || w < n) {
            r.err = err != ESP_OK ? err : ESP_FAIL;
            break;
        }
    }
    r.us = esp_timer_get_time() - t0;
    ESP_LOGI(TAG, "  %s: %u/%u frames in %lld ms (%u DMA buffers sent)%s%s", s.name,
             static_cast<unsigned>(r.written), static_cast<unsigned>(r.frames), static_cast<long long>(r.us / 1000),
             static_cast<unsigned>(audio_out::SentBuffers() - s0), r.err != ESP_OK ? " STOPPED: " : "",
             r.err != ESP_OK ? esp_err_to_name(r.err) : "");
    return r;
}

const Segment kSequence[] = {
    {"silence", 1000, 1000, 100, 0, 0},
    {"1 kHz -24 dBFS", 1000, 1000, 1000, kAmpM24, 0},
    {"silence", 1000, 1000, 400, 0, 0},
    {"1 kHz -12 dBFS", 1000, 1000, 1000, kAmpM12, 0},
    {"silence", 1000, 1000, 400, 0, 0},
    {"1 kHz -6 dBFS", 1000, 1000, 1000, kAmpM6, 0},
    {"silence", 1000, 1000, 500, 0, 0},
    {"sweep 300 Hz -> 4 kHz -12 dBFS", 300, 4000, 2000, kAmpM12, 0},
    {"silence", 1000, 1000, 500, 0, 0},
    {"chime E6 -12 dBFS", 1319, 1319, 450, kAmpM12, 150},
    {"chime C6 -12 dBFS", 1047, 1047, 900, kAmpM12, 250},
    {"silence", 1000, 1000, 200, 0, 0},
};

const Segment kLongTone[] = {
    {"silence", 1000, 1000, 100, 0, 0},
    {"1 kHz -12 dBFS 5 s", 1000, 1000, 5000, kAmpM12, 0},
    {"silence", 1000, 1000, 200, 0, 0},
};

// The DMA shape I2S opens with (K3; changed on the audition screen).
audio_out::Shape s_shape;

// I2S opened (when not open yet), with the internal RAM it took (K3).
bool EnsureI2s() {
    if (audio_out::IsOpen()) return true;
    char line[112];
    const size_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const char* stage = "";
    const esp_err_t err = audio_out::Open(&stage, s_shape);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2S: not opened, stage %s: %s", stage, esp_err_to_name(err));
        std::snprintf(line, sizeof(line), "I2S: 開けない (%s: %s)", stage, esp_err_to_name(err));
        SetStatus(kLineI2s, line);
        return false;
    }
    const size_t internal_after = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    ESP_LOGI(TAG,
             "K3 I2S opened (slave, %d Hz, 32-bit stereo, DMA %s): internal RAM free %u -> %u bytes (%d), "
             "minimum free since boot %u, largest block %u",
             kRate, audio_out::ShapeName(s_shape), static_cast<unsigned>(internal_before),
             static_cast<unsigned>(internal_after),
             static_cast<int>(internal_after) - static_cast<int>(internal_before),
             static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    std::snprintf(line, sizeof(line), "I2S: 開いた (DMA %s)  内部 RAM %u -> %u", audio_out::ShapeName(s_shape),
                  static_cast<unsigned>(internal_before), static_cast<unsigned>(internal_after));
    SetStatus(kLineI2s, line);
    return true;
}

// The clock the BH1098 gives, counted over 500 ms (the amplifier off).
void CheckClock() {
    char line[112];
    int tx_hz = 0;
    int rx_hz = 0;
    audio_out::MeasureClock(500, &tx_hz, &rx_hz);
    if (tx_hz == 0 && rx_hz == 0) {
        ESP_LOGW(TAG, "I2S clock: none in 500 ms (TX %u, RX %u buffers so far): BCLK / WS not toggling",
                 static_cast<unsigned>(audio_out::SentBuffers()), static_cast<unsigned>(audio_out::ReceivedBuffers()));
        SetStatus(kLineClock, "クロック: なし (BCLK/WS が来ない)");
        return;
    }
    ESP_LOGI(TAG, "I2S clock: TX %d Hz, RX %d Hz (frames per second; expected %d)", tx_hz, rx_hz, kRate);
    std::snprintf(line, sizeof(line), "クロック: %d Hz (TX)  %d Hz (RX)", tx_hz, rx_hz);
    SetStatus(kLineClock, line);
}

void Play(const Segment* segments, size_t count, const char* what) {
    char line[112];
    BuildTable();
    if (!EnsureI2s()) {
        SetStatus(kLinePlay, "再生: I2S が無いので鳴らせない");
        return;
    }
    CheckClock();
    std::snprintf(line, sizeof(line), "再生中: %s", what);
    SetStatus(kLinePlay, line);
    ESP_LOGI(TAG, "play %s", what);

    const esp_err_t amp_on = audio_out::SetAmp(true);
    ESP_LOGI(TAG, "amplifier on: %s", esp_err_to_name(amp_on));
    const int64_t t0 = esp_timer_get_time();
    const uint32_t s0 = audio_out::SentBuffers();
    size_t frames = 0;
    size_t written = 0;
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < count; ++i) {
        const PlayResult r = PlaySegment(segments[i]);
        frames += r.frames;
        written += r.written;
        if (r.err != ESP_OK) {
            err = r.err;
            break;
        }
    }
    // The DMA buffers still queued, then zeros (auto clear) before the
    // amplifier goes off.
    vTaskDelay(pdMS_TO_TICKS(audio_out::QueueMs() + 2 * audio_out::kDmaFrames * 1000 / kRate));
    const esp_err_t amp_off = audio_out::SetAmp(false);
    const int64_t ms = (esp_timer_get_time() - t0) / 1000;
    const unsigned sent = static_cast<unsigned>(audio_out::SentBuffers() - s0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "play %s: stopped, %u/%u frames written in %lld ms (%u buffers sent): %s", what,
                 static_cast<unsigned>(written), static_cast<unsigned>(frames), static_cast<long long>(ms), sent,
                 esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "play %s: done, %u frames in %lld ms (%u buffers sent; %lld ms at %d Hz)", what,
                 static_cast<unsigned>(written), static_cast<long long>(ms), sent,
                 static_cast<long long>(written * 1000 / kRate), kRate);
    }
    ESP_LOGI(TAG, "amplifier off: %s", esp_err_to_name(amp_off));
    std::snprintf(line, sizeof(line), "アンプ: 入 %s / 切 %s", amp_on == ESP_OK ? "OK" : esp_err_to_name(amp_on),
                  amp_off == ESP_OK ? "OK" : esp_err_to_name(amp_off));
    SetStatus(kLineAmp, line);
    if (err != ESP_OK) {
        std::snprintf(line, sizeof(line), "再生: 止まった %u/%u (%s)", static_cast<unsigned>(written),
                      static_cast<unsigned>(frames), esp_err_to_name(err));
    } else {
        std::snprintf(line, sizeof(line), "再生: 終わり %u フレーム、%lld ms", static_cast<unsigned>(written),
                      static_cast<long long>(ms));
    }
    SetStatus(kLinePlay, line);
}

// ---- Keys ----------------------------------------------------------------------

void DrainKeys() {
    MetalioKeys_TakeEdge();
    for (int i = 0; i < 4; ++i) {
        MetalioKeyEvents ev;
        MetalioKeys_TakeEvents(i, &ev);
    }
    MetalioKeys_TakePowerClick();
}

void Leave() {
    key_sound_player::Stop();
    audio_out::Close();
    Bh1098_TestLogLines(false);
}

// ---- Operation sound audition (docs/development-ja.md) -------------------

namespace ks = key_sound;

constexpr int64_t kLongPressUs = 800 * 1000;  // the long press's extra sound
constexpr int64_t kDoubleGapUs = 400 * 1000;  // release -> next press: a double tap
constexpr int64_t kExitHoldUs = 3000 * 1000;  // BOOT held this long: on to the normal start
constexpr int kLeadChoices[] = {0, 30, 60, 100, 150, 200, 300}; // amplifier on -> first samples, ms
constexpr int kHoldChoices[] = {300, 5000, 30000, -1};           // quiet -> amplifier off, ms (-1: never)
const audio_out::Shape kShapes[] = {{4, 240, true}, {2, 240, true}, {2, 240, false}};

struct Choice {
    int timbre = 0;
    int level = 0;
    int lead = 0;
    int hold = 0;
    int shape = 0;
};
Choice s_choice;

// Two banks: the one being filled is never the one the player reads.
int16_t* s_bank_buf[2] = {nullptr, nullptr};
ks::Bank s_banks[2];
int s_bank_cur = -1;

bool FillBank() {
    const size_t n = ks::BankFrames();
    const int next = s_bank_cur == 0 ? 1 : 0;
    if (s_bank_buf[next] == nullptr) {
        s_bank_buf[next] = static_cast<int16_t*>(heap_caps_malloc(n * sizeof(int16_t), MALLOC_CAP_SPIRAM));
    }
    if (s_bank_buf[next] == nullptr) {
        ESP_LOGE(TAG, "sound bank: no PSRAM for %u samples", static_cast<unsigned>(n));
        return false;
    }
    const auto timbre = static_cast<ks::Timbre>(s_choice.timbre);
    const auto level = static_cast<ks::Level>(s_choice.level);
    const int64_t t0 = esp_timer_get_time();
    if (!ks::Fill(timbre, level, s_bank_buf[next], n, &s_banks[next])) {
        ESP_LOGE(TAG, "sound bank: not made");
        return false;
    }
    const int64_t us = esp_timer_get_time() - t0;
    key_sound_player::SetBank(&s_banks[next]);
    s_bank_cur = next;
    ESP_LOGI(TAG, "sound bank: timbre %s, level %s (%d dBFS, peak %d), %d sounds, %u samples in PSRAM, made in %lld us",
             ks::TimbreName(timbre), ks::LevelName(level), ks::LevelDbfs(level), ks::PeakOf(level), ks::kSounds,
             static_cast<unsigned>(n), static_cast<long long>(us));
    return true;
}

bool StartPlayer() {
    if (!EnsureI2s()) return false;
    key_sound_player::Config config;
    config.amp_lead_ms = kLeadChoices[s_choice.lead];
    config.amp_hold_ms = kHoldChoices[s_choice.hold];
    if (!key_sound_player::Start(config)) {
        ESP_LOGE(TAG, "sound task not started");
        return false;
    }
    return true;
}

// The 7 buttons as the plan approved (2.4 A): the short sound at press-down,
// the long sound added at 0.8 s held, a press within 0.4 s of the last
// release plays the double sound instead of the short one.
struct PressState {
    bool down = false;
    int64_t down_us = 0;
    int64_t up_us = 0; // the last release that could start a double (0: none)
    bool long_done = false;
    bool was_double = false;
};
PressState s_press[ks::kButtons];

void PlayLogged(ks::Button b, ks::Kind k, int64_t edge_us) {
    key_sound_player::Play(ks::SoundId(b, k));
    ESP_LOGI(TAG, "press %s: %s sound (key edge -> request %lld us)", ks::ButtonName(b), ks::KindName(k),
             static_cast<long long>(esp_timer_get_time() - edge_us));
}

void OnDown(ks::Button b, int64_t at_us) {
    PressState& p = s_press[static_cast<int>(b)];
    if (p.down) return;
    const bool dbl = p.up_us != 0 && at_us - p.up_us <= kDoubleGapUs;
    p.down = true;
    p.down_us = at_us;
    p.long_done = false;
    p.was_double = dbl;
    PlayLogged(b, dbl ? ks::Kind::Double : ks::Kind::Short, at_us);
}

void OnUp(ks::Button b, int64_t at_us) {
    PressState& p = s_press[static_cast<int>(b)];
    if (!p.down) return;
    p.down = false;
    // After a long press or a double tap, the next press starts afresh.
    p.up_us = p.long_done || p.was_double ? 0 : at_us;
}

void WhileDown(ks::Button b, int64_t now_us) {
    PressState& p = s_press[static_cast<int>(b)];
    if (!p.down || p.long_done || now_us - p.down_us < kLongPressUs) return;
    p.long_done = true;
    PlayLogged(b, ks::Kind::Long, p.down_us + kLongPressUs);
}

// A key's events since the last look, as presses and releases.
void TakeKey(int index, ks::Button b) {
    MetalioKeyEvents ev;
    if (!MetalioKeys_TakeEvents(index, &ev)) return;
    if (ev.released) OnUp(b, ev.released_us);
    if (ev.pressed) {
        OnUp(b, ev.pressed_us); // (a release the loop did not see)
        OnDown(b, ev.pressed_us);
        if (ev.press_ended) OnUp(b, ev.press_ended_us);
    }
}

// Bezel keys under the screen (raw touch coordinates, as ghost_test.cc).
constexpr int kBezelTol = 50;

int HitBezel(int raw_x, int raw_y) {
    if (raw_y < TOUCH_VK_Y - kBezelTol || raw_y > TOUCH_VK_Y + kBezelTol) return -1;
    if (std::abs(raw_x - TOUCH_VK_HOME_X) <= kBezelTol) return static_cast<int>(ks::Button::Home);
    if (std::abs(raw_x - TOUCH_VK_PREV_X) <= kBezelTol) return static_cast<int>(ks::Button::Prev);
    if (std::abs(raw_x - TOUCH_VK_NEXT_X) <= kBezelTol) return static_cast<int>(ks::Button::Next);
    return -1;
}

// ---- The audition screen ----

constexpr int kAudTitleTop = 28;
constexpr int kAudHelpTop = 76;
constexpr int kAudHelpH = 40;
constexpr int kRowTop = 250;
constexpr int kRowH = 76;
constexpr int kBoxH = 62;
constexpr int kMargin = 20;
constexpr int kLabelW = 130;
constexpr int kChoiceRows = 5;  // rows 0..4 have a label and one chosen box
constexpr int kRowActions = 5;  // K1, the amplifier's current, its start-up
constexpr int kRowReplay = 6;   // the tone test's sounds
constexpr int kRowExit = 7;
constexpr int kRows = 8;
constexpr int kAudStatusTop = kRowTop + kRows * kRowH + 8; // 866; 8 lines to 1186
constexpr int kRowCols[kRows] = {3, 3, 7, 4, 3, 3, 2, 1};

const char* const kRowLabels[kChoiceRows] = {"音色", "大きさ", "アンプ先行", "アンプ切る", "DMA"};
const char* const kChoiceText[kChoiceRows][7] = {
    {"A 正弦波", "B 木", "C クリック"},
    {"小 -30dB", "中 -24dB", "大 -18dB"},
    {"0", "30", "60", "100", "150", "200", "300"},
    {"0.3秒", "5秒", "30秒", "切らない"},
    {"4x240 両方", "2x240 両方", "2x240 送り"},
};
const char* const kActionText[3] = {"K1 測定", "アンプ計測", "立ち上がり"};
const char* const kReplayText[2] = {"試験の音", "1kHz 5秒"};

ui::Rect BoxRect(int row, int col) {
    const int w = epd_height(); // the portrait width (684)
    const int cols = kRowCols[row];
    const int left = row < kChoiceRows ? kMargin + kLabelW : kMargin;
    const int gap = cols > 4 ? 6 : 10;
    const int bw = (w - kMargin - left - (cols - 1) * gap) / cols;
    return {left + col * (bw + gap), kRowTop + row * kRowH, bw, kBoxH};
}

int Selected(int row) {
    switch (row) {
        case 0: return s_choice.timbre;
        case 1: return s_choice.level;
        case 2: return s_choice.lead;
        case 3: return s_choice.hold;
        case 4: return s_choice.shape;
    }
    return -1;
}

void DrawBox(ui::Canvas& c, const ui::Rect& r, const char* text, bool on) {
    c.FillRoundRect(r, 12, on ? 0 : 15);
    if (!on) c.StrokeRoundRect(r, 12, 3, 0);
    c.DrawTextIn(r, text, on ? 15 : 0, ui::Align::Center, ui_font::Size::Small);
}

void DrawRows(ui::Canvas& c) {
    const int w = c.Width();
    c.FillRect({0, kRowTop, w, kRows * kRowH}, 15);
    for (int row = 0; row < kChoiceRows; ++row) {
        c.DrawTextIn({kMargin, kRowTop + row * kRowH, kLabelW - 6, kBoxH}, kRowLabels[row], 0, ui::Align::Left,
                     ui_font::Size::Small);
        for (int col = 0; col < kRowCols[row]; ++col) {
            DrawBox(c, BoxRect(row, col), kChoiceText[row][col], Selected(row) == col);
        }
    }
    for (int col = 0; col < kRowCols[kRowActions]; ++col) DrawBox(c, BoxRect(kRowActions, col), kActionText[col], false);
    for (int col = 0; col < kRowCols[kRowReplay]; ++col) DrawBox(c, BoxRect(kRowReplay, col), kReplayText[col], false);
    DrawBox(c, BoxRect(kRowExit, 0), "試聴を終えて、ふつうに始める", false);
}

void ShowAuditionScreen() {
    if (!MetalioEpd_Ready()) return;
    s_status_top = kAudStatusTop;
    ui::Canvas c = MakeCanvas();
    const int w = c.Width();
    c.Fill(15);
    c.DrawTextIn({kMargin, kAudTitleTop, w - 2 * kMargin, 44}, "操作音の試聴 (試験版)", 0, ui::Align::Left,
                 ui_font::Size::Small);
    static const char* const kHelp[] = {
        "押した時に短い音。0.8 秒で長押し、0.4 秒以内の 2 回目はダブル",
        "BOOT 高いド  音量+ ラ  音量- レ  電源 低いソ",
        "下のタッチ  HOME ソ  PREV ド  NEXT ミ   先行は ms",
        "終わる: 下の枠か BOOT を 3 秒  電源 3 秒: 電源オフ",
    };
    for (size_t i = 0; i < sizeof(kHelp) / sizeof(kHelp[0]); ++i) {
        c.DrawTextIn({kMargin, kAudHelpTop + static_cast<int>(i) * kAudHelpH, w - 2 * kMargin, kAudHelpH}, kHelp[i],
                     4, ui::Align::Left, ui_font::Size::Small);
    }
    DrawRows(c);
    DrawStatus(c);
    viewer::ShowFrame(nullptr, nullptr, viewer::Refresh::Gc16);
}

void ShowRows() {
    if (!MetalioEpd_Ready()) return;
    ui::Canvas c = MakeCanvas();
    DrawRows(c);
    viewer::ShowArea(0, kRowTop, c.Width(), kRows * kRowH, viewer::Refresh::Gl16);
}

void Note(const char* text) {
    SetStatus(kLineNote, text);
}

// ---- K1: key sounds over panel updates ----

struct UpdateRound {
    const char* name = "";
    int updates = 0;
    int failed_calls = 0;      // ShowFrame() returned false
    int failures = 0;          // g_update_failures: first tries that failed (drawn again)
    int64_t phase_avg_sum = 0; // us
    int phase_avg_max = 0;
    int phase_max = 0;         // the longest single phase
    int late = 0;              // updates with a phase of 20 ms or more
    int64_t update_ms_sum = 0;
    int update_ms_max = 0;
    int power_on_ms_max = 0;

    int64_t PhaseAvgUs() const { return phase_avg_sum / std::max(1, updates); }
};

constexpr int kK1Updates = 60;
constexpr int kK1GapMs = 300;
constexpr int kK1LateUs = 20000;

// A page-like picture: gray bands on the left, black lines on the right;
// the other picture has the bands reversed and the lines moved, so each
// GL16 update drives most of the screen, as a page turn.
void DrawK1Picture(ui::Canvas& c, int which) {
    const int w = c.Width();
    const int h = c.Height();
    c.Fill(15);
    for (int i = 0; i < 16; ++i) {
        const int level = which == 0 ? i : 15 - i;
        c.FillRect({0, i * h / 16, w / 2, h / 16 + 1}, static_cast<uint8_t>(level));
    }
    for (int y = which == 0 ? 0 : 20; y < h; y += 40) c.FillRect({w / 2 + 20, y, w / 2 - 40, 20}, 0);
}

UpdateRound RunUpdates(const char* name, const uint8_t* a, const uint8_t* b, int sound_id) {
    UpdateRound r;
    r.name = name;
    const int failures0 = viewer::g_update_failures;
    for (int i = 0; i < kK1Updates; ++i) {
        // A page turn: the key's sound starts as the update starts.
        if (sound_id >= 0) key_sound_player::Play(sound_id);
        int ms = 0;
        if (!viewer::ShowFrame(i % 2 == 0 ? b : a, &ms, viewer::Refresh::Gl16, viewer::WaveformSet::Full)) {
            ++r.failed_calls;
        }
        int avg = 0;
        int min = 0;
        int max = 0;
        epd_lcd_get_timing(&avg, &min, &max);
        ++r.updates;
        r.phase_avg_sum += avg;
        r.phase_avg_max = std::max(r.phase_avg_max, avg);
        r.phase_max = std::max(r.phase_max, max);
        if (max >= kK1LateUs) ++r.late;
        r.update_ms_sum += ms;
        r.update_ms_max = std::max(r.update_ms_max, ms);
        r.power_on_ms_max = std::max(r.power_on_ms_max, viewer::LastPowerOnMs());
        vTaskDelay(pdMS_TO_TICKS(kK1GapMs));
    }
    r.failures = viewer::g_update_failures - failures0;
    ESP_LOGI(TAG,
             "K1 round '%s': %d updates (GL16, standard waveform), failures %d (calls failed %d), phase avg %lld us "
             "(worst update avg %d us), longest phase %d us, updates with a phase >= %d us: %d, update avg %lld ms "
             "max %d ms, power-up max %d ms",
             r.name, r.updates, r.failures, r.failed_calls, static_cast<long long>(r.PhaseAvgUs()), r.phase_avg_max,
             r.phase_max, kK1LateUs, r.late, static_cast<long long>(r.update_ms_sum / std::max(1, r.updates)),
             r.update_ms_max, r.power_on_ms_max);
    return r;
}

void LogK3(const char* when) {
    ESP_LOGI(TAG, "K3 %s: internal RAM free %u, minimum free since boot %u, largest block %u (I2S %s, DMA %s)", when,
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
             audio_out::IsOpen() ? "open" : "closed", audio_out::ShapeName(s_shape));
}

// "11.8" from microseconds.
void FormatMs(int64_t us, char* out, size_t size) {
    const int tenths = static_cast<int>((us + 50) / 100);
    std::snprintf(out, size, "%d.%d", tenths / 10, tenths % 10);
}

void RunK1() {
    char line[112];
    const size_t bytes = viewer::FrameBytes();
    uint8_t* a = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    uint8_t* b = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM));
    if (a == nullptr || b == nullptr) {
        ESP_LOGE(TAG, "K1: no PSRAM for the pictures");
        heap_caps_free(a);
        heap_caps_free(b);
        Note("K1: PSRAM が足りない");
        return;
    }
    Note("K1 測定中 (約 3 分。画面が切り替わり続けます)");
    {
        ui::Canvas c = MakeCanvas();
        const uint8_t* fb = epd_hl_get_framebuffer(MetalioEpd_Hl());
        DrawK1Picture(c, 0);
        std::memcpy(a, fb, bytes);
        DrawK1Picture(c, 1);
        std::memcpy(b, fb, bytes);
    }
    const int sound_id = ks::SoundId(ks::Button::Next, ks::Kind::Short);
    ESP_LOGI(TAG,
             "K1: start: 3 rounds of %d updates %d ms apart; sound NEXT short, timbre %s, level %s, amp lead %d ms, "
             "DMA %s",
             kK1Updates, kK1GapMs, ks::TimbreName(static_cast<ks::Timbre>(s_choice.timbre)),
             ks::LevelName(static_cast<ks::Level>(s_choice.level)), kLeadChoices[s_choice.lead],
             audio_out::ShapeName(s_shape));
    LogK3("before K1");

    // 1: I2S closed (as the normal build now).
    key_sound_player::Stop();
    audio_out::Close();
    const UpdateRound closed = RunUpdates("I2S closed", a, b, -1);
    // 2: I2S open and its clock running, no sound.
    const bool open = StartPlayer();
    LogK3("I2S open");
    const UpdateRound quiet = RunUpdates("I2S open, no sound", a, b, -1);
    // 3: a sound with every update.
    key_sound_player::SetLogEach(false);
    key_sound_player::ResetStats();
    const UpdateRound sound = RunUpdates("sound at each update", a, b, open ? sound_id : -1);
    vTaskDelay(pdMS_TO_TICKS(500)); // the last sound out, the amplifier off
    const key_sound_player::Stats st = key_sound_player::GetStats();
    key_sound_player::SetLogEach(true);
    LogK3("after K1");

    ESP_LOGI(TAG,
             "K2 during K1: %d requests, %d written, %d seen out of the DMA, %d cut, %d write errors; request -> "
             "written avg %lld us max %lld us; request -> out of DMA avg %lld us max %lld us; amp on %d times, "
             "I2C avg %lld us max %lld us",
             st.requests, st.played, st.heard, st.cut, st.write_errors,
             static_cast<long long>(st.write_sum_us / std::max(1, st.played)), static_cast<long long>(st.write_max_us),
             static_cast<long long>(st.heard_sum_us / std::max(1, st.heard)), static_cast<long long>(st.heard_max_us),
             st.amp_switches, static_cast<long long>(st.amp_on_sum_us / std::max(1, st.amp_switches)),
             static_cast<long long>(st.amp_on_max_us));

    // Passes: no failure and no late phase with the sound, and its phases
    // not over 0.1 ms longer on average than with I2S closed.
    const bool pass = open && st.played == kK1Updates && sound.failures == 0 && sound.late == 0 &&
                      sound.PhaseAvgUs() <= closed.PhaseAvgUs() + 100;
    char pa[3][16];
    char pm[3][16];
    const UpdateRound* rounds[3] = {&closed, &quiet, &sound};
    for (int i = 0; i < 3; ++i) {
        FormatMs(rounds[i]->PhaseAvgUs(), pa[i], sizeof(pa[i]));
        FormatMs(rounds[i]->phase_max, pm[i], sizeof(pm[i]));
    }
    ESP_LOGI(TAG,
             "K1 summary (DMA %s; I2S closed / open no sound / sound): failures %d / %d / %d; phase avg %s / %s / %s "
             "ms; longest phase %s / %s / %s ms; late updates %d / %d / %d; sounds written %d/%d: %s",
             audio_out::ShapeName(s_shape), closed.failures, quiet.failures, sound.failures, pa[0], pa[1], pa[2],
             pm[0], pm[1], pm[2], closed.late, quiet.late, sound.late, st.played, kK1Updates,
             pass ? "PASS" : "CHECK");

    heap_caps_free(a);
    heap_caps_free(b);
    // The screen back (the pictures replaced it).
    std::snprintf(line, sizeof(line), "K1 失敗 %d/%d/%d  相 %s/%s/%s ms  %s", closed.failures, quiet.failures,
                  sound.failures, pa[0], pa[1], pa[2], pass ? "PASS" : "要確認");
    std::snprintf(s_status[kLineK1], sizeof(s_status[kLineK1]), "%s", line);
    std::snprintf(s_status[kLineK1b], sizeof(s_status[kLineK1b]), "K2 書込 平均 %lld us  出力 平均 %lld 最大 %lld us",
                  static_cast<long long>(st.write_sum_us / std::max(1, st.played)),
                  static_cast<long long>(st.heard_sum_us / std::max(1, st.heard)),
                  static_cast<long long>(st.heard_max_us));
    std::snprintf(s_status[kLineNote], sizeof(s_status[kLineNote]), "K1 終わり (閉/開/音。詳しくはログの K1 K2 K3)");
    ShowAuditionScreen();
}

// ---- The amplifier: its start-up by ear, its current from the gauge ----------

// Start-up probe: amplifier off for 1 s, on, the chosen lead, then a train
// of 20 blips (10 ms of 2 kHz every 20 ms, 400 ms): the listener counts the
// blips missing at the start.
constexpr int kProbeOffMs = 1000;
constexpr int kProbeBlips = 20;
constexpr int kProbeBlipFrames = kRate / 100;      // 10 ms
constexpr int kProbePeriodFrames = kRate / 50;     // 20 ms
constexpr int kProbeEdgeFrames = kRate / 1000;     // 1 ms in and out

void RunAmpProbe() {
    char line[112];
    key_sound_player::Stop();
    if (!EnsureI2s()) {
        Note("立ち上がり: I2S が無いので鳴らせない");
        return;
    }
    const int lead = kLeadChoices[s_choice.lead];
    const int peak = ks::PeakOf(static_cast<ks::Level>(s_choice.level));
    const size_t frames = static_cast<size_t>(kProbeBlips) * kProbePeriodFrames;
    int16_t* train = static_cast<int16_t*>(heap_caps_malloc(frames * sizeof(int16_t), MALLOC_CAP_SPIRAM));
    if (train == nullptr) {
        Note("立ち上がり: PSRAM が足りない");
        StartPlayer();
        return;
    }
    // 2 kHz at 16 kHz: 8 samples a cycle (sin(k * 45 deg) x 10000).
    static const int kCycle[8] = {0, 7071, 10000, 7071, 0, -7071, -10000, -7071};
    for (size_t i = 0; i < frames; ++i) {
        const int k = static_cast<int>(i % kProbePeriodFrames);
        int v = 0;
        if (k < kProbeBlipFrames) {
            v = peak * kCycle[k % 8] / 10000;
            if (k < kProbeEdgeFrames) v = v * k / kProbeEdgeFrames;
            const int left = kProbeBlipFrames - 1 - k;
            if (left < kProbeEdgeFrames) v = v * left / kProbeEdgeFrames;
        }
        train[i] = static_cast<int16_t>(v);
    }
    std::snprintf(line, sizeof(line), "立ち上がり: アンプを 1 秒切り、入れて %d ms 後に 20 個の音", lead);
    Note(line);

    audio_out::SetAmp(false);
    vTaskDelay(pdMS_TO_TICKS(kProbeOffMs));
    const int64_t t_on = esp_timer_get_time();
    const esp_err_t amp_err = audio_out::SetAmp(true);
    const int amp_us = static_cast<int>(esp_timer_get_time() - t_on);
    if (lead > 0) vTaskDelay(pdMS_TO_TICKS(lead));
    audio_out::ArmFirstSound();
    const int64_t t_write = esp_timer_get_time();
    esp_err_t err = ESP_OK;
    const size_t written = audio_out::Write(train, frames, kWriteTimeoutMs, &err);
    vTaskDelay(pdMS_TO_TICKS(audio_out::QueueMs() + 60));
    int64_t t_first = 0;
    const bool seen = audio_out::FirstSoundUs(&t_first);
    audio_out::SetAmp(false);
    heap_caps_free(train);

    const int first_ms = seen ? static_cast<int>((t_first - t_on) / 1000) : -1;
    ESP_LOGI(TAG,
             "amp probe: amp off %d ms, on (%s, I2C %d us), lead %d ms (writing began %lld ms after on), %d blips of "
             "10 ms 2 kHz every 20 ms at peak %d, %u/%u frames written%s%s; blip 1 left the DMA %d ms after the amp "
             "went on, blip n at %d + 20 x (n - 1) ms",
             kProbeOffMs, esp_err_to_name(amp_err), amp_us, lead, static_cast<long long>((t_write - t_on) / 1000),
             kProbeBlips, peak, static_cast<unsigned>(written), static_cast<unsigned>(frames),
             err != ESP_OK ? " STOPPED: " : "", err != ESP_OK ? esp_err_to_name(err) : "", first_ms, first_ms);
    if (seen) {
        char times[160];
        int at = 0;
        for (int n = 1; n <= kProbeBlips && at < static_cast<int>(sizeof(times)) - 8; ++n) {
            at += std::snprintf(times + at, sizeof(times) - at, " %d:%d", n, first_ms + 20 * (n - 1));
        }
        ESP_LOGI(TAG, "amp probe: blip : ms after the amp went on:%s", times);
        ESP_LOGI(TAG, "amp probe: if the first blip heard is n, the amplifier needs about %d + 20 x (n - 1) ms",
                 first_ms);
        std::snprintf(line, sizeof(line), "立ち上がり: 先行 %d ms。1 個目は入れて %d ms 後 (以後 20 ms ごと)",
                      lead, first_ms);
    } else {
        std::snprintf(line, sizeof(line), "立ち上がり: 先行 %d ms。音が DMA から出たのを見つけられない", lead);
    }
    Note(line);
    StartPlayer();
}

// The current: four states of the amplifier and I2S, the first again at the
// end (drift), each kPowerPhaseS long, the gauge read once a second (its
// Current() is a value over about a second, 1 mA steps), the first
// kPowerSkipS of each phase left out (the change settling, the gauge's
// average catching up). Run unplugged: on USB the gauge reads the charger.
constexpr int kPowerPhaseS = 180;
constexpr int kPowerSkipS = 20;
constexpr const char* kPowerFile = "/sdcard/.cominkos-plus/audiotest_power.txt"; // READER_DATA_DIR

enum class AmpState { Closed, OpenAmpOff, OpenAmpOn, ClosedAmpOn };

struct PowerPhase {
    const char* key;      // "a", "b", ...
    const char* name;     // for the log and the file
    const char* name_ja;  // for the screen
    AmpState state;
    int samples = 0;
    int64_t sum_ma = 0;   // the gauge's sign: negative while discharging
    int min_ma = 32767;
    int max_ma = -32768;
    int64_t sum_mv = 0;
    int charging = 0;     // samples with a positive current
    int read_errors = 0;

    // Draw (positive while discharging), in 0.1 mA.
    int DrawTenths() const {
        if (samples == 0) return 0;
        const int64_t v = -sum_ma * 10;
        return static_cast<int>((v >= 0 ? v + samples / 2 : v - samples / 2) / samples);
    }
    int Mv() const { return samples > 0 ? static_cast<int>(sum_mv / samples) : 0; }
};

void SetAmpState(AmpState s) {
    switch (s) {
        case AmpState::Closed:
            audio_out::Close(); // (amplifier off too)
            break;
        case AmpState::OpenAmpOff:
            EnsureI2s();
            audio_out::SetAmp(false);
            break;
        case AmpState::OpenAmpOn:
            EnsureI2s();
            audio_out::SetAmp(true); // nothing written: the DMA sends zeros (auto clear)
            break;
        case AmpState::ClosedAmpOn:
            audio_out::Close();
            audio_out::SetAmp(true);
            break;
    }
}

// "+1.2" / "-0.4" from 0.1 mA.
void FormatTenths(int tenths, bool sign, char* out, size_t size) {
    const int a = tenths < 0 ? -tenths : tenths;
    std::snprintf(out, size, "%s%d.%d", tenths < 0 ? "-" : (sign ? "+" : ""), a / 10, a % 10);
}

// The measuring screen: what runs, which phase, do not touch.
void ShowPowerScreen(const char* phase_line, bool first) {
    if (!MetalioEpd_Ready()) return;
    ui::Canvas c = MakeCanvas();
    const int w = c.Width();
    c.Fill(15);
    c.DrawTextIn({kMargin, 120, w - 2 * kMargin, 48}, "アンプの電流を計測中", 0, ui::Align::Left, ui_font::Size::Small);
    static const char* const kLines[] = {
        "触らないでください (約 15 分。USB は抜いて計測)",
        "a: I2S 閉、アンプ切   b: I2S 開、アンプ切",
        "c: I2S 開、アンプ入 (無音)   d: I2S 閉、アンプ入",
        "a2: a をもう一度 (ずれの確認)   各 3 分",
        "画面は区切りの時だけ書き換えます",
    };
    for (size_t i = 0; i < sizeof(kLines) / sizeof(kLines[0]); ++i) {
        c.DrawTextIn({kMargin, 200 + static_cast<int>(i) * kLineH, w - 2 * kMargin, kLineH}, kLines[i], 4,
                     ui::Align::Left, ui_font::Size::Small);
    }
    c.DrawTextIn({kMargin, 460, w - 2 * kMargin, kLineH}, phase_line, 0, ui::Align::Left, ui_font::Size::Small);
    viewer::ShowFrame(nullptr, nullptr, first ? viewer::Refresh::Gc16 : viewer::Refresh::Gl16);
    PanelPower_Off();
}

// One phase; false when the power key asked for power off.
bool MeasurePhase(PowerPhase& p) {
    auto& gauge = Bq27220Gauge::GetInstance();
    TickType_t wake = xTaskGetTickCount();
    for (int s = 0; s < kPowerPhaseS; ++s) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(1000));
        if (MetalioKeys_TakeShutdownPulse()) return false;
        if (s < kPowerSkipS) continue;
        int16_t ma = 0;
        uint16_t mv = 0;
        if (!gauge.ReadCurrentMa(ma) || !gauge.ReadVoltageMv(mv)) {
            ++p.read_errors;
            continue;
        }
        ++p.samples;
        p.sum_ma += ma;
        p.min_ma = std::min<int>(p.min_ma, ma);
        p.max_ma = std::max<int>(p.max_ma, ma);
        p.sum_mv += mv;
        if (ma > 0) ++p.charging;
    }
    return true;
}

// Returns false when the power key asked for power off.
bool RunAmpPower() {
    PowerPhase phases[] = {
        {"a", "I2S closed, amp off", "I2S 閉 アンプ切", AmpState::Closed},
        {"b", "I2S open, amp off", "I2S 開 アンプ切", AmpState::OpenAmpOff},
        {"c", "I2S open, amp on (silence)", "I2S 開 アンプ入", AmpState::OpenAmpOn},
        {"d", "I2S closed, amp on", "I2S 閉 アンプ入", AmpState::ClosedAmpOn},
        {"a2", "I2S closed, amp off (again)", "I2S 閉 アンプ切 (再)", AmpState::Closed},
    };
    constexpr int kPhases = sizeof(phases) / sizeof(phases[0]);
    const bool light_was_on = light::IsOn();
    key_sound_player::Stop();
    light::SetOn(false);
    ESP_LOGI(TAG, "amp power: start: %d phases of %d s (first %d s left out), gauge once a second, light off, DMA %s",
             kPhases, kPowerPhaseS, kPowerSkipS, audio_out::ShapeName(s_shape));

    bool power_off = false;
    char line[112];
    for (int i = 0; i < kPhases && !power_off; ++i) {
        std::snprintf(line, sizeof(line), "計測中: %s (%s)  %d / %d", phases[i].key, phases[i].name_ja, i + 1,
                      kPhases);
        ShowPowerScreen(line, i == 0); // the panel only between phases
        SetAmpState(phases[i].state);
        power_off = !MeasurePhase(phases[i]);
        const PowerPhase& p = phases[i];
        char draw[16];
        FormatTenths(p.DrawTenths(), false, draw, sizeof(draw));
        ESP_LOGI(TAG, "amp power phase %s (%s): draw %s mA (gauge %d..%d mA), %d mV, %d samples, charging %d, read errors %d",
                 p.key, p.name, draw, p.min_ma, p.max_ma, p.Mv(), p.samples, p.charging, p.read_errors);
    }
    audio_out::Close();
    light::SetOn(light_was_on);
    if (power_off) {
        ESP_LOGI(TAG, "amp power: stopped by the power key");
        return false;
    }

    // Differences in 0.1 mA (more draw: positive).
    const int d_ba = phases[1].DrawTenths() - phases[0].DrawTenths();
    const int d_cb = phases[2].DrawTenths() - phases[1].DrawTenths();
    const int d_da = phases[3].DrawTenths() - phases[0].DrawTenths();
    const int d_drift = phases[4].DrawTenths() - phases[0].DrawTenths();
    int charging = 0;
    int samples = 0;
    for (const PowerPhase& p : phases) {
        charging += p.charging;
        samples += p.samples;
    }
    const bool valid = charging == 0 && samples > 0;
    char ba[16], cb[16], da[16], dr[16];
    FormatTenths(d_ba, true, ba, sizeof(ba));
    FormatTenths(d_cb, true, cb, sizeof(cb));
    FormatTenths(d_da, true, da, sizeof(da));
    FormatTenths(d_drift, true, dr, sizeof(dr));
    ESP_LOGI(TAG, "amp power summary: b-a (I2S open) %s mA, c-b (amp on, silence) %s mA, d-a (amp on, I2S closed) %s mA, "
                  "a2-a (drift) %s mA: %s",
             ba, cb, da, dr, valid ? "valid" : "INVALID (the gauge showed charging: unplug USB)");

    // The SD file: one block appended per run.
    char when[40] = "clock not set";
    clock_fields::DateTime dt;
    if (rtc_clock::Now(&dt)) {
        std::snprintf(when, sizeof(when), "%04d-%02d-%02d %02d:%02d", dt.year, dt.month, dt.day, dt.hour, dt.minute);
    }
    char elf[65] = {};
    esp_app_get_elf_sha256(elf, sizeof(elf));
    elf[8] = 0;
    bool saved = false;
    if (MetalioSd_Ok()) {
        FILE* f = std::fopen(kPowerFile, "a");
        if (f != nullptr) {
            std::fprintf(f, "=== amp power %s | fw %s elf %s | DMA %s | %d s a phase, first %d s left out, 1 sample/s\n",
                         when, esp_app_get_description()->version, elf, audio_out::ShapeName(s_shape), kPowerPhaseS,
                         kPowerSkipS);
            for (const PowerPhase& p : phases) {
                char draw[16];
                FormatTenths(p.DrawTenths(), false, draw, sizeof(draw));
                std::fprintf(f, "phase %-2s %-28s draw %6s mA  gauge %d..%d mA  %d mV  %d samples  charging %d  read errors %d\n",
                             p.key, p.name, draw, p.min_ma, p.max_ma, p.Mv(), p.samples, p.charging, p.read_errors);
            }
            std::fprintf(f, "b-a (I2S open)              %s mA\n", ba);
            std::fprintf(f, "c-b (amp on, silence)       %s mA\n", cb);
            std::fprintf(f, "d-a (amp on, I2S closed)    %s mA\n", da);
            std::fprintf(f, "a2-a (drift)                %s mA\n", dr);
            std::fprintf(f, "result: %s\n\n", valid ? "valid" : "INVALID (the gauge showed charging: unplug USB)");
            saved = std::fclose(f) == 0;
        }
    }
    ESP_LOGI(TAG, "amp power: %s %s", kPowerFile, saved ? "appended" : "NOT written");

    // The results stay on the screen until a tap or a key.
    if (MetalioEpd_Ready()) {
        ui::Canvas c = MakeCanvas();
        const int w = c.Width();
        c.Fill(15);
        c.DrawTextIn({kMargin, 60, w - 2 * kMargin, 48}, "アンプの電流 (結果)", 0, ui::Align::Left, ui_font::Size::Small);
        int y = 130;
        for (const PowerPhase& p : phases) {
            char draw[16];
            FormatTenths(p.DrawTenths(), false, draw, sizeof(draw));
            std::snprintf(line, sizeof(line), "%s %s: %s mA (%d..%d) %d mV %d 回", p.key, p.name_ja, draw, -p.max_ma,
                          -p.min_ma, p.Mv(), p.samples);
            c.DrawTextIn({kMargin, y, w - 2 * kMargin, kLineH}, line, 0, ui::Align::Left, ui_font::Size::Small);
            y += kLineH;
        }
        y += 20;
        const char* diffs[4][2] = {{"b-a (I2S を開く)", ba}, {"c-b (アンプ入、無音)", cb}, {"d-a (I2S 閉、アンプ入)", da},
                                   {"a2-a (ずれ)", dr}};
        for (const auto& d : diffs) {
            std::snprintf(line, sizeof(line), "%s: %s mA", d[0], d[1]);
            c.DrawTextIn({kMargin, y, w - 2 * kMargin, kLineH}, line, 0, ui::Align::Left, ui_font::Size::Small);
            y += kLineH;
        }
        y += 20;
        c.DrawTextIn({kMargin, y, w - 2 * kMargin, kLineH},
                     valid ? "有効 (充電の値なし)" : "無効: 充電の値がある。USB を抜いて計測し直す", 0,
                     ui::Align::Left, ui_font::Size::Small);
        y += kLineH;
        std::snprintf(line, sizeof(line), "SD: /.cominkos-plus/audiotest_power.txt %s",
                      saved ? "に追記した" : "に書けなかった");
        c.DrawTextIn({kMargin, y, w - 2 * kMargin, kLineH}, line, 4, ui::Align::Left, ui_font::Size::Small);
        y += kLineH;
        std::snprintf(line, sizeof(line), "%s  DMA %s  各 %d 秒 (始めの %d 秒は除く)", when, audio_out::ShapeName(s_shape),
                      kPowerPhaseS, kPowerSkipS);
        c.DrawTextIn({kMargin, y, w - 2 * kMargin, kLineH}, line, 4, ui::Align::Left, ui_font::Size::Small);
        y += kLineH + 20;
        c.DrawTextIn({kMargin, y, w - 2 * kMargin, kLineH}, "どこかをタップするかキーで、試聴の画面に戻る", 4,
                     ui::Align::Left, ui_font::Size::Small);
        viewer::ShowFrame(nullptr, nullptr, viewer::Refresh::Gc16);
    }
    DrainKeys();
    bool touch_down = true; // a touch already down does not count
    for (;;) {
        if (MetalioKeys_TakeShutdownPulse()) return false;
        if (MetalioKeys_TakeEdge()) {
            bool any = false;
            for (int i = 0; i < 4; ++i) {
                MetalioKeyEvents ev;
                if (MetalioKeys_TakeEvents(i, &ev) && ev.pressed) any = true;
            }
            if (any) break;
        }
        metalio_touch_point_t tp;
        const bool pressed = metalio_touch_read(&tp);
        if (pressed && !touch_down) break;
        touch_down = pressed;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    DrainKeys();
    StartPlayer();
    for (auto& s : s_status) s[0] = 0;
    std::snprintf(s_status[kLineNote], sizeof(s_status[kLineNote]), "アンプ計測: b-a %s  c-b %s  d-a %s  ずれ %s mA", ba,
                  cb, da, dr);
    // Wait for the finger off before the audition screen takes taps again.
    for (int i = 0; i < 100; ++i) {
        metalio_touch_point_t tp;
        if (!metalio_touch_read(&tp)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    ShowAuditionScreen();
    return true;
}

// ---- Taps on the audition screen ----

enum class TapResult { None, Leave, PowerOff };

TapResult HandleTap(int x, int y) {
    char line[112];
    for (int row = 0; row < kRows; ++row) {
        for (int col = 0; col < kRowCols[row]; ++col) {
            if (!BoxRect(row, col).Contains(x, y)) continue;
            MetalioVibe_Pulse();
            switch (row) {
                case 0:
                case 1:
                    if (row == 0) s_choice.timbre = col;
                    if (row == 1) s_choice.level = col;
                    FillBank();
                    key_sound_player::Play(ks::SoundId(ks::Button::Next, ks::Kind::Short)); // a sample
                    ShowRows();
                    std::snprintf(line, sizeof(line), "音色 %s、大きさ %s", kChoiceText[0][s_choice.timbre],
                                  kChoiceText[1][s_choice.level]);
                    Note(line);
                    break;
                case 2:
                    s_choice.lead = col;
                    key_sound_player::SetAmpLeadMs(kLeadChoices[col]);
                    ESP_LOGI(TAG, "amp lead: %d ms", kLeadChoices[col]);
                    ShowRows();
                    break;
                case 3:
                    s_choice.hold = col;
                    key_sound_player::SetAmpHoldMs(kHoldChoices[col]);
                    ESP_LOGI(TAG, "amp hold: %d ms (-1: never off)", kHoldChoices[col]);
                    ShowRows();
                    break;
                case 4:
                    if (s_choice.shape != col) {
                        s_choice.shape = col;
                        key_sound_player::Stop();
                        audio_out::Close();
                        LogK3("I2S closed");
                        s_shape = kShapes[col];
                        StartPlayer();
                    }
                    ShowRows();
                    break;
                case kRowActions:
                    if (col == 0) {
                        RunK1();
                    } else if (col == 1) {
                        if (!RunAmpPower()) return TapResult::PowerOff;
                    } else {
                        RunAmpProbe();
                    }
                    DrainKeys();
                    for (auto& p : s_press) p = PressState();
                    break;
                case kRowReplay:
                    key_sound_player::Stop();
                    if (col == 0) {
                        Play(kSequence, sizeof(kSequence) / sizeof(kSequence[0]), "試験の音");
                    } else {
                        Play(kLongTone, sizeof(kLongTone) / sizeof(kLongTone[0]), "1kHz を 5 秒");
                    }
                    StartPlayer();
                    DrainKeys();
                    for (auto& p : s_press) p = PressState();
                    break;
                case kRowExit:
                    return TapResult::Leave;
            }
            return TapResult::None;
        }
    }
    return TapResult::None;
}

constexpr ks::Button kKeyButtons[4] = {ks::Button::Boot, ks::Button::VolUp, ks::Button::VolDown, ks::Button::Power};

// Returns true to power off; false when the audition ends (on to the normal start).
bool Audition() {
    ESP_LOGI(TAG, "audition: start");
    for (auto& s : s_status) s[0] = 0;
    s_shape = kShapes[s_choice.shape];
    if (!FillBank() || !StartPlayer()) {
        ESP_LOGE(TAG, "audition: no sound (bank or I2S); the screen shows anyway");
    }
    std::snprintf(s_status[kLineNote], sizeof(s_status[kLineNote]), "ボタンを押すと音が鳴ります (ログ: AudioTest, KeySound)");
    ShowAuditionScreen();
    DrainKeys();
    for (auto& p : s_press) p = PressState();

    bool touch_down = false;
    int bezel = -1;
    for (;;) {
        if (MetalioKeys_TakeShutdownPulse()) {
            ESP_LOGI(TAG, "audition: power off");
            return true;
        }
        MetalioKeys_TakePowerClick(); // (the power key's press comes from its events)
        for (int i = 0; i < 4; ++i) TakeKey(i, kKeyButtons[i]);
        const int64_t now = esp_timer_get_time();
        for (int b = 0; b < ks::kButtons; ++b) WhileDown(static_cast<ks::Button>(b), now);
        const PressState& boot = s_press[static_cast<int>(ks::Button::Boot)];
        if (boot.down && now - boot.down_us >= kExitHoldUs) break;

        metalio_touch_point_t p;
        const bool pressed = metalio_touch_read(&p);
        if (pressed && !touch_down) {
            bezel = HitBezel(p.raw_x, p.raw_y);
            if (bezel >= 0) OnDown(static_cast<ks::Button>(bezel), now);
        }
        if (!pressed && touch_down) {
            if (bezel >= 0) {
                OnUp(static_cast<ks::Button>(bezel), now);
            } else {
                const TapResult r = HandleTap(p.x, p.y);
                if (r == TapResult::Leave) break;
                if (r == TapResult::PowerOff) {
                    ESP_LOGI(TAG, "audition: power off");
                    return true;
                }
            }
            bezel = -1;
        }
        touch_down = pressed;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGI(TAG, "audition: end");
    return false;
}

} // namespace

void Run() {
    ESP_LOGI(TAG, "audio test: start");
    for (auto& s : s_status) s[0] = 0;
    std::snprintf(s_status[kLineNote], sizeof(s_status[kLineNote]), "結果はシリアルのログにも出ます (AudioTest)");
    ShowScreen();
    SetUpChip();
    Play(kSequence, sizeof(kSequence) / sizeof(kSequence[0]), "試験の音");
    DrainKeys();

    if (Audition()) {
        Leave();
        PowerOff_Execute();
    }

    ESP_LOGI(TAG, "audio test: leaving (amplifier off, I2S closed)");
    Leave();
    SetStatus(kLineNote, "試験を終えました。ふつうに始めます");
    // BOOT let go before the app's own keys start (its release is not a press there).
    const int64_t until = esp_timer_get_time() + 10 * 1000 * 1000;
    while (MetalioKeys_IsDown(kKeyBoot) && esp_timer_get_time() < until) vTaskDelay(pdMS_TO_TICKS(30));
    vTaskDelay(pdMS_TO_TICKS(100));
    DrainKeys();
    ESP_LOGI(TAG, "audio test: end");
}

} // namespace audio_test

#endif // CIP_AUDIOTEST
