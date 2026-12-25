/* GD32F350 USBFS (DWC2-style) device peripheral HAL.
 * EP0 control, EP1 bulk IN (MIDI), EP2 bulk OUT (USB-MIDI event packets).
 * Hardware bring-up still needs validation on a real board.
 */
#include "gd32_usb.h"
#include <string.h>

#define UREG(a) (*(volatile uint32_t *)(a))
#define USB_GINTSTS 0x50000014u
#define USB_GINTMSK 0x50000018u
#define USB_GRXSTSP 0x50000020u
#define USB_GRXFSIZ 0x50000024u
#define USB_DIEPMSK 0x50000810u
#define USB_DOEPMSK 0x50000814u
#define USB_DAINTMSK 0x5000081cu
#define USB_DIEPEMPMSK 0x50000834u
#define USB_EP0_IN_CTL 0x50000900u
#define USB_EP0_IN_INT 0x50000908u
#define USB_EP0_IN_TSIZ 0x50000910u
#define USB_EP0_IN_FIFO 0x50001000u
#define USB_EP1_IN_CTL 0x50000920u
#define USB_EP1_IN_INT 0x50000928u
#define USB_EP1_IN_TSIZ 0x50000930u
#define USB_EP1_IN_FIFO 0x50002000u
#define USB_EP0_OUT_CTL 0x50000b00u
#define USB_EP0_OUT_INT 0x50000b08u
#define USB_EP0_OUT_TSIZ 0x50000b10u
#define USB_EP2_OUT_CTL 0x50000b40u
#define USB_EP2_OUT_INT 0x50000b48u
#define USB_EP2_OUT_TSIZ 0x50000b50u
#define USB_RX_FIFO 0x50001000u

static uint8_t ctrl_in[64];
static uint32_t ctrl_len, ctrl_pos;
static uint8_t ctrl_buf[64];
static uint32_t ctrl_buf_len;
static int capturing_ctrl;
static uint8_t ep1_buf[512];
static uint32_t ep1_len, ep1_pos;
static uint8_t ep2_buf[64];
static uint32_t ep2_len;

void td3_gd32_usb_out_byte(void *ctx, uint8_t b)
{
    (void)ctx;
    if (capturing_ctrl) {
        if (ctrl_buf_len < sizeof ctrl_buf) ctrl_buf[ctrl_buf_len++] = b;
    } else if (ep1_len < sizeof ep1_buf) {
        ep1_buf[ep1_len++] = b;
    }
}

static void ep0_start_in(uint32_t len)
{
    ctrl_len = len; ctrl_pos = 0;
    /* FIFO0 fill: transfer size = len, 1 packet (or 0-length status). */
    UREG(USB_EP0_IN_TSIZ) = ((1u << 19) | (len & 0x7fu));
    uint32_t nw = (len + 3) >> 2;
    for (uint32_t i = 0; i < nw; i++) {
        uint32_t w = 0;
        for (uint32_t k = 0; k < 4; k++) {
            uint32_t p = i * 4 + k;
            w |= (uint32_t)(p < len ? ctrl_in[p] : 0) << (8 * k);
        }
        UREG(USB_EP0_IN_FIFO) = w;
    }
    UREG(USB_EP0_IN_CTL) = (1u << 31) | (1u << 26) | (1u << 15) | 64u;
}

static void ep1_service(void)
{
    if (ep1_pos >= ep1_len) { ep1_pos = ep1_len = 0; return; }
    uint32_t chunk = ep1_len - ep1_pos;
    if (chunk > 64) chunk = 64;
    uint32_t nw = (chunk + 3) >> 2;
    for (uint32_t i = 0; i < nw; i++) {
        uint32_t w = 0;
        for (uint32_t k = 0; k < 4; k++) {
            uint32_t p = ep1_pos + i * 4 + k;
            w |= (uint32_t)(p < ep1_len ? ep1_buf[p] : 0) << (8 * k);
        }
        UREG(USB_EP1_IN_FIFO) = w;
    }
    ep1_pos += chunk;
    UREG(USB_EP1_IN_TSIZ) = ((1u << 19) | (chunk & 0x7fu));
    UREG(USB_EP1_IN_CTL) = (1u << 31) | (1u << 26) | (1u << 15) | 64u;
    UREG(USB_EP1_IN_CTL) |= (1u << 28); /* SETUP/clear NAK */
}

