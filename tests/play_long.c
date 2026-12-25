/* Host parity runner: play_long scenario (block 0: 16 steps, ties/rests/slides/glide/accent/wrap).
 * Replays the same script as td3-re/emu/record_long.mjs and writes a trace JSON of the same shape
 * as td3-base/traces/play_long.json.
 * Usage: play_long <eeprom.bin> <out.json> [phases.txt]
 *   phases.txt lines: "scan_phase_cycles <n>" and "timer14_phase_cycles <n>"
 * SPDX-License-Identifier: MPL-2.0
 */
#include "td3.h"
#include "sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNIT_CYCLES 84000u
#define MAX_EV 24000

typedef struct { uint16_t cv; uint32_t led; uint8_t gate, accent, slide; } snap_t;

static snap_t g_cur;
static uint8_t g_midi[256];
static int g_midi_n;

static void io_cv(void *ctx, uint16_t cv) { (void)ctx; g_cur.cv = cv; }
static void io_led(void *ctx, uint32_t bits) { (void)ctx; g_cur.led = bits; }
static void io_gate(void *ctx, uint8_t on) { (void)ctx; g_cur.gate = on; }
static void io_accent(void *ctx, uint8_t on) { (void)ctx; g_cur.accent = on; }
static void io_slide(void *ctx, uint8_t on) { (void)ctx; g_cur.slide = on; }
static void io_midi(void *ctx, uint8_t b) { (void)ctx; if (g_midi_n < (int)sizeof g_midi) g_midi[g_midi_n++] = b; }

static td3_t g_t;
static uint8_t g_ee[65536];
static char g_ee_sha[65];

typedef struct { int u; int kind; uint32_t val; } ev_t;
static ev_t g_ev[MAX_EV];
static int g_nev;

static void add_ev(int u, int kind, uint32_t val)
{
    if (g_nev < MAX_EV) { g_ev[g_nev].u = u; g_ev[g_nev].kind = kind; g_ev[g_nev].val = val; g_nev++; }
}

static void run_recording(int n)
{
    snap_t prev = g_cur;
    g_nev = 0;
    for (int i = 0; i < n; i++) {
        g_midi_n = 0;
        td3_run_cycles(&g_t, UNIT_CYCLES);
        snap_t c = g_cur;
        if (c.cv != prev.cv) add_ev(i, 0, c.cv);
        if (c.gate != prev.gate) add_ev(i, 1, c.gate);
        if (c.accent != prev.accent) add_ev(i, 2, c.accent);
        if (c.slide != prev.slide) add_ev(i, 3, c.slide);
        if (c.led != prev.led) add_ev(i, 4, c.led);
        for (int k = 0; k < g_midi_n; k++) add_ev(i, 5, g_midi[k]);
        prev = c;
    }
}

static void pump(unsigned units)
{
    for (unsigned i = 0; i < units; i++) td3_run_cycles(&g_t, UNIT_CYCLES);
}
static void key(uint8_t id, int down) { td3_key_raw(&g_t, id, (uint8_t)down); }

static uint32_t bpm_to_adc(int bpm)
{
    if (bpm <= 40) return 0x10;
    if (bpm <= 120) return (uint32_t)(((double)(bpm - 40) * 0x7d2) / 0x50 + 0.5);
    return (uint32_t)(0x7f0 + ((double)(bpm - 120) * 0x7f1) / 0xb4 + 0.5);
}

static void emit_snap(FILE *o, const snap_t *s)
{
    fprintf(o, "{ \"led\": \"0x%x\", \"cv\": \"0x%x\", \"gate\": %u, \"accent\": %u, \"slide\": %u, \"eeprom\": \"%s\" }",
            s->led, s->cv, s->gate, s->accent, s->slide, g_ee_sha);
}

