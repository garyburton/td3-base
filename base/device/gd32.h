/* Minimal GD32F350 register-level HAL for td3-base custom firmware. */
#ifndef TD3_GD32_H
#define TD3_GD32_H

#include <stdint.h>
#include "td3.h"

void td3_gd32_init(void);
void td3_gd32_led(uint32_t bits);
void td3_gd32_cv(uint16_t cv);
void td3_gd32_gate(uint8_t on);
void td3_gd32_accent(uint8_t on);
void td3_gd32_slide(uint8_t on);
void td3_gd32_midi_out(uint8_t byte);

void td3_gd32_ee_read(void *ctx, uint32_t addr, uint8_t *dst, uint32_t len);
void td3_gd32_ee_write(void *ctx, uint32_t addr, const uint8_t *src, uint32_t len);
void td3_gd32_scan_keys(td3_t *t);
void td3_gd32_adc_init(uint16_t *ring);
void td3_gd32_adc_read(const uint16_t *ring, uint16_t out[3]);
void td3_gd32_time_init(void);
int  td3_gd32_tick_pending(void);

#endif
