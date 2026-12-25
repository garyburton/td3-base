/* td3-base: clean-room TD-3 firmware core (panel slice)
 * SPDX-License-Identifier: MPL-2.0
 */
#ifndef TD3_H
#define TD3_H

#include <stdint.h>
#include <stddef.h>

#define TD3_CPU_HZ            168000000u
#define TD3_KEY_COUNT         24u
#define TD3_PATTERN_BYTES     0x38u

/* Key ids (matrix order; see docs/MAP.md) */
#define TD3_KEY_CLEAR         0
#define TD3_KEY_START_STOP    1
#define TD3_KEY_PITCH_MODE    2
#define TD3_KEY_FUNCTION      3
#define TD3_KEY_KB_FIRST      4   /* 4..16 = keyboard C..C */
#define TD3_KEY_KB_C          4
#define TD3_KEY_DOWN          17
#define TD3_KEY_UP            18
#define TD3_KEY_ACCENT        19
#define TD3_KEY_TIME_MODE     20
#define TD3_KEY_SLIDE         21
#define TD3_KEY_BACK          22
#define TD3_KEY_WRITE_NEXT    23

/* MODE switch decoded state (matches firmware state byte) */
enum {
    TD3_MODE_TRACK_WRITE   = 0,
    TD3_MODE_TRACK_PLAY    = 1,
    TD3_MODE_PATTERN_PLAY  = 2,
    TD3_MODE_PATTERN_WRITE = 3
};

/* Edit state inside PATTERN WRITE */
enum { TD3_UI_NORMAL = 0, TD3_UI_PITCH = 1, TD3_UI_TIME = 2 };

/* Pattern section A/B (ACCENT / SLIDE LEDs) */
enum { TD3_SECTION_A = 0, TD3_SECTION_B = 1 };

/* Pitch CV (TIMER1 CH0 compare): 255 counts/semitone, C2 (note 0x18) = 6120 */
#define TD3_CV_C2       6120u
#define TD3_CV_STEP     255u
#define TD3_NOTE_C2     0x18
#define TD3_NOTE_MIN    0x0c
#define TD3_NOTE_MAX    0x30
#define TD3_CV_IDLE     0x20cfu

/* Delayed panel commands (START/STOP, CLEAR, BACK, WRITE/NEXT) need ~75 ms hold */
#define TD3_HOLD_CYCLES ((uint64_t)TD3_CPU_HZ * 75u / 1000u)

/* 23-bit LED word bits (decoded from the shift register; see MAP.md) */
#define TD3_LED_POWER0   0x000001u
#define TD3_LED_POWER1   0x000002u
#define TD3_LED_NORMAL   0x000008u  /* key id 3 */
#define TD3_LED_PITCH    0x000010u  /* key id 2 */
#define TD3_LED_SLIDE    0x000020u  /* key id 21 = section B */
#define TD3_LED_ACCENT   0x000040u  /* key id 19 = section A */
#define TD3_LED_TIME     0x000080u  /* key id 20 */
#define TD3_LED_START    0x000004u  /* key id 1 */
#define TD3_LED_PATTERN1 0x400000u  /* key id 4: selected pattern LED (flashes) */

/* Outputs from the port -> board (in the browser these drive audio/UI; on the GD32 they
 * become timer compare / GPIO writes). */
typedef struct {
    void *ctx;
    void (*cv)(void *ctx, uint16_t cv);        /* TIMER1 CH0 compare, 0x40000034 */
    void (*led)(void *ctx, uint32_t bits);     /* 23-bit LED shift register word */
    void (*gate)(void *ctx, uint8_t on);       /* PB5 */
    void (*accent)(void *ctx, uint8_t on);     /* logical 1 = accented (PB3 low) */
    void (*slide)(void *ctx, uint8_t on);      /* PA3 */
    void (*midi_out)(void *ctx, uint8_t byte); /* USART0 DATA */
} td3_io_t;

typedef struct td3 {
    td3_io_t io;
    const uint8_t *eeprom;
    size_t eeprom_len;

    uint32_t adc[3];        /* raw ADC averages: 0 TEMPO, 1 GROUP, 2 MODE */
    uint8_t mode;           /* TD3_MODE_* */
    uint16_t bpm;
    uint8_t group;
    uint64_t now;           /* cycles since init (168 MHz time base) */

    uint8_t ui;             /* TD3_UI_* */
    uint8_t section;        /* TD3_SECTION_* */
    uint8_t note_index;     /* pitch entry cursor (0..15) */
    uint8_t step_index;     /* time entry cursor */

    uint8_t pat[TD3_PATTERN_BYTES]; /* working pattern buffer (0x20000D54 layout) */

    uint8_t key_down[TD3_KEY_COUNT];
    uint64_t key_t0[TD3_KEY_COUNT];
    uint8_t key_fired[TD3_KEY_COUNT];

    uint16_t cv;
    uint32_t led;
    uint8_t gate, accent, slide;
} td3_t;

/* knobs.c */
uint16_t td3_decode_bpm(uint32_t v);
uint8_t  td3_decode_group(uint32_t v);
uint8_t  td3_decode_mode(uint32_t v);

/* pitch.c */
int      td3_key_to_semitone(uint8_t key_id); /* 4..16 -> 0..12, else -1 */
uint16_t td3_note_to_cv(int note);

/* td3.c */
void td3_init(td3_t *t, const td3_io_t *io, const uint8_t *eeprom, size_t eeprom_len);
void td3_set_adc(td3_t *t, uint8_t ch, uint32_t value);
void td3_key_raw(td3_t *t, uint8_t id, uint8_t down); /* debounced matrix event */
void td3_run_cycles(td3_t *t, uint64_t cycles);

#endif /* TD3_H */
