/**
 * @file my_waveform_stretch.h
 * @brief Longer gray tables: more erase / saturation phases (the waveform
 *        "強め", and the ghosting investigation build, -DCIP_GHOST=1).
 *
 * The reverse of my_waveform_trim.c: each transition of a gray table
 * (data[frame][to][from / 4], 2-bit actions 1 = towards black, 2 = towards
 * white) is read as [rest][erase][saturation][gray tail][hold]. The erase
 * is the run away from the target's end (white for the dark targets, black
 * for white), the saturation the run towards it. Each run that is there
 * gets `erase_add` / `saturation_add` more phases; a transition without an
 * erase (from white to a dark gray, say) gets none, so the table still
 * erases as long as the previous color needs, only longer. The sequences
 * are aligned at their ends again, so the gray tails stay in step, and the
 * hold at the end is kept. With 0 / 0 the table comes out as it went in
 * (when every sequence of the source ends on the same phase, as the
 * vendor's GC16 and GL16 do).
 *
 * A transition with no action stays without one (GL16's white -> white;
 * its one white tick is added after stretching, my_waveform.c).
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Most phases a stretched table may have. */
#define MY_WAVEFORM_STRETCH_MAX_PHASES 96

/** @brief Action of one transition in one phase (0 none, 1 black, 2 white). */
int my_waveform_action(const uint8_t* table, int frame, int to, int from);

/**
 * @brief Write the stretched table of `source` to `out`.
 * @param source data[phases][16][4] of the source table
 * @param out    room for `capacity` phases of [16][4]; must not overlap `source`
 * @return Phases of the new table; 0 when the arguments are wrong or it
 *         does not fit
 */
int my_waveform_stretch(const uint8_t* source, int phases, int erase_add, int saturation_add, uint8_t* out,
                        int capacity);

#ifdef __cplusplus
}
#endif
