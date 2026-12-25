/* Script-driven parity runner for PATTERN WRITE edit/storage traces.
 * Usage: edit_run <eeprom.bin> <script.txt> <out.json> <phases.txt>
 * Script lines:
 *   init <bpm_adc> <group_adc> <mode_adc>   (applied before the 150-unit warm-up)
 *   key <id> <hold_units> <gap_units>
 *   down <id> / up <id>
 *   wait <units>
 *   adc <ch> <value> <settle_units>
 * Phases file: scan_phase_cycles, timer14_phase_cycles, scenario, eeprom_out, script,
 * led_flash_mask, time_tolerance, led_time_tolerance, cv_value_tolerance.
 * SPDX-License-Identifier: MPL-2.0
 */
#include "td3.h"
#include "sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNIT_CYCLES 84000u
#define MAX_EV 30000
#define MAX_ACT 256

typedef struct { uint16_t cv; uint32_t led; uint8_t gate, accent, slide; } snap_t;
typedef struct { char op[16]; long a, b, c; uint8_t rx[256]; uint16_t nrx; } act_t;

static snap_t g_cur;
static uint8_t g_midi[256];
static int g_midi_n;
static uint8_t g_usb[2048];
static int g_usb_n;
static td3_t g_t;
static uint8_t g_ee[65536];
static char g_ee_sha[65];

static void io_cv(void *ctx, uint16_t cv) { (void)ctx; g_cur.cv = cv; }
static void io_led(void *ctx, uint32_t bits) { (void)ctx; g_cur.led = bits; }
static void io_gate(void *ctx, uint8_t on) { (void)ctx; g_cur.gate = on; }
static void io_accent(void *ctx, uint8_t on) { (void)ctx; g_cur.accent = on; }
static void io_slide(void *ctx, uint8_t on) { (void)ctx; g_cur.slide = on; }
static void io_midi(void *ctx, uint8_t b) { (void)ctx; if (g_midi_n < (int)sizeof g_midi) g_midi[g_midi_n++] = b; }
static void io_usb(void *ctx, uint8_t b) { (void)ctx; if (g_usb_n < (int)sizeof g_usb) g_usb[g_usb_n++] = b; }

typedef struct { int u; int kind; uint32_t val; } ev_t;
static ev_t g_ev[MAX_EV];
static int g_nev;

static void add_ev(int u, int kind, uint32_t val)
{
    if (g_nev < MAX_EV) { g_ev[g_nev].u = u; g_ev[g_nev].kind = kind; g_ev[g_nev].val = val; g_nev++; }
}

static int g_u;
static snap_t g_prev;
static int g_prev_valid;
static uint8_t g_prev_stall;

static void emit_changes(int u)
{
    snap_t c = g_cur;
    if (g_prev_valid) {
        if (c.cv != g_prev.cv) add_ev(u, 0, c.cv);
        if (c.gate != g_prev.gate) add_ev(u, 1, c.gate);
        if (c.accent != g_prev.accent) add_ev(u, 2, c.accent);
        if (c.slide != g_prev.slide) add_ev(u, 3, c.slide);
        if (c.led != g_prev.led) add_ev(u, 4, c.led);
    }
    for (int k = 0; k < g_midi_n; k++) add_ev(u, 5, g_midi[k]);
    g_midi_n = 0;
    for (int k = 0; k < g_usb_n; k++) add_ev(u, 6, g_usb[k]);
    g_usb_n = 0;
    if (g_t.usb_stall != g_prev_stall) { add_ev(u, 7, g_t.usb_stall); g_prev_stall = g_t.usb_stall; }
    g_prev = c;
    g_prev_valid = 1;
}

static void run_units(int n)
{
    for (int i = 0; i < n; i++) {
        td3_run_cycles(&g_t, UNIT_CYCLES);
        emit_changes(g_u);
        g_u++;
    }
}