void td3_gd32_usb_init(void)
{
    /* Device mode, soft reset, FIFO sizes: RX 128, EP0 TX 64, EP1 TX 64. */
    UREG(0x5000000cu) = (UREG(0x5000000cu) & ~(1u << 30)) | (1u << 30);
    UREG(0x50000010u) = 1u;
    for (uint32_t i = 0; i < 1000 && (UREG(0x50000010u) & 1u); i++) { }
    UREG(USB_GRXFSIZ) = 128u;
    UREG(0x50000028u) = 64u | (128u << 16);
    UREG(0x50000808u) = 64u | (192u << 16);
    UREG(USB_GINTMSK) = 0x0000b8d0u; /* RXFLVL|IEPINT|ENUMDONE|USBRST */
    UREG(USB_DIEPMSK) = 0xbu;
    UREG(USB_DOEPMSK) = 0xbu;
    UREG(USB_DIEPEMPMSK) = 0x3u;
    UREG(USB_DAINTMSK) = (1u << 0) | (1u << 1) | (1u << 16);
    UREG(USB_EP0_OUT_TSIZ) = (1u << 19) | 64u;
    UREG(USB_EP0_OUT_CTL) = (1u << 31) | (1u << 26) | (1u << 15) | 64u;
    UREG(USB_EP1_IN_CTL) = (1u << 28) | (1u << 15) | 64u;
    UREG(USB_EP2_OUT_TSIZ) = (1u << 19) | 64u;
    UREG(USB_EP2_OUT_CTL) = (1u << 31) | (1u << 26) | (1u << 15) | 64u;
    capturing_ctrl = 0;
    ctrl_len = ctrl_pos = ctrl_buf_len = ep1_len = ep1_pos = ep2_len = 0;
}

static void read_setup(uint8_t s[8])
{
    uint32_t w0 = UREG(USB_RX_FIFO);
    uint32_t w1 = UREG(USB_RX_FIFO);
    for (int i = 0; i < 4; i++) { s[i] = (uint8_t)(w0 >> (8 * i)); s[4 + i] = (uint8_t)(w1 >> (8 * i)); }
}

void td3_gd32_usb_poll(td3_t *t)
{
    uint32_t st = UREG(USB_GINTSTS);
    if (st & 0x800u) { /* USB reset */
        UREG(USB_GINTSTS) = 0x800u;
        UREG(USB_EP0_OUT_TSIZ) = (1u << 19) | 64u;
        UREG(USB_EP0_OUT_CTL) = (1u << 31) | (1u << 26) | (1u << 15) | 64u;
        UREG(USB_EP0_IN_CTL) = (1u << 28) | (1u << 15) | 64u;
    }
    if (st & 0x1000u) UREG(USB_GINTSTS) = 0x1000u; /* enum done */
    if (st & 0x10u) { /* RXFLVL */
        for (;;) {
            uint32_t rx = UREG(USB_GRXSTSP);
            uint32_t pktst = (rx >> 17) & 0xfu;
            uint32_t ep = rx & 0xfu;
            uint32_t bcnt = (rx >> 4) & 0x7ffu;
            if (pktst == 6u && ep == 0u) { /* SETUP */
                uint8_t setup[8];
                read_setup(setup);
                capturing_ctrl = 1; ctrl_buf_len = 0;
                (void)td3_usb_control(t, setup);
                capturing_ctrl = 0;
                uint32_t n = ctrl_buf_len;
                if (n > sizeof ctrl_in) n = sizeof ctrl_in;
                memcpy(ctrl_in, ctrl_buf, n);
                ep0_start_in(n);
                UREG(USB_EP0_OUT_INT) = 8u; /* STUP */
            } else if (pktst == 2u && ep == 2u) { /* OUT data packet */
                ep2_len = 0;
                uint32_t words = (bcnt + 3) >> 2;
                for (uint32_t i = 0; i < words; i++) {
                    uint32_t w = UREG(USB_RX_FIFO);
                    for (uint32_t k = 0; k < 4; k++)
                        if (ep2_len < sizeof ep2_buf) ep2_buf[ep2_len++] = (uint8_t)(w >> (8 * k));
                }
                if (ep2_len > bcnt) ep2_len = bcnt;
                UREG(USB_GINTSTS) = 0x10u;
                break;
            } else if (pktst == 3u && ep == 2u) { /* OUT complete */
                if (ep2_len) td3_usb_midi_rx(t, ep2_buf, ep2_len);
                UREG(USB_EP2_OUT_INT) = 1u;
                ep2_len = 0;
            } else if (pktst == 4u) { /* SETUP complete */
                continue;
            }
            if (!(UREG(USB_GINTSTS) & 0x10u)) break;
        }
    }
    if (st & 0x40000u) { /* IEPINT */
        if (UREG(USB_EP0_IN_INT) & 1u) UREG(USB_EP0_IN_INT) = 1u;
        if (UREG(USB_EP1_IN_INT) & 1u) {
            UREG(USB_EP1_IN_INT) = 1u;
            ep1_service();
        }
        UREG(USB_GINTSTS) = 0x40000u;
    }
    if (ep1_len > ep1_pos) ep1_service();
}
