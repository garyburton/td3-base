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

/* Main-loop key/scan tick (5 ms): stock 1 ms flag divided through FUN_08008884 */
#define TD3_SCAN_CYCLES ((uint64_t)TD3_CPU_HZ * 5u / 1000u)

/* TIMER14 glide tick: PSC 0, CAR 0x419F (100 us, 5 ticks per trace unit) */
#define TD3_T14_CYCLES 16800u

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

/* Sequencer state (mirrors the stock player struct at 0x20000418; docs/MAP.md). */
typedef struct {
    uint8_t active;         /* playing (player +0x10) */
    uint8_t step;           /* next/current step index (+0x08) */
    uint8_t half;           /* sub-tick half toggle (+0x0c) */
    uint8_t note_idx;       /* note cursor (+0x14) */
    uint8_t slide_state;    /* slide legato flag (+0x28) */
    uint8_t transpose;      /* track transpose (+0x2c) */
    uint8_t clock_pending;  /* MIDI clock bytes owed (+0x54) */
    uint32_t sub_cur;       /* (+0x4c) */
    uint32_t sub_limit;     /* (+0x50) 3 triplet / 2 straight */
    uint32_t blink_cur;     /* (+0x20) */
    uint32_t blink_limit;   /* (+0x24) 2 triplet / 3 straight */
    uint8_t blink_bit;      /* selected-pattern LED blink state */
    uint8_t midi_note;      /* 0x200004c3: note last sent on (DIN) */
    uint8_t midi_vel;       /* 0x2000050c */
    uint8_t note_active;    /* 0x200004dc: note on sent, off owed */
    uint8_t slide_pending;  /* 0x20000500: legato note-off pending (main loop) */
    uint8_t slide_note;     /* 0x2000050d */
    uint16_t t13_car;       /* TIMER13 CAR (2475 at 101 BPM) */
    uint16_t t13_psc;       /* TIMER13 PSC (1679) */
    uint64_t next_tick13;   /* cycle time of next TIMER13 tick */

    /* TIMER14 glide (0x20000f6c): cur = a*cur + (1-a)*target, a = 0x3f7ee50f */
    float g_cur;            /* +0x04: current float CV */
    float g_tgt;            /* +0x08: target float CV */
    uint8_t glide_active;   /* +0x0c */
    uint8_t glide_dir;      /* +0x10: 1 ascending, 0 descending */
    uint64_t next_tick14;   /* next glide tick */
} td3_seq_t;

typedef struct td3 {
    td3_io_t io;
    uint8_t *eeprom;        /* stock EEPROM image (flat; pattern blocks at block*0x40); saves write here */
    size_t eeprom_len;

    uint32_t adc[3];        /* raw ADC averages: 0 TEMPO, 1 GROUP, 2 MODE */
    uint8_t mode;           /* TD3_MODE_* */
    uint16_t bpm;
    uint8_t group;
    uint64_t now;           /* cycles since init (168 MHz time base) */
    uint64_t next_scan;     /* next 5 ms main-loop tick */

    uint8_t ui;             /* TD3_UI_* */
    uint8_t section;        /* TD3_SECTION_* */
    uint8_t note_index;     /* pitch entry cursor (0..15) */
    uint8_t step_index;     /* time entry cursor */

    uint8_t pat[TD3_PATTERN_BYTES]; /* working pattern buffer (0x20000D54 layout) */

    uint8_t key_down[TD3_KEY_COUNT];
    uint64_t key_t0[TD3_KEY_COUNT];
    uint8_t key_fired[TD3_KEY_COUNT];
    uint8_t key_state[TD3_KEY_COUNT]; /* 0 idle, 2 pressed, 4 held/consumed */
    uint8_t key_cd[TD3_KEY_COUNT];    /* delayed command countdown */
    uint8_t pattern_slot;             /* 0..7 white-key pattern selector (0x20000474 slot) */
    uint8_t pattern_dirty;            /* 0x20000408: working pattern modified / needs save */
    uint8_t clipboard_valid;          /* 0x20000414 */
    uint8_t edit_armed;               /* 0x2000037c: WRITE/NEXT+ACCENT/SLIDE arm flag */
    uint8_t edit_insert;              /* 0x2000036c: 0 = first pitch entry overwrites, 1 = insert/shift */
    uint8_t audition_key;             /* pitch-mode note key being auditioned (0xff none) */
    uint8_t clipboard[TD3_PATTERN_BYTES]; /* 0x20000ec2 pattern copy buffer */

    td3_seq_t seq;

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
void td3_init(td3_t *t, const td3_io_t *io, uint8_t *eeprom, size_t eeprom_len);
void td3_set_adc(td3_t *t, uint8_t ch, uint32_t value);
void td3_key_raw(td3_t *t, uint8_t id, uint8_t down); /* debounced matrix event */
void td3_run_cycles(td3_t *t, uint64_t cycles);

#endif /* TD3_H */
