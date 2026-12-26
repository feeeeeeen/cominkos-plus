/**
 * @file key_sound.cc
 * @brief Operation sounds (see key_sound.h). Integer per-sample work: a
 *        1024-entry sine table (made once), 32-bit phase accumulators, Q30
 *        envelopes multiplied by a per-sample Q16 decay factor.
 */

#include "key_sound.h"

#if defined(CIP_AUDIOTEST) || !defined(ESP_PLATFORM)

#include <cmath>
#include <cstdlib>

namespace key_sound {

namespace {

// Pentatonic notes (C D E G A) from G5 up, Hz.
constexpr int kNotes[] = {784, 880, 1047, 1175, 1319, 1568, 1760, 2093, 2349};
// Each button's note in kNotes (plan 2.2); the long press adds the next one.
constexpr int kButtonNote[kButtons] = {
    7, // BOOT  C7
    6, // VOL+  A6
    3, // VOL-  D6
    0, // POWER G5
    5, // HOME  G6
    2, // PREV  C6
    4, // NEXT  E6
};

constexpr int kPeaks[kLevels] = {1036, 2063, 4125}; // 32767 * 10^(dB / 20)
constexpr int kDbfs[kLevels] = {-30, -24, -18};

constexpr int FramesOfMs(int ms) {
    return ms * kRateHz / 1000;
}

// Lengths (plan 2.3).
constexpr int kShortFrames = FramesOfMs(40);
constexpr int kLongFirstFrames = FramesOfMs(45);  // the button's note
constexpr int kLongSecondFrames = FramesOfMs(75); // the note above
constexpr int kBlipFrames = FramesOfMs(35);       // each of a double's two
constexpr int kGapFrames = FramesOfMs(30);        // between them
constexpr int kReleaseFrames = FramesOfMs(3);     // linear to 0 at each note's end

constexpr int kTableBits = 10;
int16_t s_sine[1 << kTableBits];
bool s_table_ready = false;

void BuildTable() {
    if (s_table_ready) return;
    // Once, not per sample.
    for (int i = 0; i < (1 << kTableBits); ++i) {
        s_sine[i] = static_cast<int16_t>(std::lround(32767.0 * std::sin(6.283185307179586 * i / (1 << kTableBits))));
    }
    s_table_ready = true;
}

// x^n in Q16.
uint32_t PowQ16(uint32_t x, int n) {
    uint64_t result = 65536;
    uint64_t base = x;
    while (n > 0) {
        if (n & 1) result = (result * base) >> 16;
        base = (base * base) >> 16;
        n >>= 1;
    }
    return static_cast<uint32_t>(result);
}

// The per-sample factor (Q16) that halves the level every `frames` samples.
uint32_t HalvingFactor(int frames) {
    uint32_t lo = 32768;
    uint32_t hi = 65535;
    while (lo < hi) {
        const uint32_t mid = (lo + hi) / 2;
        if (PowQ16(mid, frames) < 32768) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

struct Partial {
    int multiple;         // of the note's pitch
    int amp;              // nominal, full scale 32767 (the sound is scaled afterwards)
    int half_life_frames; // of its decay
    bool square;          // a square wave (the click) instead of a sine
};

struct Voice {
    int attack_frames;
    int count;
    Partial partials[3];
};

const Voice kVoices[kTimbres] = {
    // A: pure sine, 1.5 ms attack, half-life 9 ms.
    {FramesOfMs(3) / 2, 1, {{1, 16384, FramesOfMs(9), false}}},
    // B: wood: the 2nd and 3rd harmonics, soft, die away before the fundamental.
    {FramesOfMs(1), 3, {{1, 16384, FramesOfMs(7), false}, {2, 4096, FramesOfMs(3), false}, {3, 2048, FramesOfMs(2), false}}},
    // C: click: a 1 ms square at 3x the pitch over a quick sine tail (5 ms).
    {FramesOfMs(1) / 2, 2, {{1, 16384, FramesOfMs(5), false}, {3, 8192, FramesOfMs(1), true}}},
};

// One note, `frames` long, nominal amplitude (not scaled yet).
void RenderNote(int hz, const Voice& v, int16_t* out, int frames) {
    uint32_t phase[3] = {0, 0, 0};
    uint32_t step[3];
    uint32_t factor[3];
    uint64_t env[3];
    for (int p = 0; p < v.count; ++p) {
        step[p] = static_cast<uint32_t>((static_cast<uint64_t>(hz) * v.partials[p].multiple << 32) / kRateHz);
        factor[p] = HalvingFactor(v.partials[p].half_life_frames);
        env[p] = 1ull << 30;
    }
    for (int i = 0; i < frames; ++i) {
        int64_t sum = 0;
        for (int p = 0; p < v.count; ++p) {
            int32_t wave = s_sine[phase[p] >> (32 - kTableBits)];
            if (v.partials[p].square) wave = wave >= 0 ? 32767 : -32767;
            sum += (static_cast<int64_t>(wave) * v.partials[p].amp * static_cast<int64_t>(env[p])) >> 45;
            phase[p] += step[p];
            env[p] = (env[p] * factor[p]) >> 16;
        }
        if (i < v.attack_frames) sum = sum * i / v.attack_frames;
        const int left = frames - 1 - i;
        if (left < kReleaseFrames) sum = sum * left / kReleaseFrames;
        if (sum > 32767) sum = 32767;
        if (sum < -32767) sum = -32767;
        out[i] = static_cast<int16_t>(sum);
    }
}

// The whole sound scaled so that its peak is exactly `peak`.
void ScaleTo(int16_t* s, size_t n, int peak) {
    int max = 0;
    for (size_t i = 0; i < n; ++i) max = std::abs(s[i]) > max ? std::abs(s[i]) : max;
    if (max == 0) return;
    for (size_t i = 0; i < n; ++i) {
        const int64_t v = static_cast<int64_t>(s[i]) * peak;
        s[i] = static_cast<int16_t>((v >= 0 ? v + max / 2 : v - max / 2) / max);
    }
}

} // namespace

int PitchHz(Button b) {
    return kNotes[kButtonNote[static_cast<int>(b)]];
}

int UpperPitchHz(Button b) {
    return kNotes[kButtonNote[static_cast<int>(b)] + 1];
}

int PeakOf(Level l) {
    return kPeaks[static_cast<int>(l)];
}

int LevelDbfs(Level l) {
    return kDbfs[static_cast<int>(l)];
}

int LengthMs(Kind k) {
    switch (k) {
        case Kind::Short: return 40;
        case Kind::Long: return 120;
        case Kind::Double: return 100;
    }
    return 0;
}

size_t Frames(Kind k) {
    switch (k) {
        case Kind::Short: return kShortFrames;
        case Kind::Long: return kLongFirstFrames + kLongSecondFrames;
        case Kind::Double: return kBlipFrames * 2 + kGapFrames;
    }
    return 0;
}

const char* ButtonName(Button b) {
    static const char* const kNames[kButtons] = {"BOOT", "VOL+", "VOL-", "POWER", "HOME", "PREV", "NEXT"};
    return kNames[static_cast<int>(b)];
}

const char* KindName(Kind k) {
    static const char* const kNames[kKinds] = {"short", "long", "double"};
    return kNames[static_cast<int>(k)];
}

const char* TimbreName(Timbre t) {
    static const char* const kNames[kTimbres] = {"A sine", "B wood", "C click"};
    return kNames[static_cast<int>(t)];
}

const char* LevelName(Level l) {
    static const char* const kNames[kLevels] = {"small", "medium", "large"};
    return kNames[static_cast<int>(l)];
}

size_t Render(Button b, Kind k, Timbre t, Level l, int16_t* out, size_t capacity) {
    const size_t n = Frames(k);
    if (out == nullptr || capacity < n) return 0;
    BuildTable();
    const Voice& v = kVoices[static_cast<int>(t)];
    switch (k) {
        case Kind::Short:
            RenderNote(PitchHz(b), v, out, kShortFrames);
            break;
        case Kind::Long:
            RenderNote(PitchHz(b), v, out, kLongFirstFrames);
            RenderNote(UpperPitchHz(b), v, out + kLongFirstFrames, kLongSecondFrames);
            break;
        case Kind::Double:
            RenderNote(PitchHz(b), v, out, kBlipFrames);
            for (int i = 0; i < kGapFrames; ++i) out[kBlipFrames + i] = 0;
            RenderNote(PitchHz(b), v, out + kBlipFrames + kGapFrames, kBlipFrames);
            break;
    }
    ScaleTo(out, n, PeakOf(l));
    return n;
}

size_t BankFrames() {
    size_t n = 0;
    for (int k = 0; k < kKinds; ++k) n += Frames(static_cast<Kind>(k));
    return n * kButtons;
}

bool Fill(Timbre t, Level l, int16_t* buffer, size_t capacity, Bank* bank) {
    if (buffer == nullptr || bank == nullptr || capacity < BankFrames()) return false;
    size_t at = 0;
    for (int id = 0; id < kSounds; ++id) {
        const size_t n = Render(ButtonOf(id), KindOf(id), t, l, buffer + at, capacity - at);
        if (n == 0) return false;
        bank->offset[id] = at;
        bank->frames[id] = n;
        at += n;
    }
    bank->samples = buffer;
    bank->timbre = t;
    bank->level = l;
    return true;
}

} // namespace key_sound

#endif
