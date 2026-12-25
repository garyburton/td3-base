/* td3-base core: lifecycle, key routing, panel UI state machine (panel slice).
 * Behaviour follows firmware 1.3.7 (addresses in docs/MAP.md).
 * SPDX-License-Identifier: MPL-2.0
 */
#include "td3.h"
#include <string.h>

static int is_delayed_key(uint8_t id)
{
    return id == TD3_KEY_CLEAR || id == TD3_KEY_START_STOP ||
           id == TD3_KEY_BACK || id == TD3_KEY_WRITE_NEXT;
}

static uint8_t pattern_steps(const td3_t *t)
{
    uint8_t s = t->pat[0x32] & 0x3f;
    return s ? s : 16;
}

static void publish_cv(td3_t *t, uint16_t cv)
{
    if (t->cv == cv) return;
    t->cv = cv;
    if (t->io.cv) t->io.cv(t->io.ctx, cv);
}

static void publish_led(td3_t *t)
{
    uint32_t w = TD3_LED_POWER0 | TD3_LED_POWER1;
    if (t->ui == TD3_UI_PITCH) {
        w |= TD3_LED_PITCH;
    } else if (t->ui == TD3_UI_TIME) {
        w |= TD3_LED_TIME;
    } else {
        w |= TD3_LED_NORMAL;
        w |= (t->section == TD3_SECTION_A) ? TD3_LED_ACCENT : TD3_LED_SLIDE;
        if (t->mode == TD3_MODE_PATTERN_WRITE || t->mode == TD3_MODE_PATTERN_PLAY)
            w |= TD3_LED_PATTERN1; /* flashes with the beat on hardware */
    }
    if (t->led == w) return;
    t->led = w;
    if (t->io.led) t->io.led(t->io.ctx, w);
}

static void publish_pins(td3_t *t)
{
    if (t->io.gate) t->io.gate(t->io.ctx, t->gate);
    if (t->io.accent) t->io.accent(t->io.ctx, t->accent);
    if (t->io.slide) t->io.slide(t->io.ctx, t->slide);
}

static void load_pattern(td3_t *t)
{
    memset(t->pat, 0, sizeof t->pat);
    if (t->eeprom && t->eeprom_len >= TD3_PATTERN_BYTES)
        memcpy(t->pat, t->eeprom, TD3_PATTERN_BYTES);
    if ((t->pat[0x32] & 0x3f) == 0) t->pat[0x32] = 0x10;
    if ((t->pat[0x34] | t->pat[0x35]) == 0) { t->pat[0x34] = 0xff; t->pat[0x35] = 0xff; }
}

void td3_init(td3_t *t, const td3_io_t *io, const uint8_t *eeprom, size_t eeprom_len)
{
    memset(t, 0, sizeof *t);
    if (io) t->io = *io;
    t->eeprom = eeprom;
    t->eeprom_len = eeprom_len;
    t->mode = TD3_MODE_TRACK_WRITE;
    t->bpm = 120;
    t->ui = TD3_UI_NORMAL;
    t->section = TD3_SECTION_A;
    load_pattern(t);
    t->cv = TD3_CV_IDLE;
    if (t->io.cv) t->io.cv(t->io.ctx, t->cv);
    publish_led(t);
    publish_pins(t);
}

void td3_set_adc(td3_t *t, uint8_t ch, uint32_t value)
{
    if (ch >= 3) return;
    t->adc[ch] = value;
    if (ch == 0) t->bpm = td3_decode_bpm(value);
    else if (ch == 1) t->group = td3_decode_group(value);
    else {
        uint8_t m = td3_decode_mode(value);
        if (m != t->mode) {
            t->mode = m;
            if (m == TD3_MODE_PATTERN_WRITE || m == TD3_MODE_PATTERN_PLAY) load_pattern(t);
            if (m != TD3_MODE_PATTERN_WRITE) t->ui = TD3_UI_NORMAL;
            publish_led(t);
        }
    }
}

/* ---- edit-mode keys (immediate) ---- */

static void enter_note(td3_t *t, int note)
{
    uint8_t i = t->note_index;
    uint8_t steps = pattern_steps(t);
    if (i >= steps) i = 0;
    t->pat[1 + i] = (uint8_t)(note & 0x7f);
    t->note_index = (uint8_t)((i + 1) % steps);
    publish_cv(t, td3_note_to_cv(note));
}

static void time_set_step(td3_t *t, int kind) /* 0 note, 1 tie, 2 rest */
{
    uint8_t s = t->step_index % pattern_steps(t);
    uint16_t bit = (uint16_t)(1u << s);
    uint16_t mask = (uint16_t)(t->pat[0x34] | ((uint16_t)t->pat[0x35] << 8));
    uint16_t rest = (uint16_t)(t->pat[0x36] | ((uint16_t)t->pat[0x37] << 8));
    if (kind == 0) { mask |= bit; rest &= (uint16_t)~bit; }
    else if (kind == 1) { mask &= (uint16_t)~bit; rest &= (uint16_t)~bit; }
    else { rest |= bit; }
    t->pat[0x34] = (uint8_t)(mask & 0xff);
    t->pat[0x35] = (uint8_t)(mask >> 8);
    t->pat[0x36] = (uint8_t)(rest & 0xff);
    t->pat[0x37] = (uint8_t)(rest >> 8);
}

