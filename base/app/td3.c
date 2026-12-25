/* td3-base core: lifecycle, key routing, panel UI, sequencer + MIDI out.
 * Behaviour follows firmware 1.3.7 (addresses in docs/MAP.md).
 * SPDX-License-Identifier: MPL-2.0
 */
#include "td3.h"
#include <string.h>

/* ------------------------------------------------------------------ helpers */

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

static uint16_t pattern_mask(const td3_t *t)
{
    return (uint16_t)(t->pat[0x34] | ((uint16_t)t->pat[0x35] << 8));
}
static uint16_t pattern_rest(const td3_t *t)
{
    return (uint16_t)(t->pat[0x36] | ((uint16_t)t->pat[0x37] << 8));
}

/* FUN_08004360: 0 = rest, 1 = tie, 2 = note at step */
static int pattern_step_kind(const td3_t *t, uint8_t step)
{
    uint32_t bit = 1u << (step & 31);
    if (pattern_rest(t) & bit) return 0;
    if (!(pattern_mask(t) & bit)) return 1;
    return 2;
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
        if (t->mode == TD3_MODE_PATTERN_WRITE || t->mode == TD3_MODE_PATTERN_PLAY) {
            if (t->seq.blink_bit) w |= TD3_LED_PATTERN1; /* flashes with the beat */
            if (t->seq.active) w |= TD3_LED_START;
        }
    }
    if (t->led == w) return;
    t->led = w;
    if (t->io.led) t->io.led(t->io.ctx, w);
}

static void publish_gate(td3_t *t)
{
    if (t->io.gate) t->io.gate(t->io.ctx, t->gate);
}
static void publish_accent(td3_t *t)
{
    if (t->io.accent) t->io.accent(t->io.ctx, t->accent);
}

static void midi_send(td3_t *t, uint8_t b)
{
    if (t->io.midi_out) t->io.midi_out(t->io.ctx, b);
}

/* GROUP knob selects a bank of 16 patterns (observed: block 48/32/16/0) */
static uint16_t group_pattern_block(uint32_t adc)
{
    if (adc < 0x300u) return 48;
    if (adc < 0x700u) return 32;
    if (adc < 0xb00u) return 16;
    return 0;
}

static void load_pattern(td3_t *t)
{
    memset(t->pat, 0, sizeof t->pat);
    uint32_t off = (uint32_t)group_pattern_block(t->adc[1]) * 0x40u;
    if (t->eeprom && t->eeprom_len >= off + TD3_PATTERN_BYTES)
        memcpy(t->pat, t->eeprom + off, TD3_PATTERN_BYTES);
    if ((t->pat[0x32] & 0x3f) == 0) t->pat[0x32] = 0x10;
    if ((t->pat[0x34] | t->pat[0x35]) == 0) { t->pat[0x34] = 0xff; t->pat[0x35] = 0xff; }
}

/* ------------------------------------------------------------ sequencer core */

/* TIMER13 period from BPM (FUN_08008a38): CAR = (6000000/BPM + 12)/24, PSC = 0x68f */
static void seq_set_tempo(td3_t *t)
{
    uint32_t bpm = t->bpm ? t->bpm : 120;
    uint32_t car = (6000000u / bpm + 12u) / 24u;
    uint32_t psc = 0x68fu;
    if (car > 0x186au) car = 0x186au;
    if (car < 0x340u) car = 0x340u;
    while (car > 0xffffu) { car = (car + 2u) >> 2; psc <<= 2; }
    t->seq.t13_car = (uint16_t)car;
    t->seq.t13_psc = (uint16_t)psc;
}

static uint64_t seq_period(const td3_t *t)
{
    return (uint64_t)(t->seq.t13_car + 1u) * (uint64_t)(t->seq.t13_psc + 1u);
}

static void drain_clock(td3_t *t)
{
    while (t->seq.clock_pending) {
        t->seq.clock_pending--;
        midi_send(t, 0xf8);
    }
}

/* FUN_08008294: sub-tick/blink limits from the pattern triplet flag */
static void seq_apply_limits(td3_t *t)
{
    if (t->pat[0x31] == 0) {
        t->seq.sub_limit = 2;
        t->seq.blink_limit = 3;
    } else {
        t->seq.sub_limit = 3;
        t->seq.blink_limit = 2;
    }
}

/* FUN_08007d40 */
static void seq_blink(td3_t *t)
{
    t->seq.blink_cur++;
    if (t->seq.blink_cur > t->seq.blink_limit) {
        t->seq.blink_cur = 0;
        t->seq.blink_bit ^= 1;
        publish_led(t);
    }
}

/* FUN_08007e04: MIDI note on (+ store note/vel, mark note active) */
static void seq_note_on(td3_t *t, int pitch, uint8_t vel)
{
    uint8_t note = (uint8_t)(pitch + 0x0c);
    t->seq.midi_note = note;
    t->seq.midi_vel = vel;
    t->seq.note_active = 1;
    midi_send(t, 0x90);
    midi_send(t, note);
    midi_send(t, vel);
}

