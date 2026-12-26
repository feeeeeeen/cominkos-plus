/**
 * @file key_sound.h
 * @brief Operation sounds (docs/development-ja.md): one pitch per button,
 *        three ways of pressing, three timbre candidates and three levels.
 *        Pure computation, no ESP-IDF: tested on the PC
 *        (test/host/key_sound_test.cpp).
 *
 * Every sound is 16 kHz mono int16, starts and ends at 0 (a fast attack, a
 * decaying envelope and a short release), and its peak is exactly the
 * level's (the sound is scaled to it after it is made). Per-sample work is
 * integer only; the sine table and the decay factors are made once.
 *
 * Pitches (plan 2.2), all from the pentatonic C D E G A:
 *   POWER G5 784, PREV C6 1047, VOL- D6 1175, NEXT E6 1319,
 *   HOME G6 1568, VOL+ A6 1760, BOOT C7 2093 (Hz)
 * Kinds (plan 2.3): Short one blip (40 ms); Long the button's note then the
 * next pentatonic note up (120 ms); Double two blips (100 ms).
 *
 * Audio test build only for now (CIP_AUDIOTEST); built on the PC always.
 */

#pragma once

#if defined(CIP_AUDIOTEST) || !defined(ESP_PLATFORM)

#include <cstddef>
#include <cstdint>

namespace key_sound {

constexpr int kRateHz = 16000;

enum class Button : uint8_t { Boot, VolUp, VolDown, Power, Home, Prev, Next };
constexpr int kButtons = 7;

enum class Kind : uint8_t { Short, Long, Double };
constexpr int kKinds = 3;

// Timbre candidates for the user to compare (stage 1).
enum class Timbre : uint8_t {
    Sine,  // A: a pure sine, decaying (half-life 9 ms)
    Wood,  // B: sine with a soft 2nd and 3rd harmonic that die away first (wood block)
    Click, // C: a short bright click (square at 3x the pitch, 1 ms) over a quick pitched tail
};
constexpr int kTimbres = 3;

// Peaks: Small -30, Medium -24, Large -18 dBFS (1 kHz at -6 dBFS shook the case).
enum class Level : uint8_t { Small, Medium, Large };
constexpr int kLevels = 3;

constexpr int kSounds = kButtons * kKinds;

int PitchHz(Button b);
/** @brief The next pentatonic note above PitchHz() (a long press's second note). */
int UpperPitchHz(Button b);
int PeakOf(Level l);    // 1036 / 2063 / 4125 (full scale 32767)
int LevelDbfs(Level l); // -30 / -24 / -18
int LengthMs(Kind k);   // 40 / 120 / 100
size_t Frames(Kind k);

const char* ButtonName(Button b); // "BOOT", "VOL+", ...
const char* KindName(Kind k);     // "short", "long", "double"
const char* TimbreName(Timbre t); // "A sine", "B wood", "C click"
const char* LevelName(Level l);   // "small", ...

constexpr int SoundId(Button b, Kind k) {
    return static_cast<int>(b) * kKinds + static_cast<int>(k);
}
inline Button ButtonOf(int id) {
    return static_cast<Button>(id / kKinds);
}
inline Kind KindOf(int id) {
    return static_cast<Kind>(id % kKinds);
}

/**
 * @brief Make one sound.
 * @param out At least Frames(k) samples
 * @return Frames written (Frames(k)), 0 when `capacity` is too small
 */
size_t Render(Button b, Kind k, Timbre t, Level l, int16_t* out, size_t capacity);

/** @brief All kSounds sounds, one after another in one buffer. */
struct Bank {
    const int16_t* samples = nullptr;
    size_t offset[kSounds] = {};
    size_t frames[kSounds] = {};
    Timbre timbre = Timbre::Sine;
    Level level = Level::Small;
};

/** @brief Samples for a whole bank (about 29,000; 58 KB). */
size_t BankFrames();

/**
 * @brief Render every sound into `buffer` (BankFrames() samples) and describe them in `bank`.
 * @return False when `capacity` is too small
 */
bool Fill(Timbre t, Level l, int16_t* buffer, size_t capacity, Bank* bank);

} // namespace key_sound

#endif
