// waveform_stretch_test.exe: the longer gray tables
// (main/boards/metalio-e-ink4-plus/display/waveforms/my_waveform_stretch.c) on
// the vendor's GC16 and GL16 tables, and the waveform "強め" as
// my_waveform.c builds it (my_waveform_init(), my_waveform_strong()).
//
//   waveform_stretch_test.exe          checks
//   waveform_stretch_test.exe show     also prints the sequences of some transitions
//                                      (. rest, B towards black, W towards white)

#include "my_waveform.h"
#include "my_waveform_stretch.h"

#include <cstdio>
#include <cstring>
#include <vector>

// Defined in my_waveform.c (the vendor headers, compiled there as C).
extern "C" const uint8_t my_gc_25_0_data[48][16][4];
extern "C" const uint8_t my_gl_25_0_data[48][16][4];

namespace {

constexpr int kMax = MY_WAVEFORM_STRETCH_MAX_PHASES;
int g_failures = 0;

void Check(bool ok, const char* what, int a = 0, int b = 0, int c = 0) {
    if (ok) return;
    ++g_failures;
    std::printf("FAIL %s (%d %d %d)\n", what, a, b, c);
}

int Action(const uint8_t* table, int f, int to, int from) {
    return my_waveform_action(table, f, to, from);
}

struct Parts {
    int start = 0;      // first action
    int end = 0;        // after the last action
    int erase = 0;      // run away from the target's end
    int saturation = 0; // run towards it
    std::vector<int> tail;
};

Parts Split(const uint8_t* table, int phases, int to, int from) {
    Parts p;
    std::vector<int> seq(phases);
    for (int f = 0; f < phases; ++f) seq[f] = Action(table, f, to, from);
    const int sat = to == 15 ? 2 : 1;
    const int erase = to == 15 ? 1 : 2;
    while (p.start < phases && seq[p.start] == 0) ++p.start;
    p.end = phases;
    while (p.end > p.start && seq[p.end - 1] == 0) --p.end;
    int i = p.start;
    while (i < p.end && seq[i] == erase) ++i, ++p.erase;
    while (i < p.end && seq[i] == sat) ++i, ++p.saturation;
    for (; i < p.end; ++i) p.tail.push_back(seq[i]);
    return p;
}

void Show(const uint8_t* table, int phases, const char* title) {
    std::printf("%s (%d phases)\n", title, phases);
    const int levels[] = {0, 4, 8, 12, 15};
    for (int to : levels) {
        for (int from : levels) {
            std::printf("  to %2d from %2d ", to, from);
            for (int f = 0; f < phases; ++f) std::putchar(".BW3"[Action(table, f, to, from)]);
            std::putchar('\n');
        }
    }
}

// The phase my_waveform.c's gl16_white_tick() drives 15 -> 15 on: the last
// one where another transition to 15 pushes white.
int ExpectedTick(const uint8_t* table, int phases) {
    for (int f = phases - 1; f >= 0; --f) {
        for (int from = 0; from < 15; ++from) {
            if (Action(table, f, 15, from) == 2) return f;
        }
    }
    return phases > 2 ? phases - 3 : 0;
}

// The stretch of one vendor table: 0 / 0 gives it back; erase / saturation
// runs exactly that much longer, tails and the hold kept, ends aligned.
void CheckStretch(const uint8_t* source, const char* name, bool show) {
    const int phases = 48;
    std::vector<uint8_t> out(static_cast<size_t>(kMax) * 64);

    const int same = my_waveform_stretch(source, phases, 0, 0, out.data(), kMax);
    Check(same == phases, "0/0 keeps the phase count", same);
    Check(std::memcmp(out.data(), source, static_cast<size_t>(phases) * 64) == 0, "0/0 keeps the table");
    if (show) Show(source, phases, name);

    // The source: every transition ends on the same phase (the stretch aligns the ends).
    int source_end = -1;
    for (int to = 0; to < 16; ++to) {
        for (int from = 0; from < 16; ++from) {
            const Parts p = Split(source, phases, to, from);
            if (p.end == p.start) continue;
            if (source_end < 0) source_end = p.end;
            Check(p.end == source_end, "source ends aligned", to, from, p.end);
        }
    }

    const int kinds[][2] = {{2, 0}, {4, 0}, {0, 2}, {0, 4}, {4, 4}};
    for (const auto& k : kinds) {
        const int e_add = k[0];
        const int s_add = k[1];
        const int n = my_waveform_stretch(source, phases, e_add, s_add, out.data(), kMax);
        Check(n > 0, "stretched", e_add, s_add);
        if (n <= 0) continue;
        std::printf("%s erase +%d, saturation +%d: %d phases (standard %d)\n", name, e_add, s_add, n, phases);
        Check(n <= phases + e_add + s_add, "no more than the added phases", e_add, s_add, n);
        int end = -1;
        for (int to = 0; to < 16; ++to) {
            for (int from = 0; from < 16; ++from) {
                const Parts a = Split(source, phases, to, from);
                const Parts b = Split(out.data(), n, to, from);
                if (a.end == a.start) {
                    Check(b.end == b.start, "empty stays empty", to, from);
                    continue;
                }
                Check(b.erase == (a.erase > 0 ? a.erase + e_add : 0), "erase run", to, from, b.erase);
                Check(b.saturation == (a.saturation > 0 ? a.saturation + s_add : 0), "saturation run", to, from,
                      b.saturation);
                Check(b.tail == a.tail, "tail kept", to, from);
                if (end < 0) end = b.end;
                Check(b.end == end, "ends aligned", to, from, b.end);
                Check(n - b.end == phases - source_end, "hold kept", to, from, n - b.end);
            }
        }
        if (show) {
            char title[64];
            std::snprintf(title, sizeof(title), "%s erase +%d saturation +%d", name, e_add, s_add);
            Show(out.data(), n, title);
        }
    }
}

const EpdWaveformPhases* ModePhases(const EpdWaveform* wf, int type) {
    for (int m = 0; m < wf->num_modes; ++m) {
        if (wf->mode_data[m]->type == type) return wf->mode_data[m]->range_data[0];
    }
    return nullptr;
}

} // namespace

