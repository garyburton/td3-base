/* Host parity runner: panel_pitch scenario.
 * Replays the same script as td3-re/emu/record_golden.mjs "panel_pitch" against the C port and
 * writes a trace JSON of the same shape as td3-base/traces/panel_pitch.json.
 * Usage: panel_pitch <eeprom.bin> <out.json>
 * SPDX-License-Identifier: MPL-2.0
 */
#include "td3.h"
#include "sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNIT_CYCLES 84000u

typedef struct {
    uint16_t cv;
    uint32_t led;
    uint8_t gate, accent, slide;
} cap_t;

static cap_t g_cap;

static void io_cv(void *ctx, uint16_t cv) { (void)ctx; g_cap.cv = cv; }
static void io_led(void *ctx, uint32_t bits) { (void)ctx; g_cap.led = bits; }
static void io_gate(void *ctx, uint8_t on) { (void)ctx; g_cap.gate = on; }
static void io_accent(void *ctx, uint8_t on) { (void)ctx; g_cap.accent = on; }
static void io_slide(void *ctx, uint8_t on) { (void)ctx; g_cap.slide = on; }
static void io_midi(void *ctx, uint8_t b) { (void)ctx; (void)b; }

static uint32_t bpm_to_adc(int bpm)
{
    if (bpm <= 40) return 0x10;
    if (bpm <= 120) return (uint32_t)(((double)(bpm - 40) * 0x7d2) / 0x50 + 0.5);
    return (uint32_t)(0x7f0 + ((double)(bpm - 120) * 0x7f1) / 0xb4 + 0.5);
}

static td3_t g_t;
static uint8_t g_ee[65536];
static const char *g_ee_sha;

static void pump(unsigned units)
{
    for (unsigned i = 0; i < units; i++) td3_run_cycles(&g_t, UNIT_CYCLES);
}
static void key(uint8_t id, int down) { td3_key_raw(&g_t, id, (uint8_t)down); }
static void press(uint8_t id, unsigned hold, unsigned gap)
{
    key(id, 1); pump(hold); key(id, 0); pump(gap);
}

typedef struct { const char *name; cap_t c; } step_t;
static step_t g_steps[32];
static int g_nsteps;
static void cap(const char *name)
{
    g_steps[g_nsteps].name = name;
    g_steps[g_nsteps].c = g_cap;
    g_nsteps++;
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: %s <eeprom.bin> <out.json>\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("eeprom"); return 2; }
    size_t ee_len = fread(g_ee, 1, sizeof g_ee, f);
    fclose(f);

    sha256_ctx sc; uint8_t dig[32]; static char hex[65];
    sha256_init(&sc); sha256_update(&sc, g_ee, ee_len); sha256_final(&sc, dig);
    for (int i = 0; i < 32; i++) snprintf(hex + 2*i, 3, "%02x", dig[i]);
    g_ee_sha = hex;

    td3_io_t io = { 0, io_cv, io_led, io_gate, io_accent, io_slide, io_midi };
    td3_init(&g_t, &io, g_ee, ee_len);
    td3_set_adc(&g_t, 0, bpm_to_adc(101));
    td3_set_adc(&g_t, 1, 0x400);
    td3_set_adc(&g_t, 2, 0x200); /* PATTERN WRITE */
    pump(150);
    cap("settled");

    press(TD3_KEY_PITCH_MODE, 150, 60); cap("pitch_mode");
    press(TD3_KEY_KB_C, 100, 60);       cap("note_C");
    press(6, 100, 60);                  cap("note_D");
    press(8, 100, 60);                  cap("note_E");

    key(TD3_KEY_UP, 1); pump(100); key(16, 1); pump(100); key(16, 0); pump(60); key(TD3_KEY_UP, 0); pump(60);
    cap("up_plus_C");
    key(TD3_KEY_DOWN, 1); pump(100); key(TD3_KEY_KB_C, 1); pump(100); key(TD3_KEY_KB_C, 0); pump(60); key(TD3_KEY_DOWN, 0); pump(60);
    cap("down_plus_C");

    press(TD3_KEY_TIME_MODE, 200, 60); cap("time_mode");
    press(TD3_KEY_WRITE_NEXT, 250, 60); cap("write_next");
    press(TD3_KEY_ACCENT, 150, 60);    cap("accent_rest");
    press(TD3_KEY_UP, 150, 60);        cap("up_tie");
    press(TD3_KEY_DOWN, 150, 60);      cap("down_note");
    press(TD3_KEY_FUNCTION, 150, 60);  cap("function");
    press(TD3_KEY_ACCENT, 150, 60);    cap("accent_A");
    press(TD3_KEY_SLIDE, 150, 60);     cap("slide_B");

    FILE *o = fopen(argv[2], "w");
    if (!o) { perror("out"); return 2; }
    fprintf(o, "{\n");
    fprintf(o, " \"format\": \"td3-base golden trace v1\",\n");
    fprintf(o, " \"scenario\": \"panel_pitch\",\n");
    fprintf(o, " \"description\": \"PATTERN WRITE panel script: PITCH MODE note entry (C,D,E), DOWN/UP octave modifiers, TIME MODE, WRITE/NEXT, ACCENT/UP/DOWN time entry, FUNCTION, ACCENT/SLIDE section\",\n");
    fprintf(o, " \"units_per_ms\": 2,\n");
    fprintf(o, " \"led_flash_mask\": \"0x400000\",\n");
    fprintf(o, " \"unit_cycles\": %u,\n", UNIT_CYCLES);
    fprintf(o, " \"knobs\": { \"bpm\": 101, \"group\": \"0x400\", \"mode\": \"0x200\" },\n");
    fprintf(o, " \"steps\": [\n");
    for (int i = 0; i < g_nsteps; i++) {
        const step_t *s = &g_steps[i];
        fprintf(o, "  { \"step\": \"%s\", \"led\": \"0x%x\", \"cv\": \"0x%x\", \"gate\": %u, \"accent\": %u, \"slide\": %u, \"eeprom\": \"%s\" }%s\n",
                s->name, s->c.led, s->c.cv, s->c.gate, s->c.accent, s->c.slide, g_ee_sha,
                (i + 1 < g_nsteps) ? "," : "");
    }
    fprintf(o, " ],\n");
    fprintf(o, " \"eeprom\": \"eeprom_panel.bin\"\n");
    fprintf(o, "}\n");
    fclose(o);
    printf("wrote %s (%d steps)\n", argv[2], g_nsteps);
    return 0;
}
