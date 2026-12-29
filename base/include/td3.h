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
#define TD3_TRACK_ENTRIES     0xFAu   /* max track entries */
#define TD3_TRACK_BYTES       0xFDu   /* 250 entries + len (+0xFA) + saved pos (+0xFB) */
#define TD3_EEPROM_TRACK_BASE 0x1000u /* + track_index*0x100, 7 tracks */
#define TD3_EEPROM_READ_CYCLES 301560u /* bit-banged 0x38-byte pattern read (~3.59 units) */
#define TD3_SETTINGS_ADDR     0x3080u
#define TD3_SETTINGS_BYTES    12u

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

/* Settings overlay pages (BACK+WRITE/NEXT = sync; FUNCTION+CH = MIDI channels). */
enum {
    TD3_SETTINGS_NONE    = 0,
    TD3_SETTINGS_SYNC    = 1,
    TD3_SETTINGS_CH_OUT  = 2,
    TD3_SETTINGS_CH_IN   = 3
};

/* Pattern section A/B (ACCENT / SLIDE LEDs) */
enum { TD3_SECTION_A = 0, TD3_SECTION_B = 1 };

/* Pitch CV (TIMER1 CH0 compare): 255 counts/semitone, C2 (note 0x18) = 6120 */
#define TD3_CV_C2       6120u
#define TD3_CV_STEP     255u
#define TD3_NOTE_C2     0x18
#define TD3_NOTE_MIN    0x0c
#define TD3_NOTE_MAX    0x30
#define TD3_CV_NOTE_MAX 0x3c /* stock CV table 0x20000C94 runs notes 0x18..0x3C */
#define TD3_CV_IDLE     0x20cfu

/* Delayed panel commands (START/STOP, CLEAR, BACK, WRITE/NEXT) need ~75 ms hold */
#define TD3_HOLD_CYCLES ((uint64_t)TD3_CPU_HZ * 75u / 1000u)
#define TD3_LED_SEED_CYCLES ((uint64_t)TD3_CPU_HZ * 260u / 1000u) /* 520 units to first blink toggle */
#define TD3_LED_BLINK_CYCLES ((uint64_t)TD3_CPU_HZ * 300u / 1000u) /* 600 units half-period */
#define TD3_SYNC_FLASH_FIRST_CYCLES ((uint64_t)84000u * 1184u)
#define TD3_SYNC_FLASH_CYCLES ((uint64_t)84000u * 1016u)

/* Main-loop key/scan tick (5 ms): stock 1 ms flag divided through FUN_08008884 */
#define TD3_SCAN_CYCLES ((uint64_t)TD3_CPU_HZ * 5u / 1000u)
/* Settings pages close after 3 s; a channel digit extends that to 5 s. */
#define TD3_SETTINGS_CLOSE_CYCLES ((uint64_t)TD3_SCAN_CYCLES * 600u)
#define TD3_SETTINGS_DIGIT_CYCLES ((uint64_t)TD3_SCAN_CYCLES * 1000u)
/* Live MIDI note gate is held off until 22 ms after the previous note-off. */
#define TD3_MIDI_NOTE_GAP_CYCLES ((uint64_t)TD3_CPU_HZ * 22u / 1000u)
#define TD3_MIDI_SYSEX_MAX 128u
/* USB SysEx forwarding to DIN lands ~7 trace units (3.5 ms) after the handler. */
#define TD3_USB_DIN_DELAY_CYCLES ((uint64_t)TD3_CPU_HZ * 7u / 2000u)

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
    void (*usb_out)(void *ctx, uint8_t byte);  /* USB MIDI IN endpoint packet bytes */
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
    /* Running tap-write (PATTERN WRITE + CLEAR while playing; FUN_08009180). */
    uint8_t tap_mode;       /* stock 0x2000055c */
    uint8_t tap_state;      /* stock 0x20000558: 0 idle, 1 wait one loop, 2 store on wrap */
    uint32_t tap_u;         /* stock 0x20000560: two subdivisions per step */
    uint32_t tap_stride;    /* metronome spacing: 6 triplet / 4 straight */
    uint8_t tap_note;       /* current tapped pitch (stock 0x20000568 table index) */
    uint8_t midi_note;      /* 0x200004c3: note last sent on (DIN) */
    uint8_t midi_vel;       /* 0x2000050c */
    uint8_t note_active;    /* 0x200004dc: note on sent, off owed */
    uint8_t slide_pending;  /* 0x20000500: legato note-off pending (main loop) */
    uint8_t slide_note;     /* 0x2000050d */
    uint16_t t13_car;       /* TIMER13 CAR (2475 at 101 BPM) */
    uint16_t t13_psc;       /* TIMER13 PSC (1679) */
    uint64_t next_tick13;   /* cycle time of next TIMER13 tick */
    uint64_t f8_delay;      /* main-loop MIDI clock drain latency (calibration, cycles) */
    uint64_t f8_due;        /* scheduled F8 drain time (0 = none) */

    /* TIMER14 glide (0x20000f6c): cur = a*cur + (1-a)*target, a = 0x3f7ee50f */
    float g_cur;            /* +0x04: current float CV */
    float g_tgt;            /* +0x08: target float CV */
    uint8_t glide_active;   /* +0x0c */
    uint8_t glide_dir;      /* +0x10: 1 ascending, 0 descending */
    uint64_t next_tick14;   /* next glide tick */
} td3_seq_t;

