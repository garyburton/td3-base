/* Clean-room USB device descriptors and EP0 standard-request handling.
 * Mirrors the stock TD-3 USB-MIDI composite device (device + config + strings).
 * SPDX-License-Identifier: MPL-2.0
 */
#include "td3.h"
#include <string.h>

static const uint8_t usb_dev_desc[18] = {
    0x12, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0x40,
    0x97, 0x13, 0x26, 0x12, 0x00, 0x02, 0x01, 0x02,
    0x03, 0x01,
};

/* Configuration: AudioControl + MIDIStreaming, EP2 OUT / EP1 IN bulk 64. */
static const uint8_t usb_cfg_desc[0x65] = {
    0x09, 0x02, 0x65, 0x00, 0x02, 0x01, 0x00, 0xc0, 0x00,
    0x09, 0x04, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00,
    0x09, 0x24, 0x01, 0x00, 0x01, 0x09, 0x00, 0x01, 0x01,
    0x09, 0x04, 0x01, 0x00, 0x02, 0x01, 0x03, 0x00, 0x00,
    0x07, 0x24, 0x01, 0x00, 0x01, 0x41, 0x00,
    0x06, 0x24, 0x02, 0x01, 0x01, 0x00,
    0x06, 0x24, 0x02, 0x02, 0x02, 0x00,
    0x09, 0x24, 0x03, 0x01, 0x03, 0x01, 0x02, 0x01, 0x00,
    0x09, 0x24, 0x03, 0x02, 0x04, 0x01, 0x01, 0x01, 0x00,
    0x09, 0x05, 0x02, 0x02, 0x40, 0x00, 0x00, 0x00, 0x00,
    0x05, 0x25, 0x01, 0x01, 0x01,
    0x09, 0x05, 0x81, 0x02, 0x40, 0x00, 0x00, 0x00, 0x00,
    0x05, 0x25, 0x01, 0x01, 0x03,
};

static const uint8_t usb_str0[4] = { 0x04, 0x03, 0x09, 0x04 };
static const uint8_t usb_str1[20] = {
    0x14, 0x03, 'B', 0, 'e', 0, 'h', 0, 'r', 0,
    'i', 0, 'n', 0, 'g', 0, 'e', 0, 'r', 0,
};
static const uint8_t usb_str2[10] = {
    0x0a, 0x03, 'T', 0, 'D', 0, '-', 0, '3', 0,
};
static const uint8_t usb_str3[24] = {
    0x18, 0x03, 'T', 0, 'D', 0, '-', 0, '3', 0, '-', 0,
    'V', 0, '1', 0, '.', 0, '0', 0, '.', 0, '0', 0,
};

/* Class callback GET_DESCRIPTOR blobs (58 bytes each, stock flash slices). */
static const uint8_t usb_class_alt[58] = {
    0x09, 0x04, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x09, 0x24, 0x01,
    0x00, 0x01, 0x09, 0x00, 0x01, 0x01, 0x09, 0x04, 0x01, 0x00, 0x02, 0x01,
    0x03, 0x00, 0x00, 0x07, 0x24, 0x01, 0x00, 0x01, 0x41, 0x00, 0x06, 0x24,
    0x02, 0x01, 0x01, 0x00, 0x06, 0x24, 0x02, 0x02, 0x02, 0x00, 0x09, 0x24,
    0x03, 0x01, 0x03, 0x01, 0x02, 0x01, 0x00, 0x09, 0x24, 0x03,
};
static const uint8_t usb_class_21[58] = {
    0x09, 0x24, 0x01, 0x00, 0x01, 0x09, 0x00, 0x01, 0x01, 0x09, 0x04, 0x01,
    0x00, 0x02, 0x01, 0x03, 0x00, 0x00, 0x07, 0x24, 0x01, 0x00, 0x01, 0x41,
    0x00, 0x06, 0x24, 0x02, 0x01, 0x01, 0x00, 0x06, 0x24, 0x02, 0x02, 0x02,
    0x00, 0x09, 0x24, 0x03, 0x01, 0x03, 0x01, 0x02, 0x01, 0x00, 0x09, 0x24,
    0x03, 0x02, 0x04, 0x01, 0x01, 0x01, 0x00, 0x09, 0x05, 0x02,
};

static uint32_t usb_reply(td3_t *t, const uint8_t *p, uint32_t n, uint32_t wlen)
{
    if (n > wlen) n = wlen;
    if (t->io.usb_out)
        for (uint32_t i = 0; i < n; i++) t->io.usb_out(t->io.ctx, p[i]);
    return n;
}

static void usb_set_stall(td3_t *t, uint8_t bits)
{
    t->usb_stall |= bits;
    t->usb_stalled = 1;
}