static void emit_snap(FILE *o, const snap_t *s, const char *sha)
{
    fprintf(o, "{ \"led\": \"0x%x\", \"cv\": \"0x%x\", \"gate\": %u, \"accent\": %u, \"slide\": %u, \"eeprom\": \"%s\" }",
            s->led, s->cv, s->gate, s->accent, s->slide, sha);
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
        case 5: fprintf(o, "  { \"u\": %d, \"midi\": \"%02x\" }%s\n", e->u, e->val & 0xff, tail); break;
        case 6: fprintf(o, "  { \"u\": %d, \"usb\": \"%02x\" }%s\n", e->u, e->val & 0xff, tail); break;
        default: fprintf(o, "  { \"u\": %d, \"stall\": %u }%s\n", e->u, e->val & 0xff, tail); break;
        }
    }
    fprintf(o, " ]");
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: %s <eeprom.bin> <script.txt> <out.json> <phases.txt>\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("eeprom"); return 2; }
    size_t ee_len = fread(g_ee, 1, sizeof g_ee, f);
    fclose(f);

    act_t acts[MAX_ACT];
    int n_act = 0, init_ch[3] = { -1, -1, -1 }, service_mode = 0;
    char ee_file[128] = "";
    f = fopen(argv[2], "r");
    if (!f) { perror("script"); return 2; }
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || !*p) continue;
        char op[16] = "";
        if (sscanf(p, "%15s", op) != 1) continue;
        if (!strcmp(op, "eeprom")) {
            if (sscanf(p, "%*s %127s", ee_file) != 1) ee_file[0] = 0;
            continue;
        }
        act_t a; memset(&a, 0, sizeof a);
        if (!strcmp(op, "rx") || !strcmp(op, "urx") || !strcmp(op, "uep") || !strcmp(op, "uctrl")) {
            strcpy(a.op, op);
            char *q = p + strlen(op);
            while (*q) {
                while (*q == ' ' || *q == '\t') q++;
                if (!*q || *q == '\n' || *q == '#') break;
                char *endp = NULL;
                unsigned long v = strtoul(q, &endp, 16);
                if (endp == q) break;
                if (a.nrx < sizeof a.rx) a.rx[a.nrx++] = (uint8_t)(v & 0xff);
                q = endp;
            }
            if (n_act < MAX_ACT) acts[n_act++] = a;
            continue;
        }
        if (!strcmp(op, "service")) {
            char nm[16] = "";
            if (sscanf(p, "%*s %15s", nm) == 1) {
                if (!strcmp(nm, "tuning")) service_mode = 1;
                else if (!strcmp(nm, "panel")) service_mode = 2;
            }
            continue;
        }
        if (!strcmp(op, "usbcfg")) {
            strcpy(a.op, "usbcfg");
            if (n_act < MAX_ACT) acts[n_act++] = a;
            continue;
        }
        if (!strcmp(op, "usbenum")) {
            strcpy(a.op, "usbenum");
            if (n_act < MAX_ACT) acts[n_act++] = a;
            continue;
        }
        if (!strcmp(op, "trig")) {
            strcpy(a.op, "trig");
            if (sscanf(p, "%*s %li", &a.a) == 1 && n_act < MAX_ACT) acts[n_act++] = a;
            continue;
        }
        if (!strcmp(op, "trigclk")) {
            strcpy(a.op, "trigclk");
            if (n_act < MAX_ACT) acts[n_act++] = a;
            continue;
        }
        int got = sscanf(p, "%15s %li %li %li", a.op, &a.a, &a.b, &a.c);
        if (got < 2) continue;
        if (!strcmp(a.op, "init")) {
            init_ch[0] = (int)a.a; init_ch[1] = (int)a.b; init_ch[2] = (int)a.c;
            continue;
        }
        if (n_act < MAX_ACT) acts[n_act++] = a;
    }
    fclose(f);
    if (ee_file[0]) {
        char ep[512];
        const char *sl = strrchr(argv[2], '/');
        if (sl) {
            size_t dl = (size_t)(sl - argv[2]);
            if (dl > sizeof ep - 160) dl = sizeof ep - 160;
            memcpy(ep, argv[2], dl);
            ep[dl] = 0;
            strncat(ep, "/", sizeof ep - strlen(ep) - 1);
        } else ep[0] = 0;
        strncat(ep, ee_file, sizeof ep - strlen(ep) - 1);
        FILE *ef = fopen(ep, "rb");
        if (!ef) { perror("script eeprom"); return 2; }
        ee_len = fread(g_ee, 1, sizeof g_ee, ef);
        fclose(ef);
    }

    long scan_phase = -1, t14_phase = -1, f8_delay = -1;
    char scenario[32] = "edit", eeprom_out[64] = "eeprom_edit.bin", script_name[64] = "";
    char ledmask[32] = "0xffffff";
    int time_tol = 64, led_tol = 64, cv_tol = 0;
    f = fopen(argv[4], "r");
    if (!f) { perror("phases"); return 2; }
    char k[64], v[128];
    while (fscanf(f, "%63s %127s", k, v) == 2) {
        if (!strcmp(k, "scan_phase_cycles")) scan_phase = atol(v);
        else if (!strcmp(k, "timer14_phase_cycles")) t14_phase = atol(v);
        else if (!strcmp(k, "f8_delay_cycles")) f8_delay = atol(v);
        else if (!strcmp(k, "scenario")) { strncpy(scenario, v, sizeof scenario - 1); scenario[sizeof scenario - 1] = 0; }
        else if (!strcmp(k, "eeprom_out")) { strncpy(eeprom_out, v, sizeof eeprom_out - 1); eeprom_out[sizeof eeprom_out - 1] = 0; }
        else if (!strcmp(k, "script")) { strncpy(script_name, v, sizeof script_name - 1); script_name[sizeof script_name - 1] = 0; }
        else if (!strcmp(k, "led_flash_mask")) { strncpy(ledmask, v, sizeof ledmask - 1); ledmask[sizeof ledmask - 1] = 0; }
        else if (!strcmp(k, "time_tolerance")) time_tol = atoi(v);
        else if (!strcmp(k, "led_time_tolerance")) led_tol = atoi(v);
        else if (!strcmp(k, "cv_value_tolerance")) cv_tol = atoi(v);
    }
    fclose(f);

    sha256_ctx sc; uint8_t dig[32];
    sha256_init(&sc); sha256_update(&sc, g_ee, ee_len); sha256_final(&sc, dig);
    char init_sha[65];
    for (int i = 0; i < 32; i++) snprintf(init_sha + 2 * i, 3, "%02x", dig[i]);
    snprintf(g_ee_sha, sizeof g_ee_sha, "%s", init_sha);

    memset(&g_cur, 0, sizeof g_cur);
    td3_io_t io = { 0, io_cv, io_led, io_gate, io_accent, io_slide, io_midi, io_usb };
    td3_init(&g_t, &io, g_ee, ee_len);
    if (init_ch[0] >= 0) td3_set_adc(&g_t, 0, (uint32_t)init_ch[0]);
    if (init_ch[1] >= 0) td3_set_adc(&g_t, 1, (uint32_t)init_ch[1]);
    if (init_ch[2] >= 0) td3_set_adc(&g_t, 2, (uint32_t)init_ch[2]);
    if (service_mode == 2) td3_service_start(&g_t, (uint8_t)service_mode);
    for (int i = 0; i < 150; i++) td3_run_cycles(&g_t, UNIT_CYCLES);
    if (service_mode == 1) td3_service_start(&g_t, (uint8_t)service_mode);

    uint64_t t0 = g_t.now;
    if (scan_phase >= 0) g_t.next_scan = t0 + (uint64_t)scan_phase;
    if (t14_phase >= 0) g_t.seq.next_tick14 = t0 + (uint64_t)t14_phase;
    if (f8_delay >= 0) g_t.seq.f8_delay = (uint64_t)f8_delay;
    long eff_scan = (scan_phase >= 0) ? scan_phase : (long)(g_t.next_scan - t0);
    long eff_t14 = (t14_phase >= 0) ? t14_phase : (long)(g_t.seq.next_tick14 - t0);

    snap_t initial = g_cur;
    g_nev = 0; g_u = 0;
    g_prev = initial; g_prev_valid = 1; g_midi_n = 0; g_prev_stall = g_t.usb_stall;
    for (int i = 0; i < n_act; i++) {
        act_t *a = &acts[i];
        if (!strcmp(a->op, "key")) {
            td3_key_raw(&g_t, (uint8_t)a->a, 1);
            emit_changes(g_u);
            run_units((int)a->b);
            td3_key_raw(&g_t, (uint8_t)a->a, 0);
            emit_changes(g_u);
            run_units((int)a->c);
        } else if (!strcmp(a->op, "down")) {
            td3_key_raw(&g_t, (uint8_t)a->a, 1);
            emit_changes(g_u);
        } else if (!strcmp(a->op, "up")) {
            td3_key_raw(&g_t, (uint8_t)a->a, 0);
            emit_changes(g_u);
        } else if (!strcmp(a->op, "wait")) {
            run_units((int)a->a);
        } else if (!strcmp(a->op, "adc")) {
            td3_set_adc(&g_t, (uint8_t)a->a, (uint32_t)a->b);
            emit_changes(g_u);
            run_units((int)a->c);
        } else if (!strcmp(a->op, "rx")) {
            td3_midi_rx(&g_t, a->rx, a->nrx);
        } else if (!strcmp(a->op, "urx") || !strcmp(a->op, "uep")) {
            td3_usb_midi_rx(&g_t, a->rx, a->nrx);
        } else if (!strcmp(a->op, "uctrl")) {
            (void)td3_usb_control(&g_t, a->rx);
        } else if (!strcmp(a->op, "usbcfg")) {
            td3_usb_attach(&g_t);
        } else if (!strcmp(a->op, "usbenum")) {
            td3_usb_enum(&g_t);
        } else if (!strcmp(a->op, "trig")) {
            td3_trig_input(&g_t, (uint8_t)a->a);
        } else if (!strcmp(a->op, "trigclk")) {
            td3_trig_clock(&g_t);
        }
    }
    emit_changes(g_u);
    snap_t final = g_cur;

    sha256_init(&sc); sha256_update(&sc, g_ee, ee_len); sha256_final(&sc, dig);
    for (int i = 0; i < 32; i++) snprintf(g_ee_sha + 2 * i, 3, "%02x", dig[i]);

    FILE *o = fopen(argv[3], "w");
    if (!o) { perror("out"); return 2; }
    fprintf(o, "{\n");
    fprintf(o, " \"format\": \"td3-base golden trace v1\",\n");
    fprintf(o, " \"scenario\": \"%s\",\n", scenario);
    fprintf(o, " \"description\": \"Mode/edit-command trace: pattern editing, saving and storage operations\",\n");
    fprintf(o, " \"units_per_ms\": 2,\n");
    fprintf(o, " \"led_flash_mask\": \"%s\",\n", ledmask);
    fprintf(o, " \"time_tolerance\": %d,\n", time_tol);
    fprintf(o, " \"led_time_tolerance\": %d,\n", led_tol);
    fprintf(o, " \"cv_value_tolerance\": %d,\n", cv_tol);
    fprintf(o, " \"script\": \"%s\",\n", script_name);
    fprintf(o, " \"timer14_period\": 16800,\n");
    fprintf(o, " \"timer14_phase_cycles\": %ld,\n", eff_t14);
    fprintf(o, " \"scan_phase_cycles\": %ld,\n", eff_scan);
    fprintf(o, " \"unit_cycles\": %u,\n", UNIT_CYCLES);
    fprintf(o, " \"initial\": "); emit_snap(o, &initial, init_sha); fprintf(o, ",\n");
    fprintf(o, " \"events\": "); emit_events(o, g_ev, g_nev); fprintf(o, ",\n");
    fprintf(o, " \"final\": "); emit_snap(o, &final, g_ee_sha); fprintf(o, ",\n");
    fprintf(o, " \"eeprom\": \"%s\"\n", eeprom_out);
    fprintf(o, "}\n");
    fclose(o);
    char ep[512];
    snprintf(ep, sizeof ep, "%s.eeprom.bin", argv[3]);
    FILE *ef = fopen(ep, "wb");
    if (ef) { fwrite(g_ee, 1, ee_len, ef); fclose(ef); }
    printf("wrote %s (%d events)\n", argv[3], g_nev);
    return 0;
}