typedef struct td3 {
    td3_io_t io;
    uint8_t *eeprom;        /* flat EEPROM image (host/parity); pattern blocks at block*0x40 */
    size_t eeprom_len;
    void *ee_ctx;           /* optional device EEPROM backend (I2C); overrides flat buffer */
    void (*ee_read)(void *ctx, uint32_t addr, uint8_t *dst, uint32_t len);
    void (*ee_write)(void *ctx, uint32_t addr, const uint8_t *src, uint32_t len);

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

    /* Track / TRACK-PATTERN GROUP knob state (0x20000D8C track buffer, 0x20000418 player) */
    uint8_t track[TD3_TRACK_BYTES];   /* 250 entries; [0xFA] len, [0xFB] saved pos */
    uint8_t track_pos;                /* player +0x00: track position */
    uint8_t track_jump;               /* player +0x34 pending jump flag */
    uint8_t track_pending;            /* 0x20000384: track-write selection pending */
    uint8_t transpose_global;         /* 0x200003CC: transpose in semitones */
    uint8_t transpose_mod;            /* 0x20000380: PITCH held modifier (track write, active) */
    uint8_t append_start, append_end, append_section; /* 0x20000C00/C04/C08 */
    uint8_t pend_cur, pend_start, pend_end, pend_section; /* 0x20000BF8 staging selection */
    uint8_t pend_active;               /* queued Pattern Play selection/range at next pattern end */
    uint8_t pattern_start, pattern_end; /* 0x20000BE4 selection range (start/end) */
    uint8_t track_47c;                /* 0x2000047C: set track len on next append */
    uint16_t pat_addr;                /* 0x20000404: loaded pattern block */
    uint8_t start_pending;            /* track START waiting on pattern EEPROM read */
    uint64_t start_pending_at;

    /* EEPROM settings block 0x3080..0x308B (magic A5): [1]=MIDI in 0..16,
     * [2]=MIDI out 0..15, [10]=clock rate 0..3, [11]=clock source 0..3. */
    uint8_t settings[TD3_SETTINGS_BYTES];
    uint8_t settings_ui;              /* TD3_SETTINGS_* overlay page */
    uint8_t settings_pending1;        /* first digit 1 held for two-digit channel entry */
    uint64_t settings_until;          /* auto-close deadline (cycles) */

    /* DIN MIDI IN parser + live note + external clock transport */
    uint8_t midi_run_status;          /* running channel status (0 = none) */
    uint8_t midi_in_sysex;            /* collecting F0..F7 */
    uint8_t midi_sysex[TD3_MIDI_SYSEX_MAX];
    uint8_t midi_sysex_len;
    uint8_t midi_data[2];
    uint8_t midi_ndata;
    uint8_t midi_data_need;
    uint8_t midi_echo_d2;             /* stale data byte 2 used when echoing 1-data msgs */
    uint16_t midi_pb;                 /* pitch bend 14-bit (0x2000 center) */
    uint16_t midi_pb_base;            /* base CV latched by MIDI note-on */
    uint16_t midi_pb_up;              /* bend-up range counts (0x1FE = 2 semitones) */
    uint16_t midi_pb_down;            /* bend-down range counts */
    uint32_t midi_pb_off;             /* last computed bend offset/marker */
    uint8_t midi_sysex_echo_block;    /* stock 0x20000504: suppress SysEx echo after 0E/75 */
    uint8_t midi_live_note;           /* last MIDI note received */
    uint8_t midi_live_active;         /* live note on, waiting for note-off */
    uint8_t midi_gate_pending;        /* gate held off by previous note-off gap */
    uint8_t midi_pending_accent;
    uint64_t midi_gate_due;
    uint64_t midi_gate_free;          /* gate may rise at this time (note-off + 22 ms) */
    uint8_t ext_state;                /* 0 stopped, 1 FA-armed, 2 external clock running */
    uint8_t ext_key_armed;            /* START key armed, waiting for first F8 (pre-roll) */

    /* USB device state and MIDI class logging */
    uint8_t usb_attached;
    uint8_t usb_address;              /* SET_ADDRESS (0..127) */
    uint8_t usb_config;               /* SET_CONFIGURATION */
    uint8_t usb_alt;                  /* GET/SET_INTERFACE alt setting */
    uint8_t usb_stalled;              /* EP0 STALL response state */
    uint8_t usb_stall;                /* EP0 STALL latch bits: 1 IN, 2 OUT (0x200000 in DIEPCTL0/DOEPCTL0) */
    /* Power-on service modes (FUNCTION+6 tuning tone, FUNCTION+COPY panel test). */
    uint8_t service_mode;             /* 0 none, 1 tuning, 2 panel test */
    uint8_t trig_level;               /* PA10 TRIG sync input level (snapshot line starts high) */
    uint8_t trig_started;             /* first TIMER2 capture has started playback */
    uint8_t fn_suppress;              /* FUNCTION held to exit sub-page: no FUNCTION page LED */
    uint8_t settings_sync_phase;      /* sync-page selector flash phase */
    uint64_t settings_sync_next;      /* next sync-page flash toggle time */
    uint64_t led_seed_until;          /* edit-mode slot LED timeout (seeded key press) */
    uint8_t slot_enabled;             /* selected-slot LED enabled by key/WRITE events */
    uint8_t edit_blink_phase;         /* global 600-unit edit blink phase */
    uint64_t edit_blink_next;         /* next global edit blink toggle */
    uint64_t blink_toggle_at;         /* internal-playback timed slot blink toggle */
    uint64_t fn_redraw_at;            /* deferred normal-LED redraw after FUNCTION subpage exit */
    uint8_t service_seen[TD3_KEY_COUNT];
    uint8_t service_i;                /* tuning repeat phase counter */
    uint8_t service_repeat, service_steady, service_delay;
    uint8_t service_latch[TD3_KEY_COUNT]; /* tuning press-edge latches */
    uint32_t service_led;             /* panel: internal full LED word (stock 0x20000398) */
    uint8_t service_power_count;      /* panel cVar12 countdown */
    uint8_t service_tempo_low, service_tempo_high;
    uint8_t service_group_seen;       /* bitmask of 7 GROUP bands seen */
    uint8_t service_mode_seen;        /* bitmask of 4 MODE bands seen */
    int16_t service_adc_last[3];      /* FUN_08002d60 change-detector last values */
    uint8_t usb_rx_raw[256];          /* raw MIDI bytes accumulated from USB-MIDI packets */
    uint16_t usb_rx_raw_len;
    uint8_t usb_din_pending[256];     /* raw SysEx owed to DIN OUT after handler delay */
    uint16_t usb_din_len;
    uint64_t usb_din_due;

    td3_seq_t seq;

    uint16_t cv;
    uint32_t led;
    uint8_t gate, accent, slide;
} td3_t;

