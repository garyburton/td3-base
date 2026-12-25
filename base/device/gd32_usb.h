#ifndef TD3_GD32_USB_H
#define TD3_GD32_USB_H
#include "td3.h"
void td3_gd32_usb_init(void);
void td3_gd32_usb_poll(td3_t *t);
void td3_gd32_usb_out_byte(void *ctx, uint8_t b);
#endif
