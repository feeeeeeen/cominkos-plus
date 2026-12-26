// key_sound_test.exe: the operation sounds (main/app/key_sound.h,
// docs/development-ja.md): every button x kind x timbre x level is
// the right length, starts and ends at 0, peaks exactly at the level and
// never clips; the buttons' pitches are distinct and in the plan's order
// (rising zero crossings of the pure sine); a long press's second note is
// higher; a double has silence between its blips; the sound decays.
// With an argument DIR, also writes each sound as a WAV file there
// (to listen on the PC; the device's speaker sounds different).

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "key_sound.h"

namespace ks = key_sound;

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

// Rising zero crossings in [from, to).
int Crossings(const std::vector<int16_t>& s, size_t from, size_t to) {
    int n = 0;
    for (size_t i = from + 1; i < to; ++i) {
        if (s[i - 1] < 0 && s[i] >= 0) ++n;
    }
    return n;
}

double Energy(const std::vector<int16_t>& s, size_t from, size_t to) {
    double e = 0;
    for (size_t i = from; i < to; ++i) e += static_cast<double>(s[i]) * s[i];
    return e;
}

void WriteWav(const std::string& path, const std::vector<int16_t>& s) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return;
    const uint32_t data = static_cast<uint32_t>(s.size() * 2);
    const uint32_t rate = ks::kRateHz;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f);
    u32(36 + data);
    std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16);
    u16(1);
    u16(1);
    u32(rate);
    u32(rate * 2);
    u16(2);
    u16(16);
    std::fwrite("data", 1, 4, f);
    u32(data);
    std::fwrite(s.data(), 2, s.size(), f);
    std::fclose(f);
}

std::string Name(ks::Button b, ks::Kind k, ks::Timbre t, ks::Level l) {
    return std::string(ks::ButtonName(b)) + " " + ks::KindName(k) + " " + ks::TimbreName(t) + " " + ks::LevelName(l);
}

} // namespace

int main(int argc, char** argv) {
    const char* wav_dir = argc > 1 ? argv[1] : nullptr;

    Check(ks::Frames(ks::Kind::Short) == 640, "short is 40 ms");
    Check(ks::Frames(ks::Kind::Long) == 1920, "long is 120 ms");
    Check(ks::Frames(ks::Kind::Double) == 1600, "double is 100 ms");

    for (int t = 0; t < ks::kTimbres; ++t) {
        for (int l = 0; l < ks::kLevels; ++l) {
            const auto timbre = static_cast<ks::Timbre>(t);
            const auto level = static_cast<ks::Level>(l);
            const int peak = ks::PeakOf(level);
            for (int b = 0; b < ks::kButtons; ++b) {
                for (int k = 0; k < ks::kKinds; ++k) {
                    const auto button = static_cast<ks::Button>(b);
                    const auto kind = static_cast<ks::Kind>(k);
                    const std::string what = Name(button, kind, timbre, level);
                    std::vector<int16_t> s(ks::Frames(kind) + 8, 12345);
                    const size_t n = ks::Render(button, kind, timbre, level, s.data(), s.size());
                    Check(n == ks::Frames(kind), what + ": length");
                    Check(s[n] == 12345, what + ": nothing past the end");
                    s.resize(n);
                    Check(s.front() == 0 && s.back() == 0, what + ": starts and ends at 0");
                    int max = 0;
                    bool clip = false;
                    for (int16_t v : s) {
                        max = std::abs(v) > max ? std::abs(v) : max;
                        if (v == -32768 || v == 32767) clip = true;
                    }
                    Check(max == peak, what + ": peak " + std::to_string(max) + " = " + std::to_string(peak));
                    Check(!clip, what + ": no clipping");
                    // Smooth start: no big step from silence.
                    Check(std::abs(s[1]) < peak / 2, what + ": soft start");
                    if (kind == ks::Kind::Short) {
                        const size_t q = n / 4;
                        Check(Energy(s, 3 * q, n) < Energy(s, 0, q) / 4, what + ": decays");
                    }
                    if (kind == ks::Kind::Double) {
                        bool quiet = true;
                        for (size_t i = 560; i < 1040; ++i) quiet = quiet && s[i] == 0;
                        Check(quiet, what + ": silence between the blips");
                        Check(Energy(s, 0, 560) > 0 && Energy(s, 1040, n) > 0, what + ": two blips");
                    }
                    if (wav_dir != nullptr && level == ks::Level::Large) {
                        std::string file = std::string(wav_dir) + "/" + std::to_string(t) + "_" +
                                           ks::ButtonName(button) + "_" + ks::KindName(kind) + ".wav";
                        for (char& c : file) {
                            if (c == '+') c = 'p';
                        }
                        WriteWav(file, s);
                    }
                }
            }
        }
    }

    // Pitches: from the pure sine's rising zero crossings over 40 ms.
    {
        int previous_crossings = 0;
        // The plan's order from low to high: POWER, PREV, VOL-, NEXT, HOME, VOL+, BOOT.
        const ks::Button order[] = {ks::Button::Power, ks::Button::Prev, ks::Button::VolDown, ks::Button::Next,
                                    ks::Button::Home,  ks::Button::VolUp, ks::Button::Boot};
        for (ks::Button b : order) {
            std::vector<int16_t> s(ks::Frames(ks::Kind::Short));
            ks::Render(b, ks::Kind::Short, ks::Timbre::Sine, ks::Level::Large, s.data(), s.size());
            const int c = Crossings(s, 0, s.size());
            const int expected = ks::PitchHz(b) * 40 / 1000;
            Check(std::abs(c - expected) <= 1, std::string(ks::ButtonName(b)) + ": " + std::to_string(c) +
                                                   " crossings in 40 ms (pitch " + std::to_string(ks::PitchHz(b)) + ")");
            Check(c > previous_crossings, std::string(ks::ButtonName(b)) + ": higher than the one below");
            std::printf("pitch %-5s %4d Hz (%d crossings in 40 ms), long's second note %4d Hz\n", ks::ButtonName(b),
                        ks::PitchHz(b), c, ks::UpperPitchHz(b));
            previous_crossings = c;

            // The long sound's second note is higher than its first.
            std::vector<int16_t> l(ks::Frames(ks::Kind::Long));
            ks::Render(b, ks::Kind::Long, ks::Timbre::Sine, ks::Level::Large, l.data(), l.size());
            const int first = Crossings(l, 0, 720) * 1000 / 45;
            const int second = Crossings(l, 720, l.size()) * 1000 / 75;
            Check(second > first, std::string(ks::ButtonName(b)) + ": long press rises (" + std::to_string(first) +
                                      " -> " + std::to_string(second) + " Hz)");
        }
    }

    // A bank of every sound.
    {
        std::vector<int16_t> buf(ks::BankFrames());
        ks::Bank bank;
        Check(!ks::Fill(ks::Timbre::Wood, ks::Level::Medium, buf.data(), buf.size() - 1, &bank),
              "bank: too small refused");
        Check(ks::Fill(ks::Timbre::Wood, ks::Level::Medium, buf.data(), buf.size(), &bank), "bank filled");
        size_t total = 0;
        for (int id = 0; id < ks::kSounds; ++id) {
            Check(bank.offset[id] == total, "bank: offsets in order");
            Check(bank.frames[id] == ks::Frames(ks::KindOf(id)), "bank: lengths");
            total += bank.frames[id];
        }
        Check(total == ks::BankFrames(), "bank: all of it used");
        std::printf("bank: %u samples (%u bytes)\n", static_cast<unsigned>(total), static_cast<unsigned>(total * 2));
    }

    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
