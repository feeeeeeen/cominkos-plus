/**
 * @file my_waveform_stretch.c
 * @brief Longer gray tables (see my_waveform_stretch.h).
 */

#include "my_waveform_stretch.h"

#include <string.h>

#define BYTES_PER_PHASE (16 * 4)

static void set_action(uint8_t* table, int frame, int to, int from, int action) {
    const int shift = 6 - 2 * (from % 4);
    uint8_t* b = &table[(frame * 16 + to) * 4 + from / 4];
    *b = (uint8_t)((*b & ~(3 << shift)) | (action << shift));
}

static int run_length(const uint8_t* seq, int start, int end, int value) {
    int n = 0;
    while (start + n < end && seq[start + n] == value) ++n;
    return n;
}

// One transition, stretched: its actions without the rest before and the
// hold after. Returns the length.
static int stretch_one(const uint8_t* seq, int phases, int to, int erase_add, int saturation_add, uint8_t* out) {
    const int saturation = to == 15 ? 2 : 1;
    const int erase = to == 15 ? 1 : 2;
    int a = 0;
    while (a < phases && seq[a] == 0) ++a;
    int z = phases;
    while (z > a && seq[z - 1] == 0) --z;
    if (a >= z) return 0;
    const int e = run_length(seq, a, z, erase);
    const int s = run_length(seq, a + e, z, saturation);
    const int new_e = e > 0 ? e + erase_add : 0;
    const int new_s = s > 0 ? s + saturation_add : 0;
    int n = 0;
    for (int i = 0; i < new_e && n < MY_WAVEFORM_STRETCH_MAX_PHASES; ++i) out[n++] = (uint8_t)erase;
    for (int i = 0; i < new_s && n < MY_WAVEFORM_STRETCH_MAX_PHASES; ++i) out[n++] = (uint8_t)saturation;
    for (int i = a + e + s; i < z && n < MY_WAVEFORM_STRETCH_MAX_PHASES; ++i) out[n++] = seq[i];
    return n;
}

int my_waveform_action(const uint8_t* table, int frame, int to, int from) {
    return (table[(frame * 16 + to) * 4 + from / 4] >> (6 - 2 * (from % 4))) & 3;
}

int my_waveform_stretch(const uint8_t* source, int phases, int erase_add, int saturation_add, uint8_t* out,
                        int capacity) {
    if (source == NULL || out == NULL || phases <= 0 || phases > MY_WAVEFORM_STRETCH_MAX_PHASES || erase_add < 0 ||
        saturation_add < 0) {
        return 0;
    }
    // The hold: phases after the last action of any transition.
    int last = 0;
    for (int f = 0; f < phases; ++f) {
        for (int to = 0; to < 16; ++to) {
            for (int from = 0; from < 16; ++from) {
                if (my_waveform_action(source, f, to, from) != 0) last = f + 1;
            }
        }
    }
    const int hold = phases - last;

    int longest = 0;
    int total = 0;
    uint8_t seq[MY_WAVEFORM_STRETCH_MAX_PHASES];
    uint8_t stretched[MY_WAVEFORM_STRETCH_MAX_PHASES];
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1) {
            total = longest + hold;
            if (total <= 0 || total > capacity || total > MY_WAVEFORM_STRETCH_MAX_PHASES) return 0;
            memset(out, 0, (size_t)total * BYTES_PER_PHASE);
        }
        for (int to = 0; to < 16; ++to) {
            for (int from = 0; from < 16; ++from) {
                for (int f = 0; f < phases; ++f) seq[f] = (uint8_t)my_waveform_action(source, f, to, from);
                const int n = stretch_one(seq, phases, to, erase_add, saturation_add, stretched);
                if (pass == 0) {
                    if (n > longest) longest = n;
                    continue;
                }
                const int start = longest - n;
                for (int i = 0; i < n; ++i) set_action(out, start + i, to, from, stretched[i]);
            }
        }
    }
    return total;
}
