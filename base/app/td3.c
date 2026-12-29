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

static uint32_t pattern_slot_led(uint8_t slot);

/* Number display LEDs used by the settings pages: 1..8 = white keys 4..16,
 * 9 = DOWN (key 17), 0 = UP (key 18). */
static uint32_t digit_led(uint8_t d)
{
    static const uint32_t m[10] = {
        0x100u, 0x400000u, 0x100000u, 0x40000u, 0x20000u,
        0x8000u, 0x2000u, 0x800u, 0x400u, 0x200u
    };
    return m[d % 10u];
}

static uint32_t settings_led(const td3_t *t)
{
    uint32_t w = TD3_LED_POWER0 | TD3_LED_POWER1;
    if (t->settings_ui == TD3_SETTINGS_SYNC) {
        w |= 0x56ac00u; /* selectors 1..8 all lit */
        if (!t->settings_sync_phase) {
            uint8_t src = (uint8_t)(t->settings[11] & 3u);
            uint8_t rate = (uint8_t)(t->settings[10] & 3u);
            w &= ~digit_led((uint8_t)(src + 1u));
            w &= ~digit_led((uint8_t)(rate + 5u));
        }
        return w;
    }
    w |= 0x10000u; /* CH key 10 LED */
    uint8_t value;
    if (t->settings_ui == TD3_SETTINGS_CH_OUT) {
        w |= TD3_LED_ACCENT;
        value = (uint8_t)((t->settings[2] & 0x0fu) + 1u);
    } else {
        w |= TD3_LED_SLIDE;
        value = (uint8_t)((t->settings[1] & 0x1fu) + 1u);
    }
    if (value >= 10u) {
        w |= digit_led(1u);
        w |= digit_led((uint8_t)(value - 10u));
    } else {
        w |= digit_led(value);
    }
    return w;
}

static void seed_blink(td3_t *t)
{
    t->slot_enabled = 1;
    if (!t->edit_blink_next) t->edit_blink_next = t->now + TD3_LED_SEED_CYCLES;
    if (t->seq.active) t->seq.blink_bit = 1;
}