static void ui_press(td3_t *t, uint8_t id)
{
    switch (id) {
    case TD3_KEY_PITCH_MODE:
        if (t->mode == TD3_MODE_PATTERN_WRITE) {
            if (t->ui == TD3_UI_PITCH) t->note_index = 0; /* back to start */
            else { t->ui = TD3_UI_PITCH; t->note_index = 0; publish_led(t); }
        }
        return;
    case TD3_KEY_TIME_MODE:
        if (t->mode == TD3_MODE_PATTERN_WRITE) {
            if (t->ui == TD3_UI_TIME) t->step_index = 0;
            else { t->ui = TD3_UI_TIME; t->step_index = 0; publish_led(t); }
        }
        return;
    case TD3_KEY_FUNCTION:
        if (t->ui != TD3_UI_NORMAL) { t->ui = TD3_UI_NORMAL; publish_led(t); }
        return;
    case TD3_KEY_ACCENT:
        if (t->ui == TD3_UI_PITCH) {
            t->pat[0x11 + (t->note_index % 16)] ^= 1;
        } else if (t->ui == TD3_UI_TIME) {
            time_set_step(t, 2);
        } else {
            t->section = TD3_SECTION_A; publish_led(t);
        }
        return;
    case TD3_KEY_SLIDE:
        if (t->ui == TD3_UI_PITCH) {
            t->pat[0x21 + (t->note_index % 16)] ^= 1;
        } else {
            t->section = TD3_SECTION_B; publish_led(t);
        }
        return;
    case TD3_KEY_DOWN:
        if (t->ui == TD3_UI_TIME) { time_set_step(t, 0); return; }
        return; /* else octave modifier while held */
    case TD3_KEY_UP:
        if (t->ui == TD3_UI_TIME) { time_set_step(t, 1); return; }
        return; /* else octave modifier while held */
    default:
        break;
    }

    if (id >= TD3_KEY_KB_FIRST && id <= 16 && t->ui == TD3_UI_PITCH) {
        int semi = td3_key_to_semitone(id);
        if (semi < 0) return;
        int note = TD3_NOTE_C2 + semi;
        if (t->key_down[TD3_KEY_UP]) note += 12;
        if (t->key_down[TD3_KEY_DOWN]) note -= 12;
        if (note < TD3_NOTE_MIN) note = TD3_NOTE_MIN;
        if (note > TD3_NOTE_MAX) note = TD3_NOTE_MAX;
        enter_note(t, note);
    }
}

/* ---- delayed commands (fire after ~75 ms held) ---- */

static void ui_command(td3_t *t, uint8_t id)
{
    uint8_t steps = pattern_steps(t);
    switch (id) {
    case TD3_KEY_WRITE_NEXT:
        if (t->ui == TD3_UI_PITCH) {
            uint8_t i = t->note_index % steps;
            int note = (t->pat[1 + i] & 0x7f);
            if (note < TD3_NOTE_MIN) note = TD3_NOTE_MIN;
            publish_cv(t, td3_note_to_cv(note));
            t->note_index = (uint8_t)((i + 1) % steps);
        } else if (t->ui == TD3_UI_TIME) {
            t->step_index = (uint8_t)((t->step_index + 1) % steps);
        }
        break;
    case TD3_KEY_BACK:
        if (t->ui == TD3_UI_PITCH) {
            if (t->note_index > 0) t->note_index--;
            else t->note_index = (uint8_t)(steps - 1);
        } else if (t->ui == TD3_UI_TIME) {
            if (t->step_index > 0) t->step_index--;
        }
        break;
    case TD3_KEY_CLEAR:
        /* pattern clear / tap-write handled in later slice */
        break;
    case TD3_KEY_START_STOP:
        /* sequencer start/stop handled in the sequencer slice */
        break;
    default:
        break;
    }
}

void td3_key_raw(td3_t *t, uint8_t id, uint8_t down)
{
    if (id >= TD3_KEY_COUNT) return;
    if (down) {
        if (t->key_down[id]) return;
        t->key_down[id] = 1;
        t->key_t0[id] = t->now;
        t->key_fired[id] = 0;
        if (!is_delayed_key(id)) ui_press(t, id);
    } else {
        if (!t->key_down[id]) return;
        t->key_down[id] = 0;
    }
}

void td3_run_cycles(td3_t *t, uint64_t cycles)
{
    t->now += cycles;
    static const uint8_t delayed[] = { TD3_KEY_CLEAR, TD3_KEY_START_STOP,
                                       TD3_KEY_BACK, TD3_KEY_WRITE_NEXT };
    for (unsigned i = 0; i < sizeof delayed / sizeof delayed[0]; i++) {
        uint8_t id = delayed[i];
        if (t->key_down[id] && !t->key_fired[id] &&
            (t->now - t->key_t0[id]) >= TD3_HOLD_CYCLES) {
            t->key_fired[id] = 1;
            ui_command(t, id);
        }
    }
}
