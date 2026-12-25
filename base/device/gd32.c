#include "gd32.h"

#define GPIOA_BASE 0x48000000u
#define GPIOB_BASE 0x48000400u
#define GPIO_CTL0  0x00u
#define GPIO_ISTAT 0x08u
#define GPIO_OCTL  0x14u
#define GPIO_BOP   0x18u
#define GPIO_BC    0x28u

#define RG(port, off) (*(volatile uint32_t *)((port) + (off)))

static void small_delay(void) { for (volatile uint32_t i = 0; i < 8; i++) { } }

/* ---- bit-banged I2C EEPROM on GPIOB PB10=SCL, PB11=SDA ---- */
static void scl(int high) { RG(GPIOB_BASE, high ? GPIO_BOP : GPIO_BC) = 1u << 10; small_delay(); }
static void sda_out(int high) { RG(GPIOB_BASE, high ? GPIO_BOP : GPIO_BC) = 1u << 11; small_delay(); }
static void sda_input(void) { RG(GPIOB_BASE, GPIO_CTL0) &= ~(3u << 22); small_delay(); }
static void sda_output(void) { RG(GPIOB_BASE, GPIO_CTL0) |= (1u << 22); small_delay(); sda_out(1); }
static int sda_read(void) { return (int)((RG(GPIOB_BASE, GPIO_ISTAT) >> 11) & 1u); }

static void i2c_start(void)
{
    sda_output(); sda_out(1); scl(1);
    sda_out(0); scl(0);
}
static void i2c_stop(void)
{
    sda_output(); sda_out(0); scl(1); sda_out(1);
}
static void i2c_wbit(int bit)
{
    sda_output(); sda_out(bit ? 1 : 0);
    scl(1); scl(0);
}
static int i2c_rbit(void)
{
    sda_input(); scl(1); int b = sda_read(); scl(0); return b;
}
static int i2c_wbyte(uint8_t v)
{
    for (int i = 7; i >= 0; i--) i2c_wbit((v >> i) & 1);
    int ack = !i2c_rbit();
    sda_output();
    return ack;
}
static uint8_t i2c_rbyte(int ack)
{
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) v = (uint8_t)((v << 1) | i2c_rbit());
    sda_output();
    i2c_wbit(ack ? 0 : 1); /* master ACK low on last? ACK means SDA low */
    return v;
}

void td3_gd32_ee_read(void *ctx, uint32_t addr, uint8_t *dst, uint32_t len)
{
    (void)ctx;
    if (!len) return;
    i2c_start();
    (void)i2c_wbyte(0xa0);
    (void)i2c_wbyte((uint8_t)(addr >> 8));
    (void)i2c_wbyte((uint8_t)addr);
    i2c_start();
    (void)i2c_wbyte(0xa1);
    for (uint32_t i = 0; i < len; i++) dst[i] = i2c_rbyte(i + 1 < len);
    i2c_stop();
}

void td3_gd32_ee_write(void *ctx, uint32_t addr, const uint8_t *src, uint32_t len)
{
    (void)ctx;
    uint32_t i = 0;
    while (i < len) {
        uint32_t page = 64u - (addr & 63u);
        uint32_t n = len - i < page ? len - i : page;
        i2c_start();
        (void)i2c_wbyte(0xa0);
        (void)i2c_wbyte((uint8_t)(addr >> 8));
        (void)i2c_wbyte((uint8_t)addr);
        for (uint32_t k = 0; k < n; k++) (void)i2c_wbyte(src[i + k]);
        i2c_stop();
        /* EEPROM write-cycle delay (approx; conservative busy wait). */
        for (volatile uint32_t d = 0; d < 16000u; d++) { }
        addr += n; i += n;
    }
}

/* ---- LED shift register PB14 data, PB12 clock, PB13 latch ---- */
void td3_gd32_led(uint32_t bits)
{
    RG(GPIOB_BASE, GPIO_BC) = 1u << 12;
    for (int i = 0; i < 23; i++) {
        if ((bits >> i) & 1u) RG(GPIOB_BASE, GPIO_BOP) = 1u << 14;
        else RG(GPIOB_BASE, GPIO_BC) = 1u << 14;
        RG(GPIOB_BASE, GPIO_BOP) = 1u << 12;
        RG(GPIOB_BASE, GPIO_BC) = 1u << 12;
    }
    RG(GPIOB_BASE, GPIO_BC) = 1u << 13;
    RG(GPIOB_BASE, GPIO_BOP) = 1u << 13;
    RG(GPIOB_BASE, GPIO_BC) = 1u << 13;
}

void td3_gd32_cv(uint16_t cv) { *(volatile uint32_t *)0x40000034u = cv; }
void td3_gd32_gate(uint8_t on) { RG(GPIOB_BASE, on ? GPIO_BOP : GPIO_BC) = 1u << 5; }
void td3_gd32_accent(uint8_t on) { RG(GPIOB_BASE, on ? GPIO_BC : GPIO_BOP) = 1u << 3; }
void td3_gd32_slide(uint8_t on) { RG(GPIOA_BASE, on ? GPIO_BOP : GPIO_BC) = 1u << 3; }
void td3_gd32_midi_out(uint8_t byte) { *(volatile uint32_t *)0x40013828u = byte; }