static void publish_led(td3_t *t)
{
    uint32_t w = TD3_LED_POWER0 | TD3_LED_POWER1;
    if (t->settings_ui) {
        w = settings_led(t);
    } else if (t->ui == TD3_UI_PITCH || t->ui == TD3_UI_TIME) {
        w |= (t->ui == TD3_UI_PITCH) ? TD3_LED_PITCH : TD3_LED_TIME;
        /* Held keyboard keys light their note LEDs (white keys C..C': 4,6,8,9,11,13,15,16) */
        static const uint8_t kk[8] = { 4, 6, 8, 9, 11, 13, 15, 16 };
        static const uint32_t kl[8] = {
            0x400000u, 0x100000u, 0x40000u, 0x20000u, 0x8000u, 0x2000u, 0x800u, 0x400u
        };
        for (unsigned i = 0; i < 8; i++) {
            if (t->key_down[kk[i]]) w |= kl[i];
        }
        if (t->ui == TD3_UI_PITCH && t->key_down[TD3_KEY_WRITE_NEXT] && t->note_index < 8) {
            w |= kl[t->note_index];
            if (t->pat[0x11 + t->note_index]) w |= TD3_LED_ACCENT;
            if (t->pat[0x21 + t->note_index]) w |= TD3_LED_SLIDE;
        }
    } else if (t->key_down[TD3_KEY_FUNCTION] && !t->fn_suppress && t->mode == TD3_MODE_PATTERN_WRITE) {
        /* FUNCTION page: all mode/section indicators lit (stock LED word 0x1db) plus
         * the selected pattern's key LED */
        w = TD3_LED_POWER0 | TD3_LED_POWER1 | TD3_LED_NORMAL | TD3_LED_PITCH |
            TD3_LED_ACCENT | TD3_LED_TIME | 0x100u;
        if (t->pattern_slot != 0 && !t->key_down[12] && !t->key_down[14]) w = 0x5bu;
        seed_blink(t);
        if (t->slot_enabled && t->edit_blink_phase)
            w |= pattern_slot_led(t->pattern_slot);
    } else if (t->key_down[TD3_KEY_FUNCTION] && !t->fn_suppress &&
               t->mode == TD3_MODE_TRACK_WRITE) {
        static const uint8_t kk[8] = { 4, 6, 8, 9, 11, 13, 15, 16 };
        static const uint32_t kl[8] = {
            0x400000u, 0x100000u, 0x40000u, 0x20000u, 0x8000u, 0x2000u, 0x800u, 0x400u
        };
        int held = 0;
        w |= TD3_LED_NORMAL;
        for (unsigned i = 0; i < 8; i++) if (t->key_down[kk[i]]) { w |= kl[i]; held = 1; }
        if (!held) w |= kl[(t->track_pos < 8u) ? t->track_pos : 0u];
    } else if (t->mode == TD3_MODE_TRACK_WRITE && t->transpose_mod) {
        static const uint8_t kk[8] = { 4, 6, 8, 9, 11, 13, 15, 16 };
        static const uint32_t kl[8] = {
            0x400000u, 0x100000u, 0x40000u, 0x20000u, 0x8000u, 0x2000u, 0x800u, 0x400u
        };
        int held = 0;
        w |= TD3_LED_PITCH;
        w |= (t->section == TD3_SECTION_A) ? TD3_LED_ACCENT : TD3_LED_SLIDE;
        if (t->seq.active) w |= TD3_LED_START;
        for (unsigned i = 0; i < 8; i++) if (t->key_down[kk[i]]) { w |= kl[i]; held = 1; }
        if (!held && t->seq.active && t->seq.blink_bit) {
            uint8_t tp = (t->track_pos < 8u) ? t->track_pos : 0u;
            w |= kl[tp];
        }
    } else {
        static const uint8_t kk[8] = { 4, 6, 8, 9, 11, 13, 15, 16 };
        static const uint32_t kl[8] = {
            0x400000u, 0x100000u, 0x40000u, 0x20000u, 0x8000u, 0x2000u, 0x800u, 0x400u
        };
        w |= TD3_LED_NORMAL;
        w |= (t->section == TD3_SECTION_A) ? TD3_LED_ACCENT : TD3_LED_SLIDE;
        if (t->seq.active) {
            if (t->seq.blink_bit) w |= pattern_slot_led(t->pattern_slot);
        } else if (t->slot_enabled && t->edit_blink_phase) {
            w |= pattern_slot_led(t->pattern_slot);
        }
        if (t->seq.active && t->mode == TD3_MODE_TRACK_WRITE) {
            for (unsigned i = 0; i < 8; i++)
                if (t->key_down[kk[i]]) w |= kl[i];
        }
        if (t->seq.active) w |= TD3_LED_START;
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
static void publish_slide(td3_t *t)
{
    if (t->io.slide) t->io.slide(t->io.ctx, t->slide);
}

static const union { uint32_t u; float f; } TD3_GLIDE_A = { 0x3f7ee50fu };

/* FUN_0800767c: set pitch CV. Without slide_state: immediate CV and PA3 low.
 * With slide_state set (slide-time setting 0): start a TIMER14 glide towards the target. */
static void cv_set_note(td3_t *t, int pitch)
{
    uint16_t target = td3_note_to_cv(pitch);
    if (!t->seq.slide_state) {
        t->seq.glide_active = 0;
        if (t->slide) { t->slide = 0; publish_slide(t); }
        publish_cv(t, target);
        return;
    }
    float cur = (float)t->cv;
    float tgt = (float)target;
    t->seq.g_cur = cur;
    t->seq.g_tgt = tgt;
    if (cur == tgt) { t->seq.glide_active = 0; return; }
    t->seq.glide_dir = (tgt > cur) ? 1 : 0;
    t->seq.glide_active = 1;
}

/* TIMER14 ISR (FUN_08008c2c): cur = a*cur + (1-a)*target; snap when crossed */
static void seq_t14_tick(td3_t *t)
{
    if (!t->seq.glide_active) return;
    float a = TD3_GLIDE_A.f;
    float cur = t->seq.g_cur, tgt = t->seq.g_tgt;
    float p1 = a * cur;
    float b = 1.0f - a;
    float p2 = b * tgt;
    float nv = p1 + p2;
    if (t->seq.glide_dir == 0) {
        if (!(nv > tgt)) { nv = tgt; t->seq.glide_active = 0; }
    } else {
        if (!(tgt > nv)) { nv = tgt; t->seq.glide_active = 0; }
    }
    t->seq.g_cur = nv;
    publish_cv(t, (uint16_t)(uint32_t)nv);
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

/* White-key pattern selector: key id -> slot (C=0, D=1, E=2, F=3, G=4, A=5, B=6, C'=7) */
static uint8_t key_to_slot(uint8_t id)
{
    switch (id) {
    case 4: return 0;
    case 6: return 1;
    case 8: return 2;
    case 9: return 3;
    case 11: return 4;
    case 13: return 5;
    case 15: return 6;
    case 16: return 7;
    default: return 0xff;
    }
}

/* LED bit of the selected pattern's white key (flashes with the beat) */
static uint32_t pattern_slot_led(uint8_t slot)
{
    static const uint32_t m[8] = {
        0x400000u, 0x100000u, 0x40000u, 0x20000u, 0x8000u, 0x2000u, 0x800u, 0x400u
    };
    return m[slot & 7u];
}

/* EEPROM pattern block: group bank + section B (+8) + slot 0..7 */
static uint32_t pattern_block(const td3_t *t)
{
    return (uint32_t)group_pattern_block(t->adc[1]) +
           (t->section == TD3_SECTION_B ? 8u : 0u) + (uint32_t)(t->pattern_slot & 7u);
}

/* TRACK/PATTERN GROUP knob: 7 bands -> track index 6..0 (TRACK 1 = adc 0xE00 -> 0) */
static uint8_t track_index(const td3_t *t)
{
    return (uint8_t)(6u - td3_decode_group(t->adc[1]));
}

static uint32_t track_eeprom_base(const td3_t *t)
{
    return TD3_EEPROM_TRACK_BASE + (uint32_t)track_index(t) * 0x100u;
}

/* FUN_08006f10: sanitize a loaded pattern buffer */
static void sanitize_pattern(uint8_t *p)
{
    if (p[0x31] > 1) p[0x31] = 0;
    if (p[0x32] > 0x10 || p[0x32] == 0) p[0x32] = 0x10;
    for (int i = 0; i < 16; i++) {
        int note = p[1 + i] & 0x7f;
        if ((unsigned)((note - 0x0c) & 0xff) > 0x24u) p[1 + i] = 0x18;
        if (p[0x11 + i] > 1) p[0x11 + i] = 0;
        if (p[0x21 + i] > 1) p[0x21 + i] = 0;
    }
}

static void ee_read_bytes(td3_t *t, uint32_t off, uint8_t *dst, uint32_t n)
{
    if (t->ee_read) { t->ee_read(t->ee_ctx, off, dst, n); return; }
    if (t->eeprom && off < t->eeprom_len) {
        uint32_t avail = (uint32_t)(t->eeprom_len - off);
        if (n > avail) n = avail;
        memcpy(dst, t->eeprom + off, n);
    }
}
static void ee_write_bytes(td3_t *t, uint32_t addr, const uint8_t *src, uint32_t n);

static void load_pattern_block(td3_t *t, uint32_t block)
{
    if ((uint16_t)block == t->pat_addr) return; /* FUN_08003920 only reloads on address change */
    memset(t->pat, 0, sizeof t->pat);
    uint32_t off = block * 0x40u;
    if (t->ee_read || (t->eeprom && t->eeprom_len >= off + TD3_PATTERN_BYTES))
        ee_read_bytes(t, off, t->pat, TD3_PATTERN_BYTES);
    sanitize_pattern(t->pat);
    t->pat_addr = (uint16_t)block;
}

static void load_pattern(td3_t *t)
{
    load_pattern_block(t, pattern_block(t));
}

/* FUN_080039bc: load track buffer from EEPROM (clamp len, clear invalid entries) */
static void load_track(td3_t *t)
{
    memset(t->track, 0xff, sizeof t->track);
    uint32_t base = track_eeprom_base(t);
    if (t->ee_read || (t->eeprom && t->eeprom_len > base)) {
        uint32_t n = (t->ee_read ? 0x10000u : (uint32_t)(t->eeprom_len - base));
        if (n > TD3_TRACK_BYTES) n = TD3_TRACK_BYTES;
        ee_read_bytes(t, base, t->track, n);
    }
    if (t->track[0xfa] > 0xfa) t->track[0xfa] = 0xfa;
    for (uint32_t i = 0; i < t->track[0xfa]; i++)
        if ((t->track[i] & 0xf0u) > 0xc0u) t->track[i] = 0;
}

/* FUN_08007c28: sync pattern slot/section (low nibble: 0..7 = A, 8..15 = B) */
static void sync_slot_section(td3_t *t, uint8_t low)
{
    uint8_t sec = (low >= 8u) ? TD3_SECTION_B : TD3_SECTION_A;
    uint8_t slot = (uint8_t)(low & 7u);
    t->section = sec;
    t->pattern_slot = slot;
    t->pend_cur = t->pend_start = t->pend_end = slot;
    t->pend_section = sec;
    t->pattern_start = t->pattern_end = slot;
}

/* FUN_080034ac: transpose + slot/section from the track entry at track_pos */
static void track_apply_byte(td3_t *t)
{
    uint8_t b = t->track[t->track_pos < 0xfa ? t->track_pos : 0];
    uint8_t tr = (uint8_t)(b >> 4);
    t->transpose_global = (tr > 0xcu) ? 0 : tr;
    sync_slot_section(t, (uint8_t)(b & 0xf));
}

/* FUN_08003920: block address for the current mode/selection state */
static uint32_t current_pattern_block(const td3_t *t)
{
    uint32_t base = group_pattern_block(t->adc[1]);
    if (t->mode < TD3_MODE_PATTERN_PLAY && !t->track_pending) {
        uint8_t b = t->track[t->track_pos < 0xfa ? t->track_pos : 0];
        return base + (uint32_t)(b & 0xf);
    }
    if (t->mode == TD3_MODE_TRACK_WRITE && t->track_pending) {
        return base + (t->pend_section == TD3_SECTION_B ? 8u : 0u) +
               (uint32_t)(t->pend_cur & 7u);
    }
    return base + (t->section == TD3_SECTION_B ? 8u : 0u) + (uint32_t)(t->pattern_slot & 7u);
}

static void reload_pattern_current(td3_t *t)
{
    load_pattern_block(t, current_pattern_block(t));
}

static void ee_write_bytes(td3_t *t, uint32_t addr, const uint8_t *src, uint32_t n)
{
    if (t->ee_write) { t->ee_write(t->ee_ctx, addr, src, n); return; }
    if (!t->eeprom) return;
    for (uint32_t i = 0; i < n; i++)
        if (addr + i < t->eeprom_len) t->eeprom[addr + i] = src[i];
}

/* ---- settings block 0x3080..0x308B (FUN_0800acfc load / FUN_08003b06 writes) ---- */
static void settings_load(td3_t *t)
{
    static const uint8_t def[TD3_SETTINGS_BYTES] = {
        0xa5, 0x00, 0x00, 0x0c, 0x02, 0x02, 0xff, 0x00, 0x01, 0x60, 0x02, 0x00
    };
    uint8_t magic = 0;
    if (t->ee_read || (t->eeprom && t->eeprom_len >= TD3_SETTINGS_ADDR + TD3_SETTINGS_BYTES))
        ee_read_bytes(t, TD3_SETTINGS_ADDR, &magic, 1);
    if (magic == 0xa5)
        ee_read_bytes(t, TD3_SETTINGS_ADDR, t->settings, TD3_SETTINGS_BYTES);
    else
        memcpy(t->settings, def, TD3_SETTINGS_BYTES);
    uint8_t *s = t->settings;
    if (s[0] != 0xa5) { memcpy(s, def, TD3_SETTINGS_BYTES); return; }
    if (s[1] >= 0x11) s[1] = 0;
    if (s[2] >= 0x10) s[2] = 0;
    if (s[3] > 0x18) s[3] = 0x0c;
    if (s[4] >= 0x0d) s[4] = 0x02;
    if (s[5] >= 0x03) s[5] = 0x02;
    if (s[7] >= 0x03) s[7] = 0;
    if (s[9] > 0x7f) s[9] = 0x60;
    if (s[10] >= 4) s[10] = 2;
    if (s[11] >= 4) s[11] = 0;
}

static void settings_write(td3_t *t, uint8_t off, uint8_t val)
{
    if (t->settings[off] == val) return;
    t->settings[off] = val;
    if (t->ee_write || (t->eeprom && t->eeprom_len >= TD3_SETTINGS_ADDR + TD3_SETTINGS_BYTES))
        ee_write_bytes(t, TD3_SETTINGS_ADDR + off, &val, 1);
}

static void settings_close(td3_t *t)
{
    if (!t->settings_ui) return;
    t->settings_ui = TD3_SETTINGS_NONE;
    t->settings_pending1 = 0;
    t->slot_enabled = 1;
    t->edit_blink_phase = 1;
    t->edit_blink_next = 0;
    publish_led(t);
}

static void settings_open_channel(td3_t *t)
{
    if (t->settings_ui == TD3_SETTINGS_CH_OUT || t->settings_ui == TD3_SETTINGS_CH_IN) {
        settings_close(t);
        return;
    }
    t->settings_ui = TD3_SETTINGS_CH_OUT;
    t->settings_pending1 = 0;
    t->settings_until = t->now + TD3_SETTINGS_CLOSE_CYCLES;
    publish_led(t);
}

static void settings_open_sync(td3_t *t)
{
    t->settings_ui = TD3_SETTINGS_SYNC;
    t->settings_pending1 = 0;
    t->settings_sync_phase = 1;
    t->settings_sync_next = t->now + TD3_SYNC_FLASH_FIRST_CYCLES;
    t->settings_until = t->now + TD3_SETTINGS_CLOSE_CYCLES;
    publish_led(t);
}

static void settings_channel_digit(td3_t *t, uint8_t digit)
{
    int in = (t->settings_ui == TD3_SETTINGS_CH_IN);
    uint8_t off = in ? 1u : 2u;
    uint8_t max_ch = in ? 17u : 16u;
    uint8_t val;
    if (digit == 0) {
        if (!t->settings_pending1) return;
        val = 9; /* 1 then 0 = channel 10 */
        t->settings_pending1 = 0;
    } else if (digit == 1) {
        if (t->settings_pending1) {
            val = 10; /* 1 then 1 = channel 11 */
            t->settings_pending1 = 0;
        } else {
            t->settings_pending1 = 1;
            val = 0; /* channel 1 shown/stored while waiting for a second digit */
        }
    } else {
        if (t->settings_pending1 && (uint8_t)(10u + digit) <= max_ch)
            val = (uint8_t)(10u + digit - 1u);
        else
            val = (uint8_t)(digit - 1u);
        t->settings_pending1 = 0;
    }
    settings_write(t, off, val);
    t->settings_until = t->now + TD3_SETTINGS_DIGIT_CYCLES;
    publish_led(t);
}

/* Returns 1 when the key was consumed by the settings page, 0 after closing it
 * (the caller then lets the key do its usual job, matching stock M64). */
static int settings_is_digit_key(uint8_t id)
{
    return key_to_slot(id) != 0xff || id == TD3_KEY_DOWN || id == TD3_KEY_UP;
}

static int settings_handle_key(td3_t *t, uint8_t id)
{
    if (!t->settings_ui) return 0;
    if (t->settings_ui == TD3_SETTINGS_SYNC) {
        uint8_t slot = key_to_slot(id);
        if (slot != 0xff) {
            uint8_t selector = (uint8_t)(slot + 1u);
            if (selector <= 4u) settings_write(t, 11, (uint8_t)(selector - 1u));
            else settings_write(t, 10, (uint8_t)(selector - 5u));
            t->settings_until = t->now + TD3_SETTINGS_CLOSE_CYCLES;
            publish_led(t);
            return 1;
        }
        settings_close(t);
        return 0;
    }
    uint8_t slot = key_to_slot(id);
    if (slot != 0xff) {
        settings_channel_digit(t, (uint8_t)(slot + 1u));
        return 1;
    }
    if (id == TD3_KEY_DOWN) { settings_channel_digit(t, 9); return 1; }
    if (id == TD3_KEY_UP) { settings_channel_digit(t, 0); return 1; }
    if (id == TD3_KEY_ACCENT) {
        t->settings_pending1 = 0;
        if (t->settings_ui == TD3_SETTINGS_CH_IN) {
            t->settings_ui = TD3_SETTINGS_CH_OUT;
            t->settings_until = t->now + TD3_SETTINGS_CLOSE_CYCLES;
            publish_led(t);
        }
        return 1;
    }
    if (id == TD3_KEY_SLIDE) {
        t->settings_pending1 = 0;
        if (t->settings_ui == TD3_SETTINGS_CH_OUT) {
            t->settings_ui = TD3_SETTINGS_CH_IN;
            t->settings_until = t->now + TD3_SETTINGS_CLOSE_CYCLES;
            publish_led(t);
        }
        return 1;
    }
    if (id == 10u && t->key_down[TD3_KEY_FUNCTION]) {
        return 1; /* combo closes later on the next delayed command */
    }
    if (id == TD3_KEY_FUNCTION) return 1; /* FUNCTION held for the CH close combo */
    settings_close(t);
    return 0;
}

/* FUN_08003a84 / FUN_08006f60: write the 56-byte working pattern at the current block */
static void save_pattern(td3_t *t)
{
    uint32_t off = pattern_block(t) * 0x40u;
    if (t->ee_write || (t->eeprom && t->eeprom_len >= off + TD3_PATTERN_BYTES))
        ee_write_bytes(t, off, t->pat, TD3_PATTERN_BYTES);
    t->pattern_dirty = 0;
}

/* FUN_08002fbc clear buffer: flag=1, pitches all 0x18, steps 16, rest 0xffff, mask 0 */
static void clear_pattern_buffer(td3_t *t)
{
    memset(t->pat, 0, sizeof t->pat);
    t->pat[0] = 1;
    memset(t->pat + 1, 0x18, 16);
    t->pat[0x32] = 0x10;
    t->pat[0x36] = 0xff;
    t->pat[0x37] = 0xff;
    t->pattern_dirty = 0;
}

static void select_pattern(td3_t *t, uint8_t slot)
{
    t->pattern_slot = (uint8_t)(slot & 7u);
    t->pattern_start = t->pattern_end = t->pattern_slot;
    t->transpose_global = 0;
    load_pattern(t);
    publish_led(t);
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
    if (t->blink_toggle_at) return; /* internal playback uses timed blink schedule */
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
    midi_send(t, (uint8_t)(0x90u | (t->settings[2] & 0x0fu)));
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
    midi_send(t, (uint8_t)(0x90u | (t->settings[2] & 0x0fu)));
    midi_send(t, note);
    midi_send(t, vel);
}

/* FUN_08007d90: note off */
static void seq_note_off(td3_t *t)
{
    midi_send(t, (uint8_t)(0x80u | (t->settings[2] & 0x0fu)));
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

/* FUN_080080cc: end of pattern (last step) — pattern range advance / track chaining */
static void seq_pattern_end(td3_t *t)
{
    if (t->mode == TD3_MODE_TRACK_PLAY) {
        if (!t->track_jump) {
            if (t->track_pos == t->track[0xfa]) {
                t->track_pos = 0;
                load_track(t); /* FUN_080039bc: reload track from EEPROM on wrap */
            } else if (t->track_pos < 0xf9) {
                t->track_pos++;
            } else {
                t->track_pos = 0;
            }
        } else {
            t->track_pos = t->track[0xfb];
            t->track_jump = 0;
        }
        uint8_t b = t->track[t->track_pos];
        uint8_t old_sec = t->section;
        t->seq.transpose = (uint8_t)(b >> 4);
        sync_slot_section(t, (uint8_t)(b & 0xf));
        t->seq.step = 0;
        t->seq.note_idx = 0;
        reload_pattern_current(t);
        if (t->section != old_sec) publish_led(t);
        return;
    }
    if (t->mode >= TD3_MODE_PATTERN_PLAY && t->pend_active) {
        t->pattern_start = t->pend_start;
        t->pattern_end = t->pend_end;
        t->section = t->pend_section;
        t->pattern_slot = t->pend_cur;
        t->pend_active = 0;
        t->seq.transpose = t->transpose_global;
        t->seq.step = 0;
        t->seq.note_idx = 0;
        load_pattern(t);
        publish_led(t);
        return;
    }
    if (t->mode == TD3_MODE_TRACK_WRITE) {
        if (!t->track_pending) {
            uint8_t b = t->track[t->track_pos];
            t->seq.transpose = (uint8_t)(b >> 4);
            sync_slot_section(t, (uint8_t)(b & 0xf));
        } else {
            t->seq.transpose = t->transpose_global;
        }
        t->seq.step = 0;
        t->seq.note_idx = 0;
        reload_pattern_current(t);
        return;
    }
    /* PATTERN PLAY / PATTERN WRITE: advance selected pattern range (0x20000BE4) */
    t->seq.transpose = t->transpose_global;
    if (t->pattern_slot < t->pattern_end) t->pattern_slot++;
    else t->pattern_slot = t->pattern_start;
    t->seq.step = 0;
    t->seq.note_idx = 0;
    load_pattern(t);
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
            cv_set_note(t, pitch);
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
        seq_pattern_end(t);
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
    if (t->seq.step == 0 && t->mode >= TD3_MODE_PATTERN_PLAY) {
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

/* ---- running tap-write (CLEAR in running PATTERN WRITE; FUN_08002FBC / FUN_08009180) ---- */

static void seq_tap_start(td3_t *t)
{
    t->seq.tap_u = (uint32_t)t->seq.step * 2u;
    t->seq.tap_mode = 1;
    t->seq.tap_state = 0;
    t->seq.tap_stride = t->pat[0x31] ? 6u : 4u;
    t->pat[0x34] = 0; t->pat[0x35] = 0;       /* note-start mask = 0 */
    t->pat[0x36] = 0xff; t->pat[0x37] = 0xff; /* all steps rest */
    t->seq.note_idx = 0xff;                   /* first tap uses pitch[0] */
    t->edit_armed = 0;
    t->seq.glide_active = 0;
    if (t->gate) { t->gate = 0; publish_gate(t); }
    if (t->accent) { t->accent = 0; publish_accent(t); } /* stock BOP PB3 high */
    publish_led(t);
}

static void seq_tap_press(td3_t *t)
{
    if (!t->seq.tap_mode) return;
    t->edit_armed = 1;
    if (t->seq.tap_state == 0) {
        if (t->seq.step == 0 && t->seq.tap_u != 0) t->seq.tap_state = 1;
        else t->seq.tap_state = 2;
    }
    uint16_t bit = (uint16_t)(1u << (t->seq.step & 15u));
    if (!(pattern_mask(t) & bit)) {
        uint16_t mask = (uint16_t)(pattern_mask(t) | bit);
        uint16_t rest = (uint16_t)(pattern_rest(t) & ~bit);
        t->pat[0x34] = (uint8_t)mask; t->pat[0x35] = (uint8_t)(mask >> 8);
        t->pat[0x36] = (uint8_t)rest; t->pat[0x37] = (uint8_t)(rest >> 8);
        uint8_t cur;
        if (t->seq.note_idx < 0x10u) { cur = (uint8_t)(t->seq.note_idx + 1u); t->seq.note_idx = cur; }
        else { cur = 0; t->seq.note_idx = 0; }
        uint8_t pn = (uint8_t)(t->pat[1 + (cur & 15u)] & 0x7fu);
        t->seq.tap_note = pn;
        publish_cv(t, td3_note_to_cv((int)pn));
    }
    if (!t->gate) { t->gate = 1; publish_gate(t); }
}

static void seq_tap_finish(td3_t *t)
{
    if (t->gate) { t->gate = 0; publish_gate(t); }
    t->seq.tap_mode = 0;
    t->seq.tap_state = 0;
    t->seq.tap_u = 0;
    t->edit_armed = 0;
    t->seq.active = 1;
    t->seq.half = 1;
    t->seq.step = 0;
    t->seq.note_idx = 0;
    t->seq.transpose = t->transpose_global;
    t->seq.glide_active = 0;
    t->pattern_dirty = 1;
    save_pattern(t); /* FUN_080039FC: flush working pattern to EEPROM */
    publish_led(t);
}

/* FUN_08009180: one tap-write metronome subdivision tick */
static void seq_tap_tick(td3_t *t)
{
    uint8_t steps = t->pat[0x32] ? (uint8_t)(t->pat[0x32] & 0x3fu) : 16u;
    uint32_t u = t->seq.tap_u;
    if (u < (uint32_t)steps * 2u - 1u) {
        u++;
        t->seq.tap_u = u;
    } else {
        t->seq.tap_u = 0;
        u = 0;
        if (t->seq.tap_state == 2) { seq_tap_finish(t); return; }
        if (t->seq.tap_state == 1) t->seq.tap_state = 2;
    }
    int armed = t->edit_armed;
    int gate_on = 0;
    if ((u % t->seq.tap_stride) == 0) {
        /* Metronome: lower note on the first beat, high note otherwise. */
        publish_cv(t, td3_note_to_cv(u == 0 ? 0x30 : 0x3c));
        gate_on = 1;
    } else if (armed) {
        publish_cv(t, td3_note_to_cv((int)t->seq.tap_note));
        gate_on = 1;
    }
    if (gate_on) {
        if (!t->gate) { t->gate = 1; publish_gate(t); }
    } else if (t->gate) {
        t->gate = 0;
        publish_gate(t);
    }
    uint8_t s = (uint8_t)((u + 1u) >> 1);
    if (steps <= s) s = 0;
    t->seq.step = s;
    if (armed) {
        uint16_t bit = (uint16_t)(1u << (s & 15u));
        uint16_t rest = (uint16_t)(pattern_rest(t) & ~bit);
        t->pat[0x36] = (uint8_t)rest; t->pat[0x37] = (uint8_t)(rest >> 8);
    }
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
        if (t->seq.tap_mode) seq_tap_tick(t);
        else seq_sub_wrap(t);
        seq_blink(t);
    } else {
        t->seq.sub_cur++;
    }
}

static void seq_start_common(td3_t *t, int external)
{
    if (t->seq.active) return;
    seq_set_tempo(t);
    if (!external) {
        /* FUN_080066f8: MIDI Start + clock */
        midi_send(t, 0xfa);
        midi_send(t, 0xf8);
    }
    /* FUN_08005f58: start routine copies the global transpose (0x200003CC) to the player */
    t->seq.transpose = t->transpose_global;

    /* play the first note directly (start routine 0x08007ea4); rest/tie at step 0 -> silent */
    if (pattern_step_kind(t, 0) != 2) {
        t->seq.step = 0;
        t->seq.note_idx = 0;
    } else {
        int pitch = (int)(t->pat[1] & 0x7f) + (int)t->seq.transpose;
        cv_set_note(t, pitch);              /* uses slide_state from before this note */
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
    t->slot_enabled = 1;
    t->seq.blink_cur = 0;
    t->seq.blink_bit = 1;
    t->blink_toggle_at = external ? 0 :
        (t->now + (uint64_t)((t->mode < TD3_MODE_PATTERN_PLAY) ? 520u : 570u) * 84000u);
    t->led_seed_until = 0;
    t->seq.sub_cur = 0;
    seq_apply_limits(t);

    /* START/STOP LED + clock owed: main loop sends one F8, then an immediate tick */
    publish_led(t);
    if (!external) {
        t->seq.clock_pending = 1;
        drain_clock(t);
        seq_t13_tick(t);
        drain_clock(t);
        t->seq.next_tick13 = t->now + seq_period(t);
    } else {
        t->seq.clock_pending = 0;
        t->seq.next_tick13 = 0;
    }
}

static void seq_start(td3_t *t)
{
    seq_start_common(t, 0);
}

static void seq_start_external(td3_t *t)
{
    seq_start_common(t, 1);
}

static void seq_stop(td3_t *t)
{
    if (!t->seq.active) return;
    t->seq.active = 0;
    if (t->gate) { t->gate = 0; publish_gate(t); }
    if (t->seq.note_active) seq_note_off(t);
    /* STOP sends All Notes Off CC 123 and MIDI Stop (FUN_080081ac) */
    midi_send(t, 0xb0); midi_send(t, 0x7b); midi_send(t, 0x00);
    midi_send(t, 0xfc);
    t->seq.slide_pending = 0;
    t->seq.slide_state = 0;
    t->seq.glide_active = 0;
    t->seq.clock_pending = 0;
    t->seq.f8_due = 0;
    t->blink_toggle_at = 0;
    t->edit_blink_next = 0; /* STOP leaves slot LED in its current phase */
    publish_led(t);
}

/* ------------------------------------------------------- DIN MIDI IN / sync */
static void enter_note(td3_t *t, int note);
static void midi_pitch_edit(td3_t *t, int pitch, uint8_t vel);
static void midi_pitch_bend(td3_t *t, uint16_t v);
static void midi_send_echo(td3_t *t, const uint8_t *b, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) midi_send(t, b[i]);
}

/* One external MIDI clock tick = TIMER13 ISR body without clock output/owes */
static void seq_t13_tick_ext(td3_t *t)
{
    if (t->seq.step == 1) seq_apply_limits(t);
    if (t->seq.sub_cur >= t->seq.sub_limit) {
        t->seq.sub_cur = 0;
        seq_sub_wrap(t);
        seq_blink(t);
    } else {
        t->seq.sub_cur++;
    }
}

/* START/STOP key while clock source is external (MIDI/USB/TRIG): arm or stop
 * without emitting transport; LED lights but no pattern plays until clocks. */
static void ext_key_start(td3_t *t)
{
    if (t->seq.active) {
        t->seq.active = 0;
        t->ext_state = 0;
        t->ext_key_armed = 0;
        if (t->seq.note_active) seq_note_off(t);
        if (t->gate) { t->gate = 0; publish_gate(t); }
        if (t->accent) { t->accent = 0; publish_accent(t); }
        t->seq.slide_pending = 0;
        t->seq.slide_state = 0;
        t->seq.glide_active = 0;
        t->seq.clock_pending = 0;
        t->seq.f8_due = 0;
        t->seq.next_tick13 = 0;
        publish_led(t);
        return;
    }
    t->seq.active = 1;
    t->slot_enabled = 1;
    t->seq.blink_bit = 1;
    t->led_seed_until = 0;
    t->ext_state = 0;
    t->ext_key_armed = 1;
    t->seq.step = 0;
    t->seq.note_idx = 0;
    t->seq.half = 0;
    t->seq.sub_cur = 0;
    t->seq.blink_cur = 0;
    t->seq.transpose = t->transpose_global;
    seq_apply_limits(t);
    t->seq.next_tick13 = 0;
    t->seq.clock_pending = 0;
    t->seq.f8_due = 0;
    publish_led(t);
}

static void midi_ext_fa(td3_t *t)
{
    if (t->settings[11] != 1u) return;
    if (t->seq.active) return;
    t->ext_state = 1;
    t->ext_key_armed = 0;
    t->seq.step = 0;
    t->seq.note_idx = 0;
    t->seq.half = 0;
    t->seq.sub_cur = 0;
    t->seq.blink_cur = 0;
    t->seq.transpose = t->transpose_global;
}

static void midi_ext_fb(td3_t *t)
{
    if (t->settings[11] != 1u) return;
    if (t->seq.active) return;
    t->ext_state = 2;
    t->ext_key_armed = 0;
    t->seq.active = 1;
    t->seq.blink_bit = 0;
    t->seq.blink_cur = 0;
    t->seq.next_tick13 = 0;
    publish_led(t);
}

static void midi_ext_fc(td3_t *t)
{
    if (t->settings[11] != 1u) return;
    if (!t->seq.active) { t->ext_state = 0; t->ext_key_armed = 0; return; }
    t->seq.active = 0;
    t->ext_state = 0;
    t->ext_key_armed = 0;
    if (t->seq.note_active) seq_note_off(t);
    if (t->gate) { t->gate = 0; publish_gate(t); }
    if (t->accent) { t->accent = 0; publish_accent(t); }
    t->seq.slide_pending = 0;
    t->seq.clock_pending = 0;
    t->seq.f8_due = 0;
    t->seq.next_tick13 = 0;
    publish_led(t);
}

static void midi_ext_f8(td3_t *t)
{
    if (t->settings[11] != 1u) return;
    if (t->ext_state == 1) {
        t->ext_state = 2;
        t->ext_key_armed = 0;
        seq_start_external(t);
        return;
    }
    if (t->seq.active && t->ext_key_armed) {
        /* key-start pre-roll: first F8 performs the half-step trigger */
        t->ext_key_armed = 0;
        t->seq.sub_cur = 0;
        seq_sub_wrap(t);
        seq_blink(t);
        t->seq.sub_cur = 0;
        return;
    }
    if (t->seq.active) seq_t13_tick_ext(t);
}

static void midi_live_gate_on(td3_t *t, uint8_t accent)
{
    if (t->midi_gate_free > t->now) {
        t->midi_gate_pending = 1;
        t->midi_pending_accent = accent;
        t->midi_gate_due = t->midi_gate_free;
        return;
    }
    t->midi_gate_pending = 0;
    t->accent = accent;
    publish_accent(t);
    t->gate = 1;
    publish_gate(t);
}

static void midi_live_note_on(td3_t *t, uint8_t midi_note, uint8_t vel)
{
    int pitch = (int)midi_note - 0x0c;
    t->midi_live_note = midi_note;
    t->midi_live_active = 1;
    t->midi_pb_base = td3_note_to_cv(pitch);
    t->midi_pb_up = 0x1feu;
    t->midi_pb_down = 0x1feu;
    midi_pitch_bend(t, t->midi_pb); /* live CV via stock 0x706c/0x70ac path */
    midi_live_gate_on(t, (uint8_t)(vel > 0x60u ? 1u : 0u));
    if (t->ui == TD3_UI_PITCH) {
        /* PITCH MODE MIDI notes edit pattern: >=0x30 stored as 0xb0, vel>0x60 accent. */
        midi_pitch_edit(t, pitch, vel);
    }
}

static void midi_live_note_off(td3_t *t, uint8_t midi_note)
{
    if (!t->midi_live_active) return;
    if (midi_note != t->midi_live_note) return;
    t->midi_live_active = 0;
    t->midi_gate_pending = 0;
    if (t->gate) { t->gate = 0; publish_gate(t); }
    if (t->accent) { t->accent = 0; publish_accent(t); }
    t->midi_gate_free = t->now + TD3_MIDI_NOTE_GAP_CYCLES + 1u;
}

/* FUN_080070ac: pitch bend -> pitch CV around the latched note base CV. */
static void midi_pitch_bend(td3_t *t, uint16_t v)
{
    t->midi_pb = v;
    const uint16_t cv_min = td3_note_to_cv(TD3_NOTE_MIN);
    const uint16_t cv_max = td3_note_to_cv(TD3_CV_NOTE_MAX);
    if (v > 0x2080u) {
        uint32_t off = t->midi_pb_up;
        if (v < 0x3fe1u) off = (uint32_t)(v - 0x2080u) * off / 0x1f60u;
        uint32_t cv = (uint32_t)t->midi_pb_base + off;
        if (cv > cv_max) cv = cv_max;
        t->midi_pb_off = 0x10000u + off;
        publish_cv(t, (uint16_t)cv);
    } else if (v >= 0x1f80u) {
        t->midi_pb_off = 0;
        publish_cv(t, t->midi_pb_base);
    } else {
        uint32_t off = t->midi_pb_down;
        if (v >= 0x20u) off = off * (0x1f80u - v) / 0x1f60u;
        t->midi_pb_off = off;
        uint32_t cv = (t->midi_pb_base > off) ? (uint32_t)t->midi_pb_base - off : 0u;
        if (cv < cv_min) cv = cv_min;
        publish_cv(t, (uint16_t)cv);
    }
}

static void midi_handle_channel(td3_t *t, const uint8_t *m, uint32_t len)
{
    (void)len;
    uint8_t status = m[0], hi = status & 0xf0u, ch = status & 0x0fu;
    if (t->settings[1] < 16u && ch != (t->settings[1] & 0x0fu)) return;
    if (hi == 0x90u) {
        if (m[2] == 0) midi_live_note_off(t, m[1]);
        else midi_live_note_on(t, m[1], m[2]);
    } else if (hi == 0x80u) {
        midi_live_note_off(t, m[1]);
    } else if (hi == 0xe0u) {
        midi_pitch_bend(t, (uint16_t)(m[1] | ((uint16_t)m[2] << 7)));
    } else if (hi == 0xb0u) {
        if (m[1] == 0x7bu || m[1] == 0x78u) {
            t->midi_gate_pending = 0;
            if (t->gate) { t->gate = 0; publish_gate(t); }
            if (t->accent) { t->accent = 0; publish_accent(t); }
            t->midi_live_active = 0;
            t->midi_gate_free = t->now + TD3_MIDI_NOTE_GAP_CYCLES + 1u;
        }
    }
}

static void midi_handle_sysex(td3_t *t)
{
    static const uint8_t hdr[7] = { 0xf0, 0x00, 0x20, 0x32, 0x00, 0x01, 0x0a };
    if (t->midi_sysex_len < 8) return;
    for (int i = 0; i < 7; i++) if (t->midi_sysex[i] != hdr[i]) return;
    uint8_t cmd = t->midi_sysex[7];
    /* DIN drops SysEx while the sequencer runs or in TIME MODE / calibration. */
    if (t->seq.active || t->ui == TD3_UI_TIME) return;
    switch (cmd) {
    case 0x1b: /* clock source 0..3 */
        if (t->midi_sysex_len >= 9 && t->midi_sysex[8] < 4u) {
            settings_write(t, 11, t->midi_sysex[8]);
        }
        break;
    case 0x1a: /* clock rate 0..3 */
        if (t->midi_sysex_len >= 9 && t->midi_sysex[8] < 4u) {
            settings_write(t, 10, t->midi_sysex[8]);
        }
        break;
    case 0x0e: /* channels: 0E 00 <out 0..15> <in 0..16> */
        if (t->midi_sysex_len >= 11 && t->midi_sysex[9] < 16u && t->midi_sysex[10] < 17u) {
            settings_write(t, 2, t->midi_sysex[9]);
            settings_write(t, 1, t->midi_sysex[10]);
        }
        t->midi_sysex_echo_block = 1;
        break;
    case 0x75: /* read-all: response is USB-only; suppress echo like stock */
        t->midi_sysex_echo_block = 1;
        break;
    default:
        t->midi_sysex_echo_block = 1;
        break;
    }
}

static void midi_handle_realtime(td3_t *t, uint8_t b)
{
    switch (b) {
    case 0xf8u: midi_ext_f8(t); break;
    case 0xfau: midi_ext_fa(t); break;
    case 0xfbu: midi_ext_fb(t); break;
    case 0xfcu: midi_ext_fc(t); break;
    default: break;
    }
}

void td3_midi_rx(td3_t *t, const uint8_t *bytes, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint8_t b = bytes[i];
        if (b >= 0xf8u) {
            midi_handle_realtime(t, b);
            midi_send_echo(t, &b, 1);
            continue;
        }
        if (b == 0xf0u) {
            t->midi_in_sysex = 1;
            t->midi_sysex_len = 0;
            t->midi_run_status = 0;
            t->midi_ndata = 0;
            t->midi_sysex[t->midi_sysex_len++] = b;
            continue;
        }
        if (b == 0xf7u) {
            if (t->midi_in_sysex) {
                if (t->midi_sysex_len < TD3_MIDI_SYSEX_MAX)
                    t->midi_sysex[t->midi_sysex_len++] = b;
                t->midi_in_sysex = 0;
                midi_handle_sysex(t);
                if (!t->midi_sysex_echo_block)
                    midi_send_echo(t, t->midi_sysex, t->midi_sysex_len);
            }
            continue;
        }
        if (b & 0x80u) {
            if (t->midi_in_sysex) { t->midi_in_sysex = 0; }
            if (b >= 0xf0u) { /* system common: ignore, clear running status */
                t->midi_run_status = 0;
                t->midi_ndata = 0;
                midi_send_echo(t, &b, 1);
                continue;
            }
            t->midi_run_status = b;
            t->midi_ndata = 0;
            uint8_t hi = b & 0xf0u;
            t->midi_data_need = (hi == 0xc0u || hi == 0xd0u) ? 1u : 2u;
            continue;
        }
        if (t->midi_in_sysex) {
            if (t->midi_sysex_len < TD3_MIDI_SYSEX_MAX)
                t->midi_sysex[t->midi_sysex_len++] = b;
            continue;
        }
        if (!t->midi_run_status) continue;
        if (t->midi_ndata < 2u) t->midi_data[t->midi_ndata++] = b;
        if (t->midi_ndata >= t->midi_data_need) {
            uint8_t msg[3];
            msg[0] = t->midi_run_status;
            msg[1] = t->midi_data[0];
            if (t->midi_data_need > 1u) {
                msg[2] = t->midi_data[1];
                t->midi_echo_d2 = msg[2];
            } else {
                msg[2] = t->midi_echo_d2; /* stock buffer retains prior data2 */
            }
            midi_handle_channel(t, msg, 1u + t->midi_data_need);
            midi_send_echo(t, msg, 3); /* DIN echo is always status+d1+d2 */
            t->midi_ndata = 0;
        }
    }
}

/* ---------------------------------------------------------- USB MIDI class */
static void usb_send_packet(td3_t *t, const uint8_t p[4])
{
    if (!t->usb_attached) return;
    if (!t->io.usb_out) return;
    for (int i = 0; i < 4; i++) t->io.usb_out(t->io.ctx, p[i]);
}

/* FUN_08006868: raw MIDI -> USB-MIDI 4-byte event packets (SysEx chunks). */
static void usb_send_raw_sysex(td3_t *t, const uint8_t *raw, uint32_t len)
{
    for (uint32_t i = 0; i < len; i += 3) {
        uint32_t n = len - i;
        if (n > 3) n = 3;
        uint8_t p[4];
        p[0] = (uint8_t)((i + 3u >= len) ? (4u + n) : 4u);
        p[1] = raw[i];
        p[2] = (n > 1) ? raw[i + 1] : 0;
        p[3] = (n > 2) ? raw[i + 2] : 0;
        usb_send_packet(t, p);
    }
}

static void usb_send_ack(td3_t *t)
{
    static const uint8_t ack[11] = {
        0xf0, 0x00, 0x20, 0x32, 0x00, 0x01, 0x0a, 0x01, 0x00, 0x00, 0xf7
    };
    usb_send_raw_sysex(t, ack, sizeof ack);
}

static void usb_send_settings_reply(td3_t *t)
{
    uint8_t raw[19];
    static const uint8_t hdr[8] = { 0xf0, 0x00, 0x20, 0x32, 0x00, 0x01, 0x0a, 0x76 };
    memcpy(raw, hdr, 8);
    raw[8] = t->settings[2];   /* MIDI out channel */
    raw[9] = t->settings[1];   /* MIDI in channel / 16 omni */
    raw[10] = t->settings[3];
    raw[11] = t->settings[4];
    raw[12] = t->settings[5];
    raw[13] = t->settings[7];
    raw[14] = t->settings[8];
    raw[15] = t->settings[10]; /* clock rate */
    raw[16] = t->settings[11]; /* clock source */
    raw[17] = 0x60;            /* MIDI velocity accent threshold */
    raw[18] = 0xf7;
    usb_send_raw_sysex(t, raw, sizeof raw);
}

static void usb_send_pattern_reply(td3_t *t, uint8_t section, uint8_t patnum)
{
    uint8_t raw[123];
    static const uint8_t hdr[8] = { 0xf0, 0x00, 0x20, 0x32, 0x00, 0x01, 0x0a, 0x78 };
    memcpy(raw, hdr, 8);
    raw[8] = section;
    raw[9] = patnum;
    uint32_t block = (uint32_t)section * 16u + (patnum < 8u ? patnum : patnum);
    uint32_t off = block * 0x40u;
    for (uint32_t i = 0; i < 0x38u; i++) {
        uint8_t v = 0;
        if (t->ee_read || (t->eeprom && off + i < t->eeprom_len))
            ee_read_bytes(t, off + i, &v, 1);
        raw[10 + 2 * i] = (uint8_t)(v >> 4);
        raw[11 + 2 * i] = (uint8_t)(v & 0x0fu);
    }
    raw[122] = 0xf7;
    usb_send_raw_sysex(t, raw, 123); /* 8 header + 2 params + 112 nibbles + F7 */
}

static void usb_handle_sysex(td3_t *t, const uint8_t *raw, uint32_t len)
{
    static const uint8_t hdr[7] = { 0xf0, 0x00, 0x20, 0x32, 0x00, 0x01, 0x0a };
    if (len < 8) return;
    for (int i = 0; i < 7; i++) if (raw[i] != hdr[i]) return;
    uint8_t cmd = raw[7];
    switch (cmd) {
    case 0x1b:
        if (len >= 9 && raw[8] < 4u) {
            settings_write(t, 11, raw[8]);
            usb_send_ack(t);
        }
        break;
    case 0x1a:
        if (len >= 9 && raw[8] < 4u) {
            settings_write(t, 10, raw[8]);
            usb_send_ack(t);
        }
        break;
    case 0x0e:
        if (len >= 11 && raw[9] < 16u && raw[10] < 17u) {
            settings_write(t, 2, raw[9]);
            settings_write(t, 1, raw[10]);
            usb_send_ack(t);
        }
        t->midi_sysex_echo_block = 1;
        return;
    case 0x75:
        usb_send_settings_reply(t);
        t->midi_sysex_echo_block = 1;
        return;
    case 0x77:
        if (len >= 10 && raw[8] < 4u && raw[9] < 16u) {
            usb_send_pattern_reply(t, raw[8], raw[9]);
        }
        t->midi_sysex_echo_block = 1;
        return;
    case 0x78:
        if (len >= 122 && raw[8] < 4u && raw[9] < 16u) {
            uint32_t block = (uint32_t)raw[8] * 16u + raw[9];
            uint32_t off = block * 0x40u;
            uint8_t pat[0x38];
            for (uint32_t i = 0; i < 0x38u; i++)
                pat[i] = (uint8_t)((raw[10 + 2 * i] << 4) | (raw[11 + 2 * i] & 0x0fu));
            /* FUN_08006f10 sanity pass before save. */
            if (pat[0x31] > 1u) pat[0x31] = 0;
            if (pat[0x32] == 0u || pat[0x32] > 0x10u) pat[0x32] = 0x10;
            for (uint32_t i = 0; i < 16u; i++) {
                uint8_t n = pat[1 + i] & 0x7fu;
                if ((uint8_t)(n - 0x0cu) > 0x24u) pat[1 + i] = 0x18;
                if (pat[0x11 + i] > 1u) pat[0x11 + i] = 0;
                if (pat[0x21 + i] > 1u) pat[0x21 + i] = 0;
            }
            if (t->ee_write || (t->eeprom && off + sizeof pat <= t->eeprom_len))
                ee_write_bytes(t, off, pat, sizeof pat);
            usb_send_ack(t);
        }
        t->midi_sysex_echo_block = 1;
        return;
    default:
        t->midi_sysex_echo_block = 1;
        return;
    }
}

static void usb_schedule_din(td3_t *t, const uint8_t *raw, uint32_t len)
{
    if (len > sizeof t->usb_din_pending) len = sizeof t->usb_din_pending;
    memcpy(t->usb_din_pending, raw, len);
    t->usb_din_len = (uint16_t)len;
    t->usb_din_due = t->now + TD3_USB_DIN_DELAY_CYCLES;
}

static void usb_handle_channel(td3_t *t, const uint8_t *raw, uint32_t len)
{
    midi_handle_channel(t, raw, len);
    if (!t->midi_sysex_echo_block)
        midi_send_echo(t, raw, len); /* USB -> DIN OUT forward (FUN_08009dd4) */
}

void td3_usb_attach(td3_t *t)
{
    t->usb_attached = 1;
}

/* USB-MIDI event packet stream -> raw MIDI -> class handler (param_3 = 0). */
void td3_usb_midi_rx(td3_t *t, const uint8_t *packets, uint32_t n)
{
    static const uint8_t plen[16] = { 0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1 };
    for (uint32_t i = 0; i + 3 < n; i += 4) {
        const uint8_t *p = packets + i;
        uint8_t cin = p[0] & 0x0fu;
        if (cin == 0x4u) {
            if (p[1] == 0xf0u) t->usb_rx_raw_len = 0;
            for (int k = 1; k <= 3; k++)
                if (t->usb_rx_raw_len < sizeof t->usb_rx_raw)
                    t->usb_rx_raw[t->usb_rx_raw_len++] = p[k];
            continue;
        }
        if (cin == 0x5u || cin == 0x6u || cin == 0x7u) {
            int k = (cin == 0x5u) ? 1 : (cin == 0x6u ? 2 : 3);
            for (int j = 1; j <= k; j++)
                if (t->usb_rx_raw_len < sizeof t->usb_rx_raw)
                    t->usb_rx_raw[t->usb_rx_raw_len++] = p[j];
            usb_handle_sysex(t, t->usb_rx_raw, t->usb_rx_raw_len);
            if (!t->midi_sysex_echo_block)
                usb_schedule_din(t, t->usb_rx_raw, t->usb_rx_raw_len);
            t->usb_rx_raw_len = 0;
            continue;
        }
        uint8_t len = plen[cin];
        if (!len) continue;
        uint8_t raw[3];
        for (int j = 0; j < len; j++) raw[j] = p[1 + j];
        if (cin >= 0x8u) {
            usb_handle_channel(t, raw, len);
        } else {
            /* CIN 2/3/F system messages: forward to DIN when not blocked. */
            if (!t->midi_sysex_echo_block) midi_send_echo(t, raw, len);
        }
    }
}

/* --------------------------------------------------------------- lifecycle */

void td3_set_eeprom_io(td3_t *t, void *ctx,
                       void (*read)(void *, uint32_t, uint8_t *, uint32_t),
                       void (*write)(void *, uint32_t, const uint8_t *, uint32_t))
{
    t->ee_ctx = ctx; t->ee_read = read; t->ee_write = write;
    t->eeprom = NULL; t->eeprom_len = 0x10000u;
}

void td3_init(td3_t *t, const td3_io_t *io, uint8_t *eeprom, size_t eeprom_len)
{
    memset(t, 0, sizeof *t);
    if (io) t->io = *io;
    t->eeprom = eeprom;
    t->eeprom_len = eeprom_len;
    if (eeprom && eeprom_len) (void)td3_boot_init_eeprom(eeprom, eeprom_len, 0x13579bdfu);
    t->mode = TD3_MODE_TRACK_WRITE;
    t->bpm = 120;
    t->midi_pb = 0x2000u;
    t->ui = TD3_UI_NORMAL;
    t->section = TD3_SECTION_A;
    t->audition_key = 0xff;
    t->seq.sub_limit = 2;
    t->seq.blink_limit = 3;
    load_track(t);
    track_apply_byte(t);
    t->transpose_global = 0;
    t->seq.transpose = 0;
    t->trig_level = 1; /* snapshot PA10 TRIG line starts high */
    t->edit_blink_phase = 1;
    t->edit_blink_next = (uint64_t)729u * 84000u; /* first global toggle 584 units after warm t0 */
    settings_load(t);
    load_pattern(t);
    seq_set_tempo(t);
    t->next_scan = TD3_SCAN_CYCLES;
    t->seq.next_tick13 = 0;
    t->seq.next_tick14 = TD3_T14_CYCLES;
    t->cv = TD3_CV_IDLE;
    if (t->io.cv) t->io.cv(t->io.ctx, t->cv);
    publish_led(t);
}

void td3_set_adc(td3_t *t, uint8_t ch, uint32_t value)
{
    if (ch >= 3) return;
    t->adc[ch] = value;
    if (t->service_mode) return; /* service loops read raw ADC; no normal mode/track updates */
    if (ch == 0) {
        t->bpm = td3_decode_bpm(value);
        seq_set_tempo(t);
    } else if (ch == 1) {
        t->group = td3_decode_group(value);
        if (t->mode < TD3_MODE_PATTERN_PLAY) {
            load_track(t);
            track_apply_byte(t);
            if (t->track[0xfa] < 0xfau) t->slot_enabled = 1;
            publish_led(t);
        } else {
            load_pattern(t);
        }
    } else {
        uint8_t m = td3_decode_mode(value);
        if (m != t->mode) {
            if (t->seq.active) seq_stop(t);
            /* Leaving PATTERN WRITE for PATTERN PLAY saves a dirty working pattern */
            /* (FUN_080039fc / FUN_08003a84); other destinations do not save. */
            if (t->mode == TD3_MODE_PATTERN_WRITE && m == TD3_MODE_PATTERN_PLAY &&
                t->pattern_dirty)
                save_pattern(t);
            t->mode = m;
            if (m < TD3_MODE_PATTERN_PLAY) {
                t->track_pending = 0;
                t->transpose_mod = 0;
                t->append_start = t->append_end = t->append_section = 0;
                load_track(t);
                track_apply_byte(t);
                t->slot_enabled = 1;
            } else {
                t->transpose_global = 0;
                if (m == TD3_MODE_PATTERN_WRITE || m == TD3_MODE_PATTERN_PLAY) load_pattern(t);
            }
            if (m != TD3_MODE_PATTERN_WRITE) { t->ui = TD3_UI_NORMAL; t->edit_armed = 0; }
            publish_led(t);
        }
    }
}

/* ---- edit-mode keys (immediate) ---- */

static void enter_note(td3_t *t, int note)
{
    /* FUN_08006bb4: if cursor < pattern steps: optional insert shift (flag 0x2000036c set
     * after the first note of an editing session) then write pitch at cursor, clear its
     * accent/slide flags, advance cursor. */
    uint8_t steps = t->pat[0x32];
    if (steps > 16) steps = 16;
    uint8_t cur = t->note_index;
    if (cur >= steps) return;
    if (t->edit_insert) {
        for (int u = (int)steps - 1; u > (int)cur; u--)
            t->pat[1 + u] = t->pat[u];
    }
    t->pat[1 + cur] = (uint8_t)(note & 0x7f);
    t->pat[0x11 + cur] = 0;
    t->pat[0x21 + cur] = 0;
    t->note_index = (uint8_t)(cur + 1u);
    t->edit_insert = 1;
    t->pattern_dirty = 1;
    publish_cv(t, td3_note_to_cv(note));
}

/* FUN_08006594 pattern-edit half used by PITCH-mode MIDI notes. */
static void midi_pitch_edit(td3_t *t, int pitch, uint8_t vel)
{
    uint8_t steps = t->pat[0x32];
    if (steps > 16) steps = 16;
    uint8_t cur = t->note_index;
    if (cur >= steps) return;
    if (t->edit_insert) {
        for (int u = (int)steps - 1; u > (int)cur; u--)
            t->pat[1 + u] = t->pat[u];
    }
    uint8_t stored = (uint8_t)pitch;
    if (stored > 0x2fu) stored = 0xb0u;
    t->pat[1 + cur] = stored;
    t->pat[0x11 + cur] = (vel > 0x60u) ? 1u : 0u;
    if (cur == 0) t->pat[0x21] = 0;
    else t->pat[0x20 + cur] = 0; /* stock clears previous note slide */
    t->pat[0x21 + cur] = 0;
    t->note_index = (uint8_t)(cur + 1u);
    t->edit_insert = 1;
    t->pattern_dirty = 1;
}

/* 0 note, 1 tie, 2 rest; also advances the time cursor and exits TIME at the end */
static void time_advance(td3_t *t)
{
    uint8_t steps = pattern_steps(t);
    t->pattern_dirty = 1;
    t->step_index++;
    if (t->step_index >= steps) {
        t->step_index = 0;
        t->ui = TD3_UI_NORMAL;
        publish_led(t);
    }
}

static void time_set_step(td3_t *t, int kind) /* 0 note, 1 tie, 2 rest */
{
    uint8_t s = t->step_index % pattern_steps(t);
    uint16_t bit = (uint16_t)(1u << s);
    uint16_t mask = (uint16_t)(t->pat[0x34] | ((uint16_t)t->pat[0x35] << 8));
    uint16_t rest = (uint16_t)(t->pat[0x36] | ((uint16_t)t->pat[0x37] << 8));
    if (kind == 0) { mask |= bit; rest &= (uint16_t)~bit; }
    else if (kind == 1) {
        if (s == 0) mask |= 1u;       /* step 0 cannot be a tie (stock special case) */
        else mask &= (uint16_t)~bit;
        rest &= (uint16_t)~bit;
    } else { rest |= bit; }           /* ACCENT in time mode marks a rest; mask untouched */
    t->pat[0x34] = (uint8_t)(mask & 0xff);
    t->pat[0x35] = (uint8_t)(mask >> 8);
    t->pat[0x36] = (uint8_t)(rest & 0xff);
    t->pat[0x37] = (uint8_t)(rest >> 8);
}

/* Track WRITE white-key press while playing: select pattern slot/range/section for
 * playback and the next WRITE/NEXT append (stock FUN_08007a90 + FUN_08005e74). */
static void track_write_select(td3_t *t, uint8_t slot)
{
    static const uint8_t whites[8] = { 4, 6, 8, 9, 11, 13, 15, 16 };
    uint8_t mn = 8, mx = 0;
    for (uint8_t i = 0; i < 8; i++) {
        if (!t->key_down[whites[i]]) continue;
        if (i < mn) mn = i;
        if (i > mx) mx = i;
    }
    if (mn == 8) mn = mx = slot;
    t->pend_cur = t->pend_start = mn;
    t->pend_end = mx;
    t->pend_section = t->section;
    t->append_start = mn;
    t->append_end = mx;
    t->append_section = t->section;
    t->track_pending = 1;
    t->transpose_global = 0;
    t->pattern_slot = slot;
    publish_led(t);
}

/* FUN_08008f8c (TRACK WRITE): append selected pattern range to the track + EEPROM */
static void track_append(td3_t *t)
{
    uint32_t base = track_eeprom_base(t);
    uint32_t start = t->append_start, end = t->append_end, sec = t->append_section;
    if (start > 7) start = 7;
    if (end > 7) end = 7;
    if (end < start) end = start;
    uint8_t tr = (uint8_t)(t->transpose_global & 0xf);
    for (uint32_t u = start; u <= end; u++) {
        uint8_t pos = t->track_pos;
        if (pos > 0xf9) { pos = 0xf9; t->track_pos = 0xf9; }
        uint8_t val = (uint8_t)(((u + sec * 8u) & 0xf) | (tr << 4));
        t->track[pos] = val;
        ee_write_bytes(t, base + pos, &val, 1);
        t->track_pos++;
    }
    if (t->track_pos > 0xf9) t->track_pos = 0xf9;
    if (t->track_47c) {
        t->track_47c = 0;
        t->track[0xfa] = (uint8_t)(t->track_pos - 1);
        ee_write_bytes(t, base + 0xfa, &t->track[0xfa], 1);
    }
    t->track_pending = 0;
    t->append_start = t->append_end = t->append_section = 0;
    t->pend_cur = t->pend_start = t->pend_end = 0;
    t->pend_section = 0;
    track_apply_byte(t);
}

/* FUN_080034e8: delete track entry at track_pos, shift left, write EEPROM */
static void track_delete(td3_t *t)
{
    uint32_t base = track_eeprom_base(t);
    uint8_t len = t->track[0xfa];
    uint8_t pos = t->track_pos;
    if (pos < len && len != 0) {
        len--;
        t->track[0xfa] = len;
        ee_write_bytes(t, base + 0xfa, &len, 1);
    }
    for (uint32_t u = pos; u < 0xf9; u++) t->track[u] = t->track[u + 1];
    if (pos < 0xfa) t->track[0xf9] = 0;
    if (pos < 0xfa) ee_write_bytes(t, base + pos, t->track + pos, 0xfa - pos);
}

/* FUN_08004bac: insert zero entry at track_pos, shift right, write EEPROM */
static void track_insert(td3_t *t)
{
    uint32_t base = track_eeprom_base(t);
    uint8_t len = t->track[0xfa];
    uint8_t pos = t->track_pos;
    if (pos <= len && len < 0xfa) {
        len++;
        t->track[0xfa] = len;
        ee_write_bytes(t, base + 0xfa, &len, 1);
    }
    for (uint32_t u = 0xf9; u > pos; u--) t->track[u] = t->track[u - 1];
    if (pos < 0xfa) t->track[pos] = 0;
    if (pos < 0xfa) ee_write_bytes(t, base + pos, t->track + pos, 0xfa - pos);
}

static void ui_press(td3_t *t, uint8_t id)
{
    if (t->seq.tap_mode) {
        if (id == TD3_KEY_WRITE_NEXT) seq_tap_press(t);
        return;
    }
    if (t->settings_ui) {
        if (settings_is_digit_key(id)) return; /* digits apply on key release (stock) */
        if (settings_handle_key(t, id)) return;
    }
    switch (id) {
    case TD3_KEY_PITCH_MODE:
        if (t->mode == TD3_MODE_PATTERN_WRITE) {
            if (t->ui == TD3_UI_PITCH) { t->note_index = 0; t->edit_insert = 0; }
            else { t->ui = TD3_UI_PITCH; t->note_index = 0; t->edit_insert = 0; publish_led(t); }
        } else if (t->seq.active && (t->mode == TD3_MODE_TRACK_WRITE || t->mode >= TD3_MODE_PATTERN_PLAY)) {
            t->transpose_mod = 1; /* PITCH held: keyboard keys set transpose */
            publish_led(t);
        }
        return;
    case TD3_KEY_TIME_MODE:
        if (t->mode == TD3_MODE_PATTERN_WRITE) {
            if (t->ui == TD3_UI_TIME) t->step_index = 0;
            else { t->ui = TD3_UI_TIME; t->step_index = 0; publish_led(t); }
        }
        return;
    case TD3_KEY_FUNCTION:
        if (t->ui != TD3_UI_NORMAL) t->fn_suppress = 1;
        else publish_led(t); /* FUNCTION page LEDs */
        return;
    case TD3_KEY_ACCENT:
        if (t->ui == TD3_UI_PITCH) {
            if (t->edit_armed) {
                t->pat[0x11 + (t->note_index % 16)] ^= 1;
                t->pattern_dirty = 1;
                publish_led(t);
            }
        } else if (t->ui == TD3_UI_TIME) {
            time_set_step(t, 2);
            time_advance(t);
        } else if (!t->key_down[TD3_KEY_FUNCTION]) {
            if (t->section == TD3_SECTION_A) t->slot_enabled = 0;
            t->section = TD3_SECTION_A;
            if (t->track_pending) { t->pend_section = t->section; t->append_section = t->section; }
            publish_led(t);
        }
        return;
    case TD3_KEY_SLIDE:
        if (t->ui == TD3_UI_PITCH) {
            if (t->edit_armed) {
                t->pat[0x21 + (t->note_index % 16)] ^= 1;
                t->pattern_dirty = 1;
                publish_led(t);
            }
        } else if (t->ui == TD3_UI_TIME) {
            /* SLIDE has no function in TIME mode */
        } else if (!t->key_down[TD3_KEY_FUNCTION]) {
            if (t->section == TD3_SECTION_B) t->slot_enabled = 0;
            t->section = TD3_SECTION_B;
            if (t->track_pending) { t->pend_section = t->section; t->append_section = t->section; }
            publish_led(t);
        }
        return;
    case TD3_KEY_DOWN:
        if (t->ui == TD3_UI_TIME) { time_set_step(t, 0); time_advance(t); return; }
        return; /* else octave modifier while held */
    case TD3_KEY_UP:
        if (t->ui == TD3_UI_TIME) { time_set_step(t, 1); time_advance(t); return; }
        return; /* else octave modifier while held */
    case TD3_KEY_WRITE_NEXT:
        return; /* cursor advance happens on release; held acts as modifier */
    default:
        break;
    }

    if (t->ui == TD3_UI_NORMAL) {
        if (t->key_down[TD3_KEY_FUNCTION]) {
            if (id == 10u) { settings_open_channel(t); return; } /* FUNCTION+CH: MIDI channels */
            if (t->mode == TD3_MODE_TRACK_WRITE && !t->seq.active) {
                if (id == 5) { track_delete(t); return; }   /* C# = DEL */
                if (id == 7) { track_insert(t); return; }   /* D# = INS */
            }
            if (id == 12) { /* G# = CPY */
                memcpy(t->clipboard, t->pat, TD3_PATTERN_BYTES);
                t->clipboard_valid = 1;
            } else if (id == 14 && t->clipboard_valid) { /* A# = PST */
                memcpy(t->pat, t->clipboard, TD3_PATTERN_BYTES);
                save_pattern(t);
            } else {
                uint8_t slot = key_to_slot(id);
                if (slot != 0xff && t->mode == TD3_MODE_TRACK_WRITE && t->seq.active)
                    track_write_select(t, slot);
            }
            return;
        }
        if (t->transpose_mod && id >= TD3_KEY_KB_FIRST && id <= 16 &&
            (t->mode < TD3_MODE_PATTERN_PLAY || (t->seq.active && t->mode >= TD3_MODE_PATTERN_PLAY))) {
            int semi = td3_key_to_semitone(id);
            if (semi >= 0) {
                t->transpose_global = (uint8_t)semi; /* FUN_08004e44 else branch */
                if (t->mode < TD3_MODE_PATTERN_PLAY) t->track_pending = 1;
                publish_led(t);
            }
            return;
        }
        uint8_t slot = key_to_slot(id);
        if (slot != 0xff) {
            if (t->mode == TD3_MODE_TRACK_WRITE) {
                if (t->seq.active) track_write_select(t, slot);
            } else if (t->mode == TD3_MODE_TRACK_PLAY) {
                /* white keys are inert in TRACK PLAY */
            } else if (t->mode == TD3_MODE_PATTERN_PLAY && t->seq.active) {
                /* queue selection; two held pattern keys select an inclusive range */
                uint8_t other = 0xff;
                static const uint8_t whites[8] = { 4, 6, 8, 9, 11, 13, 15, 16 };
                for (unsigned i = 0; i < 8; i++) {
                    uint8_t k = whites[i];
                    if (k != id && t->key_down[k]) {
                        uint8_t os = key_to_slot(k);
                        if (os != 0xff) { other = os; break; }
                    }
                }
                if (other != 0xff) {
                    uint8_t mn = slot < other ? slot : other;
                    uint8_t mx = slot > other ? slot : other;
                    t->pend_start = mn; t->pend_end = mx; t->pend_cur = mn;
                } else {
                    t->pend_start = t->pend_end = t->pend_cur = slot;
                }
                t->pend_section = t->section;
                t->pend_active = 1;
                publish_led(t);
            } else {
                select_pattern(t, slot);
            }
            return;
        }
        return;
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
        /* Pitch entry auditions the note while the key is held (gate + MIDI note on) */
        t->audition_key = id;
        t->accent = 0;
        t->gate = 1;
        publish_gate(t);
        seq_note_on(t, note, 0x50);
        publish_led(t);
    }
}

/* ---- delayed commands (fire after 75 ms held) ---- */

/* RAND: CLEAR + START/STOP together in PATTERN WRITE overwrites the selected pattern
 * (stock FUN_080076FC / RAND shortcut). Four recipe variants by pattern group. */
static uint32_t rand_next(uint32_t *s)
{
    uint32_t x = *s ? *s : 0x9e3779b9u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *s = x;
    return x;
}

static void randomize_pattern(td3_t *t)
{
    uint8_t p[0x38];
    memset(p, 0, sizeof p);
    uint32_t rng = (uint32_t)(t->now ^ ((uint64_t)t->now >> 32)) ^
                   ((uint32_t)t->pattern_slot * 0x9e3779b1u) ^
                   ((uint32_t)t->group * 0x85ebca6bu) ^ 0x13579bdfu;
    uint8_t recipe = (uint8_t)((t->group > 6u ? 6u : t->group) >> 1);
    unsigned steps = (recipe == 2u) ? 12u : 16u;
    p[0] = 0;
    p[0x31] = (steps == 12u) ? 1u : 0u;
    p[0x32] = (uint8_t)steps;
    uint8_t root = (uint8_t)(0x0c + (rand_next(&rng) % 25u));
    for (unsigned i = 0; i < 16; i++) {
        int n = root;
        if (i && (rand_next(&rng) % (recipe == 1u ? 3u : 5u)) == 0u) {
            uint32_t m = rand_next(&rng);
            n += (m & 1u) ? (int)(3u + (recipe & 1u) * 4u) : -(int)(2u + (recipe & 1u) * 3u);
        }
        if (n < 0x0c) n = 0x0c;
        if (n > 0x30) n = 0x30;
        p[1 + i] = (uint8_t)n;
        uint32_t a = rand_next(&rng) % 5u;
        p[0x11 + i] = (uint8_t)(recipe == 3u ? (a < 2u) : (recipe == 2u ? (a < 2u) : a < 2u));
        p[0x21 + i] = (uint8_t)((rand_next(&rng) % (recipe == 3u ? 4u : 7u)) == 0u);
    }
    uint16_t mask = 0, rest = 0;
    for (unsigned i = 0; i < steps; i++) {
        mask |= (uint16_t)(1u << i);
        if (i != 0 && (rand_next(&rng) % 5u) == 0u) rest |= (uint16_t)(1u << i);
    }
    mask |= 1u;
    rest &= (uint16_t)~1u;
    p[0x34] = (uint8_t)(mask & 0xffu);
    p[0x35] = (uint8_t)(mask >> 8);
    p[0x36] = (uint8_t)(rest & 0xffu);
    p[0x37] = (uint8_t)(rest >> 8);
    memcpy(t->pat, p, sizeof p);
    t->note_index = 0;
    t->step_index = 0;
    t->pattern_dirty = 1;
    save_pattern(t);
    publish_led(t);
}

static void ui_command(td3_t *t, uint8_t id)
{
    /* RAND shortcut: CLEAR + START/STOP held together in PATTERN WRITE (stopped or running). */
    if (t->mode == TD3_MODE_PATTERN_WRITE && t->ui == TD3_UI_NORMAL && !t->seq.tap_mode &&
        ((id == TD3_KEY_CLEAR && t->key_down[TD3_KEY_START_STOP] && !t->key_fired[TD3_KEY_START_STOP]) ||
         (id == TD3_KEY_START_STOP && t->key_down[TD3_KEY_CLEAR] && !t->key_fired[TD3_KEY_CLEAR]))) {
        t->key_fired[TD3_KEY_CLEAR] = 1;
        t->key_fired[TD3_KEY_START_STOP] = 1;
        randomize_pattern(t);
        return;
    }
    if (t->seq.tap_mode && id != TD3_KEY_START_STOP) return;
    /* BACK + WRITE/NEXT pressed together enter the SYNC settings page when stopped. */
    if (id == TD3_KEY_BACK && t->key_down[TD3_KEY_WRITE_NEXT] &&
        !t->key_fired[TD3_KEY_WRITE_NEXT]) {
        t->key_fired[TD3_KEY_WRITE_NEXT] = 1;
        if (!t->seq.active) settings_open_sync(t);
        return;
    }
    if (id == TD3_KEY_WRITE_NEXT && t->key_down[TD3_KEY_BACK] &&
        !t->key_fired[TD3_KEY_BACK]) {
        t->key_fired[TD3_KEY_BACK] = 1;
        if (!t->seq.active) settings_open_sync(t);
        return;
    }
    if (t->settings_ui) settings_close(t);
    switch (id) {
    case TD3_KEY_WRITE_NEXT:
        /* Long hold (~75 ms): TRACK WRITE appends the selected pattern range to the track;
         * PATTERN WRITE + PITCH previews the cursor note (CV + gate) and arms accent/slide. */
        if (t->mode == TD3_MODE_PATTERN_WRITE && t->ui == TD3_UI_TIME) seed_blink(t);
        if (t->mode == TD3_MODE_TRACK_WRITE) {
            track_append(t);
            break;
        }
        if (t->mode == TD3_MODE_PATTERN_WRITE && t->ui == TD3_UI_PITCH) {
            uint8_t steps = t->pat[0x32];
            if (steps > 16) steps = 16;
            if (t->note_index < steps) {
                int pn = (int)(t->pat[1 + t->note_index] & 0x7f);
                t->edit_armed = 1;
                if (t->ui != TD3_UI_NORMAL) seed_blink(t);
                cv_set_note(t, pn);
                if (!t->gate) { t->gate = 1; publish_gate(t); }
            }
        }
        break;
    case TD3_KEY_BACK:
        if (t->ui == TD3_UI_PITCH) {
            if (t->note_index > 0) t->note_index--;
        }
        break;
    case TD3_KEY_CLEAR:
        if (t->ui == TD3_UI_NORMAL && t->mode < TD3_MODE_PATTERN_PLAY) {
            /* TRACK modes: CLEAR = bar reset (track position 0) */
            t->track_pos = 0;
        } else if (t->ui == TD3_UI_NORMAL && t->mode == TD3_MODE_PATTERN_WRITE) {
            /* Hold pattern-select key + CLEAR: select that slot, reset its buffer and write EEPROM */
            static const uint8_t whites[8] = { 4, 6, 8, 9, 11, 13, 15, 16 };
            int white_held = 0;
            for (unsigned i = 0; i < 8; i++) {
                if (t->key_down[whites[i]]) {
                    white_held = 1;
                    t->pattern_slot = (uint8_t)i;
                    clear_pattern_buffer(t);
                    save_pattern(t);
                    publish_led(t);
                    break;
                }
            }
            /* CLEAR while playing PATTERN WRITE enters running tap-write (FUN_08002FBC). */
            if (!white_held && t->seq.active && !t->seq.tap_mode &&
                !t->key_down[TD3_KEY_FUNCTION] &&
                !((t->settings[11] & 3u) == 3u && (t->settings[10] & 3u) <= 1u))
                seq_tap_start(t);
        }
        break;
    case TD3_KEY_START_STOP:
        if (t->seq.tap_mode) {
            /* M16: START/STOP during tap-write stores the tapped timing and stops. */
            seq_tap_finish(t);
            seq_stop(t);
            break;
        }
        if (t->mode < TD3_MODE_PATTERN_PLAY) {
            if (!t->seq.active) {
                /* FUN_08005f58 track start path: refresh track byte (FUN_080034ac/setsel),
                 * then FUN_08003920 loads the pattern from EEPROM (bit-banged read takes
                 * ~3.59 units) before the start routine emits MIDI/CV/gate. */
                track_apply_byte(t);
                uint32_t blk = current_pattern_block(t);
                if ((uint16_t)blk != t->pat_addr) {
                    load_pattern_block(t, blk);
                    t->start_pending = 1;
                    t->start_pending_at = t->now + TD3_EEPROM_READ_CYCLES;
                } else {
                    seq_start(t);
                }
            } else {
                if (t->mode >= TD3_MODE_PATTERN_PLAY) t->slot_enabled = 0;
                if (t->mode == TD3_MODE_TRACK_PLAY) t->edit_blink_phase = 0;
                seq_stop(t);
                if (t->mode == TD3_MODE_TRACK_WRITE) {
                    t->slot_enabled = 1;
                    t->edit_blink_phase = 1;
                    t->edit_blink_next = t->now + (uint64_t)544u * 84000u;
                } else if (t->mode == TD3_MODE_TRACK_PLAY) {
                    t->edit_blink_phase = 0;
                }
            }
        } else {
            if (t->mode == TD3_MODE_PATTERN_WRITE && t->pattern_dirty) save_pattern(t);
            if (t->settings[11] != 0u) ext_key_start(t);
            else if (!t->seq.active) seq_start(t);
            else {
                if (t->mode >= TD3_MODE_PATTERN_PLAY) t->slot_enabled = 0;
                seq_stop(t);
            }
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
        /* the 5 ms scan tick dispatches actions (stock key state machine) */
    } else {
        if (!t->key_down[id]) return;
        t->key_down[id] = 0;
        t->key_state[id] = 0;
        t->key_cd[id] = 0;
        if (t->mode == TD3_MODE_TRACK_WRITE && t->seq.active && !t->transpose_mod &&
            key_to_slot(id) != 0xff)
            t->fn_redraw_at = t->now + (uint64_t)138u * 84000u;
        if (t->settings_ui && settings_is_digit_key(id)) {
            (void)settings_handle_key(t, id);
            return;
        }
        if (id == TD3_KEY_WRITE_NEXT && t->seq.tap_mode) {
            /* End the tapped note; gate was on while WRITE/NEXT was held. */
            t->edit_armed = 0;
            if (t->gate) { t->gate = 0; publish_gate(t); }
        } else if (id == TD3_KEY_WRITE_NEXT) {
            /* WRITE/NEXT release: end preview gate, clear armed flag, advance cursor,
             * or leave TIME at the end */
            t->edit_armed = 0;
            if (t->ui == TD3_UI_PITCH) {
                uint8_t steps = pattern_steps(t);
                if (t->gate) { t->gate = 0; publish_gate(t); }
                if (t->note_index < steps) t->note_index++;
                publish_led(t);
            } else if (t->ui == TD3_UI_TIME) {
                uint8_t steps = pattern_steps(t);
                if (t->step_index < (uint8_t)(steps ? steps - 1 : 0)) t->step_index++;
                else { t->ui = TD3_UI_NORMAL; publish_led(t); }
            }
        } else if (id == TD3_KEY_FUNCTION) {
            t->fn_suppress = 0;
            if (t->ui != TD3_UI_NORMAL) {
                t->ui = TD3_UI_NORMAL;
                t->note_index = 0; t->step_index = 0;
                if (t->mode == TD3_MODE_PATTERN_WRITE && t->pattern_dirty) save_pattern(t);
                t->fn_redraw_at = t->now + (uint64_t)30u * 84000u;
            } else {
                publish_led(t); /* restore normal LEDs after FUNCTION page */
            }
        } else if (id == TD3_KEY_PITCH_MODE) {
            t->transpose_mod = 0;
            if (t->mode == TD3_MODE_TRACK_WRITE && t->seq.active) publish_led(t);
        }
        if (t->mode < TD3_MODE_PATTERN_PLAY && t->key_down[TD3_KEY_FUNCTION]) {
            /* FUN_08004d10 (track modes, FUNCTION held): white key sets track position */
            uint8_t slot = key_to_slot(id);
            if (slot != 0xff) { t->track_pos = slot; t->pattern_slot = slot; }
        }
        if (id == t->audition_key && t->seq.note_active) {
            /* End the pitch-entry audition: gate off + MIDI note off */
            t->gate = 0;
            publish_gate(t);
            seq_note_off(t);
            t->audition_key = 0xff;
            publish_led(t);
        }
    }
}

/* 5 ms scan tick key state machine (FUN_08005c08 / FUN_08004fd8):
 * first tick after press -> state 2; next tick -> state 4 (immediate keys act, delayed
 * keys arm countdown 14); each further tick decrements the countdown and the command
 * fires when it reaches 0 (total press -> fire = 15 scan ticks + phase, i.e. ~75 ms). */
static void key_scan(td3_t *t)
{
    for (uint8_t id = 0; id < TD3_KEY_COUNT; id++) {
        if (!t->key_down[id]) { t->key_state[id] = 0; t->key_cd[id] = 0; continue; }
        if (t->key_state[id] == 0) {
            t->key_state[id] = 2;
        } else if (t->key_state[id] == 2) {
            t->key_state[id] = 4;
            if (!t->service_mode && t->ui == TD3_UI_NORMAL && t->pattern_slot != 0 &&
                t->mode == TD3_MODE_PATTERN_WRITE) {
                t->edit_blink_phase = 1;
                t->edit_blink_next = t->now + TD3_LED_SEED_CYCLES;
            }
            /* white key selecting a different pattern slot seeds the slot LED */
            if (t->ui == TD3_UI_NORMAL) {
                uint8_t slot = key_to_slot(id);
                if (slot != 0xff && slot != t->pattern_slot &&
                    !(t->mode == TD3_MODE_TRACK_WRITE && t->seq.active)) seed_blink(t);
            } else if (id == 4 || id == 6 || id == 8 || id == 9 ||
                       id == 11 || id == 13 || id == 15 || id == 16) {
                seed_blink(t); /* white keys in edit/settings pages seed slot LED phase */
            }
            if (t->settings_ui && id == TD3_KEY_START_STOP) settings_close(t);
            /* BACK + WRITE/NEXT enter the sync page immediately on scan detection,
             * bypassing the delayed-command hold timer. */
            if ((id == TD3_KEY_BACK && t->key_down[TD3_KEY_WRITE_NEXT] && !t->key_fired[TD3_KEY_WRITE_NEXT]) ||
                (id == TD3_KEY_WRITE_NEXT && t->key_down[TD3_KEY_BACK] && !t->key_fired[TD3_KEY_BACK])) {
                t->key_fired[id] = 1;
                t->key_fired[id == TD3_KEY_BACK ? TD3_KEY_WRITE_NEXT : TD3_KEY_BACK] = 1;
                if (!t->seq.active) settings_open_sync(t);
            } else if (is_delayed_key(id) && !(id == TD3_KEY_WRITE_NEXT && t->seq.tap_mode)) {
                t->key_cd[id] = 14;
            } else if (!t->key_fired[id]) {
                t->key_fired[id] = 1;
                ui_press(t, id);
                if (t->key_down[TD3_KEY_FUNCTION]) publish_led(t);
            }
        } else if (is_delayed_key(id) && !(id == TD3_KEY_WRITE_NEXT && t->seq.tap_mode) && !t->key_fired[id]) {
            if (t->key_cd[id] > 0) t->key_cd[id]--;
            if (t->key_cd[id] == 0) {
                t->key_fired[id] = 1;
                ui_command(t, id);
            }
        }
    }
}

/* ---------------------------------------------------- power-on service modes */

static const uint32_t service_key_mask[TD3_KEY_COUNT] = {
    0x1u, 0x4u, 0x10u, 0x8u, 0x400000u, 0x200000u, 0x100000u, 0x80000u,
    0x40000u, 0x20000u, 0x10000u, 0x8000u, 0x4000u, 0x2000u, 0x1000u, 0x800u,
    0x400u, 0x200u, 0x100u, 0x40u, 0x80u, 0x20u, 0x2u, 0x3u
};

static int service_adc_changed(td3_t *t, int ch, uint16_t thr)
{
    int16_t v = (int16_t)(t->adc[ch] & 0xffffu);
    int16_t last = t->service_adc_last[ch];
    int diff = (v >= last) ? (v - last) : (last - v);
    if (diff <= (int)thr) return 0;
    t->service_adc_last[ch] = v;
    return 1;
}

/* FUN_08004424 panel test: all LEDs lit; each pressed key's LED clears after release;
 * TEMPO low+high, all 7 GROUP bands and all 4 MODE bands trigger the POWER off blink. */
static void service_panel_tick(td3_t *t)
{
    uint32_t out = t->service_led & 0x7fffffu;
    if (t->led != out) { t->led = out; if (t->io.led) t->io.led(t->io.ctx, out); }

    for (uint8_t i = 0; i < TD3_KEY_COUNT; i++) {
        if (!t->service_seen[i]) continue;
        if (i == 22 || i == 23) continue; /* BACK/WRITE keep their lit state */
        if ((t->service_seen[22] || t->service_seen[23]) && (i == 0 || i == 1)) continue;
        t->service_led &= ~service_key_mask[i];
    }

    int pressed = -1;
    for (uint8_t i = 0; i < TD3_KEY_COUNT; i++) {
        if (t->key_down[i]) {
            if (pressed >= 0) { pressed = 0xfe; break; }
            pressed = (int)i;
        }
    }
    int all_seen = 1;
    for (uint8_t i = 0; i < TD3_KEY_COUNT; i++)
        if (!t->service_seen[i]) { all_seen = 0; break; }
    if (pressed >= 0 && pressed < (int)TD3_KEY_COUNT) {
        if (pressed == 22) t->service_led = (t->service_led & ~2u) | 1u;
        else if (pressed == 23) t->service_led |= 3u;
        else t->service_led |= service_key_mask[pressed];
        t->service_seen[pressed] = 1;
    }

    uint8_t trig = 0;
    if (all_seen && pressed >= 0 && pressed < (int)TD3_KEY_COUNT) trig = 5;

    if (service_adc_changed(t, 0, 0x19)) {
        uint16_t v = (uint16_t)t->adc[0];
        if (v < 0xfe2u) {
            if (v < 0x1eu) t->service_tempo_low = 1;
        } else t->service_tempo_high = 1;
        if (t->service_tempo_high && t->service_tempo_low) trig = 0x0f;
    }
    if (service_adc_changed(t, 1, 0x1e)) {
        uint16_t v = (uint16_t)t->adc[1];
        uint8_t b = 6;
        if (v < 0x300u) b = 0;
        else if (v < 0x500u) b = 1;
        else if (v < 0x6ffu) b = 2;
        else if (v < 0x8feu) b = 3;
        else if (v < 0xafdu) b = 4;
        else if (v < 0xcfcu) b = 5;
        t->service_group_seen |= (uint8_t)(1u << b);
        if (t->service_group_seen == 0x7fu) trig = 0x0f;
    }
    if (service_adc_changed(t, 2, 0x32)) {
        uint16_t v = (uint16_t)t->adc[2];
        uint8_t b = 3;
        if (v < 0x4a0u) b = 0;
        else if (v < 0x7a0u) b = 1;
        else if (v < 0xb00u) b = 2;
        t->service_mode_seen |= (uint8_t)(1u << b);
        if (t->service_mode_seen == 0x0fu) trig = 0x0f;
    }
    if (t->service_seen[23]) {
        if (trig && !t->service_power_count && t->service_group_seen == 0x7fu &&
            t->service_mode_seen != 0x0fu) {
            t->service_power_count = 15;
            t->service_led ^= 3u;
        } else if (t->service_power_count) {
            t->service_power_count--;
            if (t->service_power_count == 6 || t->service_power_count == 0)
                t->service_led ^= 3u;
        }
    } else {
        if (trig) t->service_power_count = trig;
        if (t->service_power_count) {
            t->service_power_count--;
            t->service_led &= ~3u;
        }
    }
}

static void service_tuning_tick(td3_t *t)
{
    uint32_t out = t->service_led & 0x7fffffu;
    if (t->led != out) { t->led = out; if (t->io.led) t->io.led(t->io.ctx, out); }
    if (t->service_delay) {
        if (--t->service_delay == 0) {
            t->gate = 1; publish_gate(t);
            t->service_led = (t->service_led & ~0x40u) | 0x20u;
        }
        for (uint8_t i = 0; i < TD3_KEY_COUNT; i++)
            if (!t->key_down[i]) t->service_latch[i] = 0;
        return;
    }
    uint8_t edges = 0;
    for (uint8_t i = 0; i < TD3_KEY_COUNT; i++) {
        if (t->key_down[i]) {
            if (t->service_latch[i] == 0) t->service_latch[i] = 1;
            else if (t->service_latch[i] == 1) { t->service_latch[i] = 2; t->service_seen[i] = 1; edges = 1; }
        } else t->service_latch[i] = 0;
    }
    t->service_i++;
    if (edges) {
        if (t->service_seen[13]) {
            t->service_led &= ~0x300u;
            publish_cv(t, td3_note_to_cv(0x21));
        }
        if (t->service_seen[17]) {
            publish_cv(t, td3_note_to_cv(0x15));
            t->service_led = (t->service_led & ~0x100u) | 0x200u;
        }
        if (t->service_seen[18]) {
            publish_cv(t, td3_note_to_cv(0x2d));
            t->service_led = (t->service_led & ~0x200u) | 0x100u;
        }
        if (t->service_seen[19]) {
            t->service_steady = 0;
            t->service_repeat ^= 1u;
            t->service_i = 0;
        }
        if (t->service_seen[21]) {
            t->gate = 0; publish_gate(t);
            publish_cv(t, td3_note_to_cv(0x21));
            t->service_repeat = 0;
            t->service_led &= ~0x300u;
            t->service_steady = 1;
            t->service_delay = 5; /* FUN_080034d8(0x1e): ~22.5 ms steady-tone delay */
        }
        for (uint8_t i = 0; i < TD3_KEY_COUNT; i++)
            if (t->service_seen[i]) t->service_seen[i] = 0;
    }
    if (t->service_delay) {
        for (uint8_t i = 0; i < TD3_KEY_COUNT; i++)
            if (!t->key_down[i]) t->service_latch[i] = 0;
        return;
    }
    if (t->service_steady) {
        t->service_led = (t->service_led & ~0x40u) | 0x20u;
    } else if (t->service_repeat) {
        if (t->service_i == 4) { t->gate = 0; publish_gate(t); }
        else if (t->service_i == 9) { t->gate = 1; publish_gate(t); t->service_i = 0; }
        t->service_led |= 0x40u;
        t->service_led &= ~0x20u;
    } else {
        t->gate = 0; publish_gate(t);
        t->service_i = 0;
        t->service_led &= ~0x40u;
        t->service_led &= ~0x20u;
    }
}

static void service_tick(td3_t *t)
{
    if (t->service_mode == 1u) service_tuning_tick(t);
    else if (t->service_mode == 2u) service_panel_tick(t);
}

void td3_service_start(td3_t *t, uint8_t mode)
{
    t->service_mode = mode;
    memset(t->service_seen, 0, sizeof t->service_seen);
    memset(t->service_latch, 0, sizeof t->service_latch);
    t->service_i = t->service_delay = 0;
    if (mode == 1u) {
        t->service_repeat = 1; t->service_steady = 0;
        t->service_i = 3; /* trace starts mid A-repeat cycle (first tick lands in gate-off phase) */
        t->service_led = 0x2041u;
        t->led = 0x2041u; if (t->io.led) t->io.led(t->io.ctx, t->led);
        t->cv = TD3_CV_IDLE;
        publish_cv(t, td3_note_to_cv(0x21));
        t->gate = 0; publish_gate(t);
        t->gate = 1; publish_gate(t);
    }
    if (mode == 2u) {
        t->service_led = 0xffffffu;
        t->service_power_count = 0;
        t->service_tempo_low = t->service_tempo_high = 0;
        t->service_group_seen = t->service_mode_seen = 0;
        for (int i = 0; i < 3; i++) t->service_adc_last[i] = (int16_t)(t->adc[i] & 0xffffu);
        t->led = 0x7fffffu;
        if (t->io.led) t->io.led(t->io.ctx, t->led);
        t->cv = TD3_CV_IDLE; publish_cv(t, t->cv);
        t->gate = 0; publish_gate(t);
    }
}

/* TRIG sync input PA10 (EXTI10 / FUN_08003B20): source==3 rising starts with FA,
 * falling stops (All Notes Off + FC). Clock pulses still belong to TIMER2 capture. */
void td3_trig_input(td3_t *t, uint8_t level)
{
    level = level ? 1u : 0u;
    if (level == t->trig_level) return;
    t->trig_level = level;
    if (t->settings[11] != 3u) return;
    if (level) {
        if (t->seq.active) return;
        t->seq.active = 1;
        t->slot_enabled = 1;
        t->ext_state = 0;
        t->ext_key_armed = 0;
        t->seq.step = 0; t->seq.note_idx = 0; t->seq.half = 0;
        t->seq.sub_cur = 0; t->seq.blink_cur = 0;
        t->seq.transpose = t->transpose_global;
        seq_apply_limits(t);
        t->seq.blink_bit = 1;
        t->led_seed_until = 0;
        t->seq.next_tick13 = 0;
        t->seq.clock_pending = 0;
        t->seq.f8_due = 0;
        midi_send(t, 0xfa);
        publish_led(t);
    } else if (t->seq.active) {
        seq_stop(t);
    }
    t->trig_started = 0;
}

/* TIMER2 CH0 input capture ISR (FUN_08008CE4, source 3): first capture starts the
 * pattern and plays step 0, each later capture is one F8 tick via seq_t13_tick_ext. */
void td3_trig_clock(td3_t *t)
{
    if (t->settings[11] != 3u || !t->trig_level) return;
    if (!t->seq.active && !t->trig_started) return;
    if (!t->trig_started) {
        t->trig_started = 1;
        t->seq.active = 0;
        seq_start_external(t);
    } else {
        seq_t13_tick_ext(t);
        seq_legato_complete(t); /* capture ISR completes legato note-off before F8 */
    }
    midi_send(t, 0xf8);
}

void td3_run_cycles(td3_t *t, uint64_t cycles)
{
    uint64_t end = t->now + cycles;
    for (;;) {
        if (t->settings_ui && t->now >= t->settings_until) settings_close(t);
        if (t->midi_gate_pending && t->midi_gate_due <= t->now) {
            t->midi_gate_pending = 0;
            t->accent = t->midi_pending_accent;
            publish_accent(t);
            t->gate = 1;
            publish_gate(t);
            continue;
        }
        if (t->usb_din_len && t->usb_din_due <= t->now) {
            uint16_t n = t->usb_din_len;
            t->usb_din_len = 0;
            midi_send_echo(t, t->usb_din_pending, n);
            continue;
        }
        if (t->seq.f8_due && t->seq.f8_due <= t->now) {
            t->seq.f8_due = 0;
            drain_clock(t);
            continue;
        }
        if (t->start_pending && t->start_pending_at <= t->now) {
            t->start_pending = 0;
            seq_start(t);
            drain_clock(t);
            continue;
        }
        if (t->next_scan && t->next_scan <= t->now) {
            t->next_scan += TD3_SCAN_CYCLES;
            if (t->service_mode) {
                service_tick(t);
            } else {
                if (t->settings_ui == TD3_SETTINGS_SYNC && t->settings_sync_next &&
                    t->now >= t->settings_sync_next) {
                    t->settings_sync_phase ^= 1;
                    t->settings_sync_next += TD3_SYNC_FLASH_CYCLES;
                    publish_led(t);
                }
                if (t->seq.active && t->blink_toggle_at && t->now >= t->blink_toggle_at) {
                    t->blink_toggle_at += (uint64_t)600u * 84000u;
                    t->seq.blink_bit ^= 1;
                    publish_led(t);
                }
                if (t->seq.active) {
                    if (t->edit_blink_next) t->edit_blink_next += TD3_SCAN_CYCLES; /* pause edit blink */
                } else if (t->edit_blink_next && t->now >= t->edit_blink_next) {
                    t->edit_blink_next += TD3_LED_BLINK_CYCLES;
                    t->edit_blink_phase ^= 1;
                    if (t->ui == TD3_UI_NORMAL && t->slot_enabled)
                        publish_led(t);
                }
                if (t->fn_redraw_at && t->now >= t->fn_redraw_at) {
                    t->fn_redraw_at = 0;
                    publish_led(t);
                }
                key_scan(t);
                seq_legato_complete(t);
                drain_clock(t);
            }
            continue;
        }
        if (t->seq.next_tick13 && t->seq.next_tick13 <= t->now) {
            t->seq.next_tick13 += seq_period(t);
            seq_t13_tick(t);
            if (t->seq.clock_pending && !t->seq.f8_due)
                t->seq.f8_due = t->now + t->seq.f8_delay;
            continue;
        }
        if (t->seq.next_tick14 && t->seq.next_tick14 <= t->now) {
            t->seq.next_tick14 += TD3_T14_CYCLES;
            seq_t14_tick(t);
            continue;
        }
        if (t->now >= end) break;

        uint64_t next = end;
        if (t->settings_ui && t->settings_until < next) next = t->settings_until;
        if (t->midi_gate_pending && t->midi_gate_due < next) next = t->midi_gate_due;
        if (t->usb_din_len && t->usb_din_due < next) next = t->usb_din_due;
        if (t->seq.f8_due && t->seq.f8_due < next) next = t->seq.f8_due;
        if (t->start_pending && t->start_pending_at < next) next = t->start_pending_at;
        if (t->next_scan && t->next_scan < next) next = t->next_scan;
        if (t->seq.next_tick13 && t->seq.next_tick13 < next) next = t->seq.next_tick13;
        if (t->seq.next_tick14 && t->seq.next_tick14 < next) next = t->seq.next_tick14;
        t->now = next;
    }
}
