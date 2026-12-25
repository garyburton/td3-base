/* td3-base web/WASM shim: one static core instance + small exported API. */
#include "td3.h"
#include <string.h>

#define WEB_EE_SIZE 65536u
#define WEB_MIDI_MAX 4096u

static td3_t g_t;
static uint8_t g_ee[WEB_EE_SIZE];
static uint8_t g_midi[WEB_MIDI_MAX];
static uint32_t g_midi_len;
static uint8_t g_usb[WEB_MIDI_MAX];
static uint32_t g_usb_len;

static void io_cv(void *ctx, uint16_t cv) { (void)ctx; (void)cv; }
static void io_led(void *ctx, uint32_t bits) { (void)ctx; (void)bits; }
static void io_gate(void *ctx, uint8_t on) { (void)ctx; (void)on; }
static void io_accent(void *ctx, uint8_t on) { (void)ctx; (void)on; }
static void io_slide(void *ctx, uint8_t on) { (void)ctx; (void)on; }
static void io_midi(void *ctx, uint8_t b)
{
    (void)ctx;
    if (g_midi_len < WEB_MIDI_MAX) g_midi[g_midi_len++] = b;
}
static void io_usb(void *ctx, uint8_t b)
{
    (void)ctx;
    if (g_usb_len < WEB_MIDI_MAX) g_usb[g_usb_len++] = b;
}

void td3_web_init(uint32_t seed)
{
    memset(&g_t, 0, sizeof g_t);
    memset(g_ee, 0xff, sizeof g_ee);
    g_midi_len = g_usb_len = 0;
    td3_io_t io = { 0, io_cv, io_led, io_gate, io_accent, io_slide, io_midi, io_usb };
    (void)td3_boot_init_eeprom(g_ee, sizeof g_ee, seed);
    td3_init(&g_t, &io, g_ee, sizeof g_ee);
}

void td3_web_set_adc(uint32_t ch, uint32_t value) { td3_set_adc(&g_t, (uint8_t)ch, value); }
void td3_web_key(uint32_t id, uint32_t down) { td3_key_raw(&g_t, (uint8_t)id, (uint8_t)down); }
void td3_web_run_units(uint32_t units)
{
    for (uint32_t i = 0; i < units; i++) td3_run_cycles(&g_t, 84000u);
}
void td3_web_run_cycles(uint32_t cycles) { td3_run_cycles(&g_t, cycles); }
void td3_web_midi_rx_byte(uint32_t b)
{
    uint8_t v = (uint8_t)b;
    td3_midi_rx(&g_t, &v, 1);
}
void td3_web_usb_attach(void) { td3_usb_attach(&g_t); }
void td3_web_usb_rx_packet(uint32_t cin, uint32_t b0, uint32_t b1, uint32_t b2)
{
    uint8_t p[4] = { (uint8_t)cin, (uint8_t)b0, (uint8_t)b1, (uint8_t)b2 };
    td3_usb_midi_rx(&g_t, p, 1);
}
void td3_web_service_start(uint32_t mode) { td3_service_start(&g_t, (uint8_t)mode); }
void td3_web_trig_input(uint32_t level) { td3_trig_input(&g_t, (uint8_t)level); }
void td3_web_trig_clock(void) { td3_trig_clock(&g_t); }

uint32_t td3_web_led(void) { return g_t.led; }
uint32_t td3_web_cv(void) { return g_t.cv; }
uint32_t td3_web_gate(void) { return g_t.gate; }
uint32_t td3_web_accent(void) { return g_t.accent; }
uint32_t td3_web_slide(void) { return g_t.slide; }
uint32_t td3_web_now_units(void) { return (uint32_t)(g_t.now / 84000u); }
uint32_t td3_web_midi_len(void) { return g_midi_len; }
uint32_t td3_web_midi_at(uint32_t i) { return i < g_midi_len ? g_midi[i] : 0; }
void td3_web_midi_clear(void) { g_midi_len = 0; }
uint32_t td3_web_usb_len(void) { return g_usb_len; }
uint32_t td3_web_usb_at(uint32_t i) { return i < g_usb_len ? g_usb[i] : 0; }
void td3_web_usb_clear(void) { g_usb_len = 0; }
uint32_t td3_web_eeprom_at(uint32_t addr)
{
    return addr < WEB_EE_SIZE ? g_ee[addr] : 0xffu;
}
void td3_web_eeprom_set(uint32_t addr, uint32_t value)
{
    if (addr < WEB_EE_SIZE) g_ee[addr] = (uint8_t)value;
}
