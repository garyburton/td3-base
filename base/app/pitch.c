/* Keyboard mapping and pitch CV conversion (firmware table 0x20000C7C / FUN_0800767C).
 * CV = 6120 + 255 * (note - 0x18), notes 0x0C..0x30 (C-1 .. C+2 relative to C2).
 * SPDX-License-Identifier: MPL-2.0
 */
#include "td3.h"

int td3_key_to_semitone(uint8_t key_id)
{
    if (key_id < TD3_KEY_KB_FIRST || key_id > 16) return -1;
    return (int)key_id - (int)TD3_KEY_KB_FIRST; /* C..C : 0..12 semitones */
}

uint16_t td3_note_to_cv(int note)
{
    if (note < TD3_NOTE_MIN) note = TD3_NOTE_MIN;
    if (note > TD3_CV_NOTE_MAX) note = TD3_CV_NOTE_MAX;
    return (uint16_t)(TD3_CV_C2 + (int)TD3_CV_STEP * (note - TD3_NOTE_C2));
}