static void emit_events(FILE *o, const ev_t *ev, int n)
{
    fprintf(o, "[\n");
    for (int i = 0; i < n; i++) {
        const ev_t *e = &ev[i];
        const char *tail = (i + 1 < n) ? "," : "";
        switch (e->kind) {
        case 0: fprintf(o, "  { \"u\": %d, \"cv\": \"0x%x\" }%s\n", e->u, e->val, tail); break;
        case 1: fprintf(o, "  { \"u\": %d, \"gate\": %u }%s\n", e->u, e->val, tail); break;
        case 2: fprintf(o, "  { \"u\": %d, \"accent\": %u }%s\n", e->u, e->val, tail); break;
        case 3: fprintf(o, "  { \"u\": %d, \"slide\": %u }%s\n", e->u, e->val, tail); break;
        case 4: fprintf(o, "  { \"u\": %d, \"led\": \"0x%x\" }%s\n", e->u, e->val, tail); break;
        default: fprintf(o, "  { \"u\": %d, \"midi\": \"%02x\" }%s\n", e->u, e->val & 0xff, tail); break;
        }
    }
    fprintf(o, " ]");
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: %s <eeprom.bin> <out.json> [phases.txt]\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("eeprom"); return 2; }
    size_t ee_len = fread(g_ee, 1, sizeof g_ee, f);
    fclose(f);

    long scan_phase = -1, t14_phase = -1;
    long group_adc = 0xc00;
    int run_units = 6150;
    char scenario[32] = "play_long";
    char eeprom_out[64] = "eeprom_long.bin";
    if (argc >= 4) {
        FILE *pf = fopen(argv[3], "r");
        if (pf) {
            char k[64], v[128];
            while (fscanf(pf, "%63s %127s", k, v) == 2) {
                if (!strcmp(k, "scan_phase_cycles")) scan_phase = atol(v);
                else if (!strcmp(k, "timer14_phase_cycles")) t14_phase = atol(v);
                else if (!strcmp(k, "group_adc")) group_adc = strtol(v, NULL, 0);
                else if (!strcmp(k, "run_units")) run_units = atoi(v);
                else if (!strcmp(k, "scenario")) { strncpy(scenario, v, sizeof scenario - 1); scenario[sizeof scenario - 1] = 0; }
                else if (!strcmp(k, "eeprom_out")) { strncpy(eeprom_out, v, sizeof eeprom_out - 1); eeprom_out[sizeof eeprom_out - 1] = 0; }
            }
            fclose(pf);
        }
    }

    sha256_ctx sc; uint8_t dig[32];
    sha256_init(&sc); sha256_update(&sc, g_ee, ee_len); sha256_final(&sc, dig);
    for (int i = 0; i < 32; i++) snprintf(g_ee_sha + 2 * i, 3, "%02x", dig[i]);

    memset(&g_cur, 0, sizeof g_cur);
    td3_io_t io = { 0, io_cv, io_led, io_gate, io_accent, io_slide, io_midi };
    td3_init(&g_t, &io, g_ee, ee_len);
    td3_set_adc(&g_t, 0, bpm_to_adc(101));
    td3_set_adc(&g_t, 1, (uint32_t)group_adc);
    td3_set_adc(&g_t, 2, 0x600);  /* PATTERN PLAY */
    pump(150);
    snap_t initial = g_cur;

    /* Align the port's 5 ms scan tick and TIMER14 glide tick to the trace reference point. */
    uint64_t press_now = g_t.now;
    if (scan_phase >= 0) g_t.next_scan = press_now + (uint64_t)scan_phase;
    if (t14_phase >= 0) g_t.seq.next_tick14 = press_now + (uint64_t)t14_phase;
    long eff_scan = (scan_phase >= 0) ? scan_phase : (long)(g_t.next_scan - press_now);
    long eff_t14 = (t14_phase >= 0) ? t14_phase : (long)(g_t.seq.next_tick14 - press_now);

    static ev_t press_ev[MAX_EV];
    static ev_t run_ev[MAX_EV];
    int n_press, n_run;

    key(TD3_KEY_START_STOP, 1);
    run_recording(250);
    n_press = g_nev;
    memcpy(press_ev, g_ev, sizeof(ev_t) * (size_t)n_press);
    key(TD3_KEY_START_STOP, 0);
    snap_t after_press = g_cur;
    run_recording(run_units);
    n_run = g_nev;
    memcpy(run_ev, g_ev, sizeof(ev_t) * (size_t)n_run);
    snap_t final = g_cur;

    FILE *o = fopen(argv[2], "w");
    if (!o) { perror("out"); return 2; }
    fprintf(o, "{\n");
    fprintf(o, " \"format\": \"td3-base golden trace v1\",\n");
    fprintf(o, " \"scenario\": \"%s\",\n", scenario);
    fprintf(o, " \"description\": \"PATTERN PLAY extended: notes, ties, rests, slides/glide, accents, pattern wrap\",\n");
    fprintf(o, " \"units_per_ms\": 2,\n");
    fprintf(o, " \"led_flash_mask\": \"0x400000\",\n");
    fprintf(o, " \"time_tolerance\": 8,\n");
    fprintf(o, " \"led_time_tolerance\": 64,\n");
    fprintf(o, " \"cv_value_tolerance\": 0,\n");
    fprintf(o, " \"press_units\": 250,\n");
    fprintf(o, " \"run_units\": %d,\n", run_units);
    fprintf(o, " \"timer14_period\": 16800,\n");
    fprintf(o, " \"timer14_phase_cycles\": %ld,\n", eff_t14);
    fprintf(o, " \"scan_phase_cycles\": %ld,\n", eff_scan);
    fprintf(o, " \"unit_cycles\": %u,\n", UNIT_CYCLES);
    fprintf(o, " \"knobs\": { \"bpm\": 101, \"group\": \"0x%lx\", \"mode\": \"0x600\" },\n", group_adc);
    fprintf(o, " \"initial\": "); emit_snap(o, &initial); fprintf(o, ",\n");
    fprintf(o, " \"press_events\": "); emit_events(o, press_ev, n_press); fprintf(o, ",\n");
    fprintf(o, " \"after_press\": "); emit_snap(o, &after_press); fprintf(o, ",\n");
    fprintf(o, " \"run_events\": "); emit_events(o, run_ev, n_run); fprintf(o, ",\n");
    fprintf(o, " \"final\": "); emit_snap(o, &final); fprintf(o, ",\n");
    fprintf(o, " \"eeprom\": \"%s\"\n", eeprom_out);
    fprintf(o, "}\n");
    fclose(o);
    printf("wrote %s (press %d events, run %d events)\n", argv[2], n_press, n_run);
    return 0;
}