/* knobs.c */
uint16_t td3_decode_bpm(uint32_t v);
uint8_t  td3_decode_group(uint32_t v);
uint8_t  td3_decode_mode(uint32_t v);
int      td3_boot_init_eeprom(uint8_t *eeprom, size_t len, uint32_t seed);

/* pitch.c */
int      td3_key_to_semitone(uint8_t key_id); /* 4..16 -> 0..12, else -1 */
uint16_t td3_note_to_cv(int note);

/* td3.c */
void td3_init(td3_t *t, const td3_io_t *io, uint8_t *eeprom, size_t eeprom_len);
void td3_set_eeprom_io(td3_t *t, void *ctx,
                       void (*read)(void *, uint32_t, uint8_t *, uint32_t),
                       void (*write)(void *, uint32_t, const uint8_t *, uint32_t));
void td3_set_adc(td3_t *t, uint8_t ch, uint32_t value);
void td3_key_raw(td3_t *t, uint8_t id, uint8_t down); /* debounced matrix event */
void td3_midi_rx(td3_t *t, const uint8_t *bytes, uint32_t n); /* DIN MIDI IN bytes */
void td3_usb_attach(td3_t *t);                                /* host has configured USB MIDI */
void td3_usb_midi_rx(td3_t *t, const uint8_t *packets, uint32_t n); /* USB-MIDI event packets */
uint32_t td3_usb_control(td3_t *t, const uint8_t setup[8]);   /* EP0 standard request */
void td3_usb_enum(td3_t *t);                                  /* scripted host enumeration */
void td3_service_start(td3_t *t, uint8_t mode);               /* 1 = tuning tone, 2 = panel test */
void td3_trig_input(td3_t *t, uint8_t level);                 /* PA10 TRIG sync input edge */
void td3_trig_clock(td3_t *t);                                /* TIMER2 CH0 capture clock tick */
void td3_run_cycles(td3_t *t, uint64_t cycles);

#endif /* TD3_H */