/* FUN_08007e58: legato/slide note on (defers old note-off to the main loop) */
static void seq_note_on_legato(td3_t *t, int pitch, uint8_t vel)
{
    uint8_t note = (uint8_t)(pitch + 0x0c);
    t->seq.slide_note = note;
    t->seq.midi_vel = vel;
    t->seq.slide_pending = 1;
    midi_send(t, 0x90);
    midi_send(t, note);
    midi_send(t, vel);
}

/* FUN_08007d90: note off */
static void seq_note_off(td3_t *t)
{
    midi_send(t, 0x80);
    midi_send(t, t->seq.midi_note);
    midi_send(t, 0x40);
    t->seq.note_active = 0;
}

/* FUN_08007dd0: main-loop completion of a legato note-on */
static void seq_legato_complete(td3_t *t)
{
    if (!t->seq.slide_pending) return;
    seq_note_off(t);
    t->seq.slide_pending = 0;
    t->seq.note_active = 1;
    t->seq.midi_note = t->seq.slide_note;
}

/* FUN_08008004: play one step */
static void seq_step_player(td3_t *t)
{
    uint8_t step = t->seq.step;
    int kind = pattern_step_kind(t, step);
    if (kind != 0) {
        if (kind == 2) {
            uint32_t ni = t->seq.note_idx % 16u;
            int pitch = (int)(t->pat[1 + ni] & 0x7f) + (int)t->seq.transpose;
            publish_cv(t, td3_note_to_cv(pitch));
            uint8_t acc = t->pat[0x11 + ni] != 0;
            t->accent = acc ? 1 : 0;
            publish_accent(t);
            t->gate = 1; /* gate-off-request flag 0x20001450 is clear while running */
            publish_gate(t);
            uint8_t vel = acc ? 0x70 : 0x50;
            if (t->seq.slide_state == 0) {
                seq_note_on(t, pitch, vel);
            } else {
                seq_note_on_legato(t, pitch, vel);
                t->seq.slide_state = 0;
            }
            t->seq.slide_state = (t->pat[0x21 + ni] != 0) ? 1 : 0;
            t->seq.note_idx = (uint8_t)(ni + 1u);
        }
    } else {
        if (t->gate) { t->gate = 0; publish_gate(t); }
        t->seq.slide_state = 0;
    }

    if (step < (uint8_t)((t->pat[0x32] & 0x3f) - 1u)) {
        t->seq.step = (uint8_t)(step + 1u);
    } else {
        /* FUN_080080cc: end of pattern (next pattern / track chaining is a later slice) */
        t->seq.step = 0;
        t->seq.note_idx = 0;
    }
}

/* FUN_08007ca4: half-step gate/MIDI-off check */
static void seq_half_step(td3_t *t)
{
    int kind = pattern_step_kind(t, t->seq.step);
    if (kind != 1 && t->seq.slide_state == 0) {
        if (t->gate) { t->gate = 0; publish_gate(t); }
        if (t->seq.note_active) seq_note_off(t);
    }
}

/* FUN_08007ce4 */
static void seq_step_wrap(td3_t *t)
{
    if (!t->seq.active) return;
    if (t->seq.step == 0) {
        t->seq.blink_cur = t->seq.blink_limit;
        t->seq.blink_bit = 0;
        publish_led(t);
    }
    seq_step_player(t);
}

/* FUN_08007fe4 */
static void seq_sub_wrap(td3_t *t)
{
    if (!t->seq.active) return;
    t->seq.half ^= 1;
    if (t->seq.half == 0) seq_step_wrap(t);
    else seq_half_step(t);
}

/* One TIMER13 tick (FUN_08008bc0 ISR body) */
static void seq_t13_tick(td3_t *t)
{
    if (t->seq.active) {
        if (t->seq.clock_pending < 255) t->seq.clock_pending++; /* +0x54 */
    }
    if (t->seq.step == 1) seq_apply_limits(t);
    if (t->seq.sub_cur >= t->seq.sub_limit) {
        t->seq.sub_cur = 0;
        seq_sub_wrap(t);
        seq_blink(t);
    } else {
        t->seq.sub_cur++;
    }
}