/* ---- key matrix: PA6 row clock, PB0..PB2 active-low columns ---- */
static const uint8_t k_block_ids[24] = {
    0, 2, 23, 1, 22, 21, 3, 20, 19, 4, 14, 18,
    6, 12, 17, 8, 10, 16, 9, 7, 15, 11, 5, 13
};
static uint8_t k_prev[24];

void td3_gd32_scan_keys(td3_t *t)
{
    for (int b = 0; b < 8; b++) {
        RG(GPIOA_BASE, GPIO_BC) = 1u << 6;
        small_delay();
        RG(GPIOA_BASE, GPIO_BOP) = 1u << 6;
        small_delay();
        uint32_t cols = RG(GPIOB_BASE, GPIO_ISTAT);
        for (int c = 0; c < 3; c++) {
            uint8_t id = k_block_ids[b * 3 + c];
            uint8_t down = ((cols >> c) & 1u) ? 0u : 1u;
            if (down != k_prev[id]) {
                k_prev[id] = down;
                td3_key_raw(t, id, down);
            }
        }
    }
}

void td3_gd32_init(void)
{
    /* GPIOB: PB10/11 I2C (out, open-drain via software), PB12/13/14 LED, PB3/PB5 outputs;
     * PB0..2 inputs. GPIOA: PA6 key-row clock, PA3 slide output. */
    uint32_t ctl_b = RG(GPIOB_BASE, GPIO_CTL0);
    ctl_b &= ~((3u << 0) | (3u << 4) | (3u << 6) | (3u << 10) | (3u << 20) | (3u << 22) |
               (3u << 24) | (3u << 26) | (3u << 28));
    ctl_b |= (1u << 6) | (1u << 10) | (1u << 20) | (1u << 22) | (1u << 24) | (1u << 26) | (1u << 28);
    RG(GPIOB_BASE, GPIO_CTL0) = ctl_b;
    RG(GPIOB_BASE, GPIO_OCTL) |= (1u << 10) | (1u << 11); /* bus idle high */
    uint32_t ctl_a = RG(GPIOA_BASE, GPIO_CTL0);
    ctl_a &= ~((3u << 12) | (3u << 6));
    ctl_a |= (1u << 12) | (1u << 6); /* PA6, PA3 outputs */
    RG(GPIOA_BASE, GPIO_CTL0) = ctl_a;
    for (int i = 0; i < 24; i++) k_prev[i] = 0;
}


/* ---- ADC IN0..IN2 continuous scan (24 halfwords) -> DMA channel 0 ring ---- */
#define ADC_BASE 0x40012400u
#define DMA_BASE 0x40020000u
void td3_gd32_adc_init(uint16_t *ring)
{
    /* Reset calibration, then calibrate the ADC (GD32F350 CTL1 bits 3/2). */
    RG(ADC_BASE, 0x08u) |= (1u << 3);
    for (volatile uint32_t d = 0; d < 200u; d++) { }
    RG(ADC_BASE, 0x08u) |= (1u << 2);
    for (volatile uint32_t d = 0; d < 2000u; d++) { }
    /* Sequence: IN0, IN1, IN2 (3 conversions, 8 scans per 24-entry ring). */
    RG(ADC_BASE, 0x2cu) = (2u << 20);                 /* RSQ0: RL=3 */
    RG(ADC_BASE, 0x34u) = 0u | (1u << 5) | (2u << 10); /* RSQ2: IN0, IN1, IN2 */
    RG(ADC_BASE, 0x08u) = 0x3u;                        /* CTL1: ADCON + CONT */
    /* DMA ch0: paddr ADC_RDATA, halfword memory, circular, 24 entries. */
    RG(DMA_BASE, 0x08u + 0x04u) = 24u;
    RG(DMA_BASE, 0x08u + 0x08u) = 0x4001244cu;
    RG(DMA_BASE, 0x08u + 0x0cu) = (uint32_t)(uintptr_t)ring;
    RG(DMA_BASE, 0x08u) = (1u << 12) | (1u << 5) | 1u;
    RG(ADC_BASE, 0x08u) = 0x3u;                        /* write after DMA armed */
}
void td3_gd32_adc_read(const uint16_t *ring, uint16_t out[3])
{
    for (int ch = 0; ch < 3; ch++) {
        uint32_t sum = 0;
        for (int i = 0; i < 8; i++) sum += ring[i * 3 + ch];
        out[ch] = (uint16_t)(sum / 8u);
    }
}


/* ---- SysTick 1 ms time base (168 MHz core clock) ---- */
#define SYSTICK_CSR (*(volatile uint32_t *)0xE000E010u)
#define SYSTICK_RVR (*(volatile uint32_t *)0xE000E014u)
#define SYSTICK_CVR (*(volatile uint32_t *)0xE000E018u)
void td3_gd32_time_init(void)
{
    SYSTICK_CVR = 0;
    SYSTICK_RVR = 167999u;       /* 1 ms at 168 MHz */
    SYSTICK_CSR = 5u;            /* ENABLE | CLKSOURCE */
}
int td3_gd32_tick_pending(void)
{
    return (int)((SYSTICK_CSR & 0x10000u) != 0u); /* read clears COUNTFLAG */
}