/* Handle one EP0 setup packet. Returns number of IN data bytes queued. */
uint32_t td3_usb_control(td3_t *t, const uint8_t setup[8])
{
    uint8_t bm = setup[0], req = setup[1];
    uint16_t val = (uint16_t)(setup[2] | ((uint16_t)setup[3] << 8));
    uint16_t idx = (uint16_t)(setup[4] | ((uint16_t)setup[5] << 8));
    uint16_t wlen = (uint16_t)(setup[6] | ((uint16_t)setup[7] << 8));
    uint8_t b;

    /* Stock FUN_0800D174 dispatch by request type (bm bits 6:5). */
    if ((bm & 0x60u) == 0x20u) {
        /* Class request: only accepted when configured and wIndex low < 2. */
        if (t->usb_config && (idx & 0xffu) < 2u) return 0;
        usb_set_stall(t, 3); /* c68c: both EP0 directions */
        return 0;
    }
    if ((bm & 0x60u) == 0x60u) {
        /* Reserved type: single-direction stall (c870 with bm & 0x80). */
        usb_set_stall(t, (bm & 0x80u) ? 1u : 2u);
        return 0;
    }
    if ((bm & 0x60u) == 0x40u) return 0; /* vendor: stock ignores (no stall) */
    switch (req) {
    case 0: /* GET_STATUS */
        {
            uint8_t st[2] = { 0, 0 };
            return usb_reply(t, st, 2, wlen);
        }
    case 5: /* SET_ADDRESS */
        t->usb_address = (uint8_t)(val & 0x7fu);
        return 0;
    case 6: /* GET_DESCRIPTOR */
        if ((bm & 3u) == 1u) { /* interface recipient -> class callback */
            return usb_reply(t, (val >> 8) == 0x21 ? usb_class_21 : usb_class_alt, 58, wlen);
        }
        if ((bm & 3u) != 0u) return 0; /* endpoint/other recipient: stock ignores */
        if ((val >> 8) > 3u) { usb_set_stall(t, 3); return 0; } /* FUN_0800C9B8 type > 3 */
        switch (val >> 8) {
        case 0: /* stock table-1 quirk: descriptor type 0 returns device descriptor */
        case 1:
            return usb_reply(t, usb_dev_desc, sizeof usb_dev_desc, wlen);
        case 2:
            return usb_reply(t, usb_cfg_desc, sizeof usb_cfg_desc, wlen);
        case 3:
            switch (val & 0xffu) {
            case 0: return usb_reply(t, usb_str0, sizeof usb_str0, wlen);
            case 1: return usb_reply(t, usb_str1, sizeof usb_str1, wlen);
            case 2: return usb_reply(t, usb_str2, sizeof usb_str2, wlen);
            case 3: return usb_reply(t, usb_str3, sizeof usb_str3, wlen);
            default: return 0;
            }
        }
        return 0;
    case 8: /* GET_CONFIGURATION */
        b = t->usb_config;
        return usb_reply(t, &b, 1, wlen);
    case 9: /* SET_CONFIGURATION */
        t->usb_config = (uint8_t)(val & 0xffu);
        t->usb_attached = (t->usb_config != 0) ? 1u : 0u;
        return 0;
    case 10: /* GET_INTERFACE */
        b = t->usb_alt;
        return usb_reply(t, &b, 1, wlen);
    case 11: /* SET_INTERFACE */
        if ((val & 0xffu) == 0u) { t->usb_alt = 0; return 0; }
        usb_set_stall(t, 3);
        return 0;
    default:
        return 0; /* stock table entries for unhandled standard requests are NOPs */
    }
}

static void usb_ctrl(td3_t *t, uint8_t bm, uint8_t req, uint16_t val,
                     uint16_t idx, uint16_t len)
{
    uint8_t s[8] = {
        bm, req, (uint8_t)(val & 0xffu), (uint8_t)(val >> 8),
        (uint8_t)(idx & 0xffu), (uint8_t)(idx >> 8),
        (uint8_t)(len & 0xffu), (uint8_t)(len >> 8),
    };
    (void)td3_usb_control(t, s);
}

/* Host enumeration sequence used by scripts/goldens: descriptors, address,
 * configuration and a final GET_CONFIGURATION. Data bytes go to io.usb_out. */
void td3_usb_enum(td3_t *t)
{
    usb_ctrl(t, 0x80, 6, 0x0100, 0, 18);
    usb_ctrl(t, 0x80, 6, 0x0200, 0, 9);
    usb_ctrl(t, 0x80, 6, 0x0200, 0, 0x65);
    usb_ctrl(t, 0x80, 6, 0x0300, 0x0409, 4);
    usb_ctrl(t, 0x80, 6, 0x0301, 0x0409, 0x80);
    usb_ctrl(t, 0x80, 6, 0x0302, 0x0409, 0x80);
    usb_ctrl(t, 0x80, 6, 0x0303, 0x0409, 0x80);
    usb_ctrl(t, 0x00, 5, 5, 0, 0);
    usb_ctrl(t, 0x00, 9, 1, 0, 0);
    usb_ctrl(t, 0x80, 8, 0, 0, 1);
}