static void seq_start(td3_t *t)
{
    if (t->seq.active) return;
    seq_set_tempo(t);
    /* FUN_080066f8: MIDI Start + clock */
    midi_send(t, 0xfa);
    midi_send(t, 0xf8);

    /* play the first note directly (start routine 0x08007ea4) */
    int first = (int)(t->pat[1] & 0x7f);
    if ((t->pat[1] & 0x7f) == 1) {
        t->seq.step = 0;
        t->seq.note_idx = 0;
    } else {
        int pitch = first + (int)t->seq.transpose;
        publish_cv(t, td3_note_to_cv(pitch));
        uint8_t acc = t->pat[0x11] != 0;
        t->accent = acc ? 1 : 0;
        publish_accent(t);
        t->gate = 1;
        publish_gate(t);
        t->seq.slide_state = (t->pat[0x21] != 0) ? 1 : 0;
        seq_note_on(t, pitch, acc ? 0x70 : 0x50);
        t->seq.note_idx = 1;
        t->seq.step = 1;
    }
    t->seq.half = 0;
    t->seq.active = 1;
    t->seq.blink_cur = 0;
    t->seq.sub_cur = 0;
    seq_apply_limits(t);

    /* START/STOP LED + clock owed: main loop sends one F8, then an immediate tick */
    publish_led(t);
    t->seq.clock_pending = 1;
    drain_clock(t);
    seq_t13_tick(t);
    drain_clock(t);
    t->seq.next_tick13 = t->now + seq_period(t);
}

static void seq_stop(td3_t *t)
{
    if (!t->seq.active) return;
    t->seq.active = 0;
    if (t->gate) { t->gate = 0; publish_gate(t); }
    if (t->seq.note_active) seq_note_off(t);
    t->seq.slide_pending = 0;
    t->seq.slide_state = 0;
    t->seq.clock_pending = 0;
    publish_led(t);
}

/* --------------------------------------------------------------- lifecycle */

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
    t->seq.sub_limit = 2;
    t->seq.blink_limit = 3;
    load_pattern(t);
    seq_set_tempo(t);
    t->next_scan = TD3_SCAN_CYCLES;
    t->seq.next_tick13 = 0;
    t->cv = TD3_CV_IDLE;
    if (t->io.cv) t->io.cv(t->io.ctx, t->cv);
    publish_led(t);
}

void td3_set_adc(td3_t *t, uint8_t ch, uint32_t value)
{
    if (ch >= 3) return;
    t->adc[ch] = value;
    if (ch == 0) {
        t->bpm = td3_decode_bpm(value);
        seq_set_tempo(t);
    } else if (ch == 1) {
        t->group = td3_decode_group(value);
        if (t->mode == TD3_MODE_PATTERN_WRITE || t->mode == TD3_MODE_PATTERN_PLAY)
            load_pattern(t);
    } else {
        uint8_t m = td3_decode_mode(value);
        if (m != t->mode) {
            if (t->seq.active) seq_stop(t);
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

/* ---- delayed commands (fire after 75 ms held) ---- */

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
        break;
    case TD3_KEY_START_STOP:
        if (t->mode == TD3_MODE_PATTERN_PLAY || t->mode == TD3_MODE_PATTERN_WRITE) {
            if (!t->seq.active) seq_start(t);
            else seq_stop(t);
        }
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

/* earliest pending delayed-command deadline, or 0 */
static uint64_t next_cmd_deadline(const td3_t *t)
{
    static const uint8_t delayed[] = { TD3_KEY_CLEAR, TD3_KEY_START_STOP,
                                       TD3_KEY_BACK, TD3_KEY_WRITE_NEXT };
    uint64_t best = 0;
    for (unsigned i = 0; i < sizeof delayed / sizeof delayed[0]; i++) {
        uint8_t id = delayed[i];
        if (t->key_down[id] && !t->key_fired[id]) {
            uint64_t d = t->key_t0[id] + TD3_HOLD_CYCLES;
            if (!best || d < best) best = d;
        }
    }
    return best;
}

static void check_delayed(td3_t *t)
{
    static const uint8_t delayed[] = { TD3_KEY_CLEAR, TD3_KEY_START_STOP,
                                       TD3_KEY_BACK, TD3_KEY_WRITE_NEXT };
    for (unsigned i = 0; i < sizeof delayed / sizeof delayed[0]; i++) {
        uint8_t id = delayed[i];
        if (t->key_down[id] && !t->key_fired[id] &&
            t->now >= t->key_t0[id] + TD3_HOLD_CYCLES) {
            t->key_fired[id] = 1;
            ui_command(t, id);
        }
    }
}

void td3_run_cycles(td3_t *t, uint64_t cycles)
{
    uint64_t end = t->now + cycles;
    for (;;) {
        if (t->next_scan && t->next_scan <= t->now) {
            t->next_scan += TD3_SCAN_CYCLES;
            seq_legato_complete(t);
            drain_clock(t);
            continue;
        }
        if (t->seq.next_tick13 && t->seq.next_tick13 <= t->now) {
            t->seq.next_tick13 += seq_period(t);
            seq_t13_tick(t);
            drain_clock(t);
            continue;
        }
        check_delayed(t);
        if (t->now >= end) break;

        uint64_t next = end;
        if (t->next_scan && t->next_scan < next) next = t->next_scan;
        if (t->seq.next_tick13 && t->seq.next_tick13 < next) next = t->seq.next_tick13;
        uint64_t cmd = next_cmd_deadline(t);
        if (cmd && cmd < next) next = cmd;
        t->now = next;
    }
}
