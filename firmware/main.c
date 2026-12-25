#include <stdint.h>
#include <stddef.h>
#include "td3.h"
#include "gd32.h"
#include "gd32_usb.h"

/* Minimal freestanding memory helpers for the firmware image. */
void *memset(void *d, int c, size_t n) { uint8_t *p = d; while (n--) *p++ = (uint8_t)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { uint8_t *p = d; const uint8_t *q = s; while (n--) *p++ = *q++; return d; }
int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] - y[i];
    return 0;
}

static td3_t g_td3;
static td3_io_t g_io;
static uint16_t g_adc_ring[24];

static void io_cv(void *ctx, uint16_t cv) { (void)ctx; td3_gd32_cv(cv); }
static void io_led(void *ctx, uint32_t bits) { (void)ctx; td3_gd32_led(bits); }
static void io_gate(void *ctx, uint8_t on) { (void)ctx; td3_gd32_gate(on); }
static void io_accent(void *ctx, uint8_t on) { (void)ctx; td3_gd32_accent(on); }
static void io_slide(void *ctx, uint8_t on) { (void)ctx; td3_gd32_slide(on); }
static void io_midi(void *ctx, uint8_t b) { (void)ctx; td3_gd32_midi_out(b); }
static void io_usb(void *ctx, uint8_t b) { td3_gd32_usb_out_byte(ctx, b); }

void td3_firmware_main(void)
{
    td3_gd32_init();
    g_io = (td3_io_t){ 0, io_cv, io_led, io_gate, io_accent, io_slide, io_midi, io_usb };
    td3_init(&g_td3, &g_io, NULL, 0);
    td3_set_eeprom_io(&g_td3, NULL, td3_gd32_ee_read, td3_gd32_ee_write);

    /* Ensure settings defaults exist on a blank external EEPROM. */
    uint8_t s[TD3_SETTINGS_BYTES];
    td3_gd32_ee_read(NULL, TD3_SETTINGS_ADDR, s, 1);
    if (s[0] != 0xa5) {
        static const uint8_t def[TD3_SETTINGS_BYTES] = {
            0xa5, 0x00, 0x00, 0x0c, 0x02, 0x02, 0xff, 0x00, 0x01, 0x60, 0x02, 0x00
        };
        td3_gd32_ee_write(NULL, TD3_SETTINGS_ADDR, def, TD3_SETTINGS_BYTES);
    }
    td3_gd32_adc_init(g_adc_ring);
    td3_gd32_usb_init();
    td3_gd32_time_init();

    for (;;) {
        td3_gd32_scan_keys(&g_td3);
        uint16_t adc[3];
        td3_gd32_adc_read(g_adc_ring, adc);
        td3_set_adc(&g_td3, 0, adc[0]);
        td3_set_adc(&g_td3, 1, adc[1]);
        td3_set_adc(&g_td3, 2, adc[2]);
        while (!td3_gd32_tick_pending()) {
            td3_gd32_scan_keys(&g_td3);
            td3_gd32_usb_poll(&g_td3);
        }
        td3_run_cycles(&g_td3, (uint64_t)TD3_CPU_HZ / 1000u); /* 1 ms of core time */
    }
}