int main(int argc, char** argv) {
    const bool show = argc > 1 && std::strcmp(argv[1], "show") == 0;
    const uint8_t* gc = &my_gc_25_0_data[0][0][0];
    const uint8_t* gl = &my_gl_25_0_data[0][0][0];
    CheckStretch(gc, "GC16", show);
    // GL16's source has no 15 -> 15 action (its white tick is added after).
    for (int f = 0; f < 48; ++f) Check(Action(gl, f, 15, 15) == 0, "GL16 source: white -> white undriven", f);
    CheckStretch(gl, "GL16", show);

    // Wrong arguments and too little room.
    std::vector<uint8_t> out(static_cast<size_t>(kMax) * 64);
    Check(my_waveform_stretch(gc, 48, -1, 0, out.data(), kMax) == 0, "negative add");
    Check(my_waveform_stretch(gc, 48, 4, 4, out.data(), 48) == 0, "no room");
    Check(my_waveform_stretch(nullptr, 48, 0, 0, out.data(), kMax) == 0, "no source");

    // The waveforms as the firmware builds them.
    my_waveform_init();
    const EpdWaveform* standard = &MY_WAVEFORM;
    const EpdWaveform* strong = my_waveform_strong();
    Check(strong != nullptr, "strong waveform made");
    if (strong != nullptr) {
        const EpdWaveformPhases* std_du = ModePhases(standard, 1);
        const EpdWaveformPhases* std_gc = ModePhases(standard, 2);
        const EpdWaveformPhases* std_gl = ModePhases(standard, 5);
        const EpdWaveformPhases* st_du = ModePhases(strong, 1);
        const EpdWaveformPhases* st_gc = ModePhases(strong, 2);
        const EpdWaveformPhases* st_gl = ModePhases(strong, 5);
        Check(std_du && std_gc && std_gl && st_du && st_gc && st_gl, "modes DU, GC16, GL16 in both");
        if (std_du && std_gc && std_gl && st_du && st_gc && st_gl) {
            Check(strong->num_modes == standard->num_modes, "same number of modes");
            Check(st_du == std_du, "DU: the standard one");
            // The standard tables are the vendor's (GL16 plus its white tick).
            Check(std_gc->phases == 48 && std::memcmp(std_gc->luts, gc, 48 * 64) == 0, "standard GC16 = vendor");
            Check(std_gl->phases == 48, "standard GL16 48 phases");
            const int std_tick = ExpectedTick(gl, 48);
            for (int f = 0; f < 48; ++f) {
                for (int to = 0; to < 16; ++to) {
                    for (int from = 0; from < 16; ++from) {
                        const int want = to == 15 && from == 15 ? (f == std_tick ? 2 : 0) : Action(gl, f, to, from);
                        Check(Action(std_gl->luts, f, to, from) == want, "standard GL16 = vendor + tick", f, to, from);
                    }
                }
            }
            // Strong GC16: the vendor's, saturation +4.
            const int n_gc = my_waveform_stretch(gc, 48, 0, 4, out.data(), kMax);
            Check(st_gc->phases == n_gc && n_gc == 52, "strong GC16 52 phases", st_gc->phases);
            Check(std::memcmp(st_gc->luts, out.data(), static_cast<size_t>(n_gc) * 64) == 0, "strong GC16 = stretch");
            // Strong GL16: the vendor's, saturation +4, then the one white tick.
            const int n_gl = my_waveform_stretch(gl, 48, 0, 4, out.data(), kMax);
            Check(st_gl->phases == n_gl && n_gl == 52, "strong GL16 52 phases", st_gl->phases);
            const int tick = ExpectedTick(out.data(), n_gl);
            int white_white = 0;
            for (int f = 0; f < st_gl->phases; ++f) {
                for (int to = 0; to < 16; ++to) {
                    for (int from = 0; from < 16; ++from) {
                        const int got = Action(st_gl->luts, f, to, from);
                        if (to == 15 && from == 15) {
                            if (got != 0) ++white_white;
                            Check(got == (f == tick ? 2 : 0), "strong GL16 white tick", f, got);
                        } else {
                            Check(got == Action(out.data(), f, to, from), "strong GL16 = stretch", f, to, from);
                        }
                    }
                }
            }
            Check(white_white == 1, "strong GL16: white -> white driven once", white_white);
            // The tick keeps its place from the end (the hold after it).
            Check(st_gl->phases - tick == std_gl->phases - std_tick, "tick as far from the end", tick, std_tick);
            std::printf("strong: GC16 %d, GL16 %d phases; GL16 white tick at %d (standard %d of 48)\n",
                        st_gc->phases, st_gl->phases, tick, std_tick);
            if (show) Show(st_gl->luts, st_gl->phases, "strong GL16");
        }
    }

    if (g_failures == 0) {
        std::printf("waveform_stretch_test: all passed\n");
        return 0;
    }
    std::printf("waveform_stretch_test: %d failure(s)\n", g_failures);
    return 1;
}
