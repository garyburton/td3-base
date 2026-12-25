# td3-base

Clean-room C implementation of the **Behringer TD-3** firmware (reverse-engineered from the
official 1.3.7 image) with **1:1 functional parity**, intended as the TD-3 equivalent of
`fm1-base`: a reusable base layer that custom firmwares build on (as a git submodule) and that
also compiles for the browser (WASM + AudioWorklet), like the fm1 web emulator. Live site:
<https://garyburton.github.io/td3-base/> (emulator at `/emu/`).

Status: **slices 1–48 done (host parity + web/WASM + ARM firmware)** — the C port reproduces all golden traces recorded
from the stock 1.3.7 firmware via `tools/parity.sh`:
- `panel_pitch`: knob decoders, key→note mapping, pitch CV formula, PITCH/TIME/FUNCTION modes,
  octave modifiers, section A/B, LED composition (15/15 checkpoints).
- `play_pattern`: sequencer playback — TIMER13 24 ppqn tick wheel, START/STOP, step player,
  half-step gate/MIDI note-off, legato/slide path, rests/ties, MIDI OUT (FA/F8/note on/off),
  START LED — 60/60 events, max timestamp delta 5 units (2.5 ms).
- `play_long` + `play_up`: extended playback (pattern wrap, accents, ties, rests, slides with
  TIMER14 glide in both directions) — CV samples bit-exact, events ≤1 unit.
- `edit_pitch` + `edit_ops`: pattern editing and storage — pattern slot/section selection, pitch
  entry with insert-shift + audition, WRITE/NEXT long-hold preview + accent/slide toggles,
  TIME-mode entry, FUNCTION+CPY/PST clipboard, pattern clear combo, dirty flag/save on START or
  WRITE→PLAY switch, EEPROM write-back. `edit_pitch`: 188/188 event values exact, max timestamp
  delta 6 units (3 ms), EEPROM byte-exact. `edit_ops`: EEPROM byte-exact (its LED events are
  masked — see traces/README.md).
- `track_write` + `track_play`: track modes and chaining — TRACK WRITE append (WRITE/NEXT
  long-hold), TRACK PLAY entry chaining with transposition/section-slot bytes, track wrap and
  reload, FUNCTION+PITCH-held transpose, track DEL/INS with EEPROM rewrite, pattern EEPROM read
  latency on START, STOP All Notes Off/FC MIDI. `track_write`: 293/293 event values exact, max
  timestamp delta 6 units, EEPROM byte-exact. `track_play`: 642/642 event values exact, max
  timestamp delta 1 unit, EEPROM byte-exact.
- `settings_channel` + `settings_sync` + `settings_sync_select`: settings block (`0x3080` magic
  + channels/source/rate), FUNCTION+CH MIDI out/in channel pages, BACK+WRITE/NEXT sync page,
  EEPROM byte writes, timeout close, channel-routed MIDI OUT note statuses. `settings_channel`:
  51/51 non-LED event values exact, EEPROM byte-exact; `settings_sync` 46/46 non-LED events
  exact (sync page timeout close then pattern playback, EEPROM restored); `settings_sync_select`
  EEPROM byte-exact (`0x308A=3`, `0x308B=2`). LED page blink timing is now exact/unmasked
  for `settings_channel` and `settings_sync`; `settings_sync_select` keeps its LED mask.
- `midi_notes` + `midi_sysex` + `midi_sync` + `midi_key_start`: DIN MIDI IN over the stock
  USART0-RX circular DMA ring (`0x20000F80`, 300 bytes): streaming parser/running status, channel
  filter/omni, live notes (44-unit gate hold-off after note-off, velocity > 0x60 = accent,
  MIDI note = internal note+12), soft-thru echo, SysEx settings writes (`0x1B` source, `0x1A`
  rate, `0x0E` channels) and echo suppression after `0x0E`/`0x75`, plus external MIDI clock
  transport (FA arm, first F8 start, FC stop, FB continue, local START-key pre-roll). All
  non-LED events exact (`midi_notes` 66/66, `midi_sysex` 20/20, `midi_sync` 65/65,
  `midi_key_start` 34/34), EEPROM byte-exact.
- `usb_notes` + `usb_sysex` + `usb_pattern`: USB-MIDI class path (USART-independent): USB event
  packet decode/encode, USB notes/off + live voice + USB→DIN forward, USB-only settings writes
  (`0x1B`/`0x1A`/`0x0E`) with ACK packet streams, settings read `0x75` → `0x76` reply,
  pattern read `0x77` → `0x78` 123-byte reply and pattern write `0x78` with firmware sanity
  pass + ACK + EEPROM write-back. 20/20, 96/96 and 508/508 events exact; EEPROM byte-exact.
- `usb_enum`: DWC2-style USB device controller model + host enumeration through the stock USB
  ISR/stack — bus reset, ENUMDONE, EP0 setup interrupt, TXFEMP FIFO fill (`0x50000834`),
  IN/OUT completion, refresh of EP0 descriptors (device, config, strings 0–3), SET_ADDRESS and
  SET_CONFIGURATION (EP1 IN / EP2 OUT bulk 64 configured) plus GET_CONFIGURATION. Clean-room
  descriptors/EP0 standard-request handling in `base/app/usb.c`; 187/187 reply bytes exact.
- `usb_ep`: USB MIDI through the real controller endpoints — host OUT packets on EP2 hit the
  RX-FIFO handler/class callback/ring path (note on/off + DIN soft-thru), and the USB `0x1B`
  request returns its 16-byte ACK packet stream on EP1 IN via FIFO fill/host drain; 224/224
  events exact (`uep` script action in recorder/runner).
- `usb_ep2`: large USB-only replies through controller endpoints — 164-byte `0x77` pattern read
  and 28-byte `0x75` settings read queued in 64-byte EP1 transfers (stock `FUN_080099c0`
  chunking / class busy-flag handshake) and drained by the host; 379/379 events exact.
  USB realtime FA/F8/FC was probed and is echo-only on stock (no transport), even with MIDI
  clock source set.
- `usb_ep3`: `0x78` pattern write and `0x77` read-back through real EP2 OUT/EP1 IN chunks
  (≤64-byte OUT packets); ACK, 164-byte read-back and EEPROM hash exact; 367/367 events.
- `usb_ctrl`: EP0 class-control transfers — interface-recipient GET_DESCRIPTOR type `0x21`
  returns the 58-byte class blob, non-`0x21` returns the alternate 58-byte blob, GET_INTERFACE
  returns alt state, SET_INTERFACE alt0 accepted; 305/305 events exact (`uctrl` script action).
- `midi_cc`: DIN two-byte channel echoes pad with retained stale data2 (initial 0, updated by
  any 3-byte message); CC/pitch-bend/program/aftertouch echo; pitch bend maps 14-bit value to
  ±0x1FE around the MIDI-note base CV with stock center deadband and min/max CV clamps.
- `midi_pitch`: PITCH-mode MIDI note entry (notes ≥0x30 stored as `0xb0` sentinel, velocity
  >0x60 sets accent, live CV uses unclamped MIDI pitch + pitch-bend path), save + playback;
  EEPROM byte-exact.
- `tap_write`: running tap-write — CLEAR in PATTERN WRITE while playing clears timing to rests
  and starts the metronome path (`FUN_08009180`); WRITE/NEXT taps are immediate note-start taps
  consuming the stored pitch sequence (held = sustained gate), metronome low/high notes and
  two-subdivision step positioning; START/STOP stores the tapped timing to EEPROM and stops;
  EEPROM byte-exact, 141 events.
- `usb_stall` / `usb_stall_in` / `usb_stall_out`: invalid EP0 request STALL rules — descriptor
  type >3 and SET_INTERFACE alt≠0 latch both EP0 stalls; reserved request types stall one
  direction (IN for bm 0xE0, OUT for bm 0x60); class requests to interface ≥2 or unconfigured
  stall both; vendor requests and unhandled standard table entries are NOPs; the stall latch
  persists across subsequent SETUPs. Trace adds `stall` events (1 IN, 2 OUT, 3 both) matching
  stock transitions exactly (20/40 units).
- `service_panel`: power-on FUNCTION+COPY panel test — all 23 LEDs lit, pressed keys stay lit
  while held and go dark on release, TEMPO low+high / all 7 GROUP bands / all 4 MODE bands arm
  the POWER-off blink countdown; cold-boot service trace support (`service panel` script
  directive) matches 15 events exactly.
- `service_tuning`: power-on FUNCTION+6 tuning tone — repeating A (90-unit cycle, gate off at
  phase 4/on at 9), DOWN/UP octave notes + LED 0x200/0x100, key 6 returns to A, ACCENT toggles
  repeat and clears the ACCENT LED, SLIDE does the ~22.5 ms gate-off delay then steady A with
  SLIDE LED; one-iteration LED lag and calibrated 7-unit scan phase; 22 events exact.
- `trig_gate`: TRIG sync input start/stop gate on PA10/EXTI10 — rising edge starts with FA,
  falling stops with All Notes Off + FC; snapshot line starts high; 17 events exact
  (TIMER2 input-capture clock stepping is the remaining TRIG piece).
- `trig_clock`: TRIG source 3 TIMER2 CH0 input-capture clock — first capture starts and plays
  step 0, each later capture ticks the sequencer (with legato note-off completion) and emits F8;
  68 events exact.
- `led_keys`: unmasked LED parity for FUNCTION page + selected pattern LED seeding —
  FUNCTION page always includes the selected slot LED and the key scan seeds the blink phase;
  2 LED events exact.
- `led_pitch`: unmasked PITCH/TIME page held-note LEDs for all white keys C..C' (fixed key ids
  4,6,8,9,11,13,15,16 and masks) plus page entry/exit; 35 events exact.
- `led_slot`: unmasked slot LED seeding/retention — pressing a pattern-select key seeds the
  blink phase and keeps the selected slot LED lit in normal mode; PITCH page shows held-note
  LEDs; 13 events exact.
- `led_blink` + `led_long`: edit-mode slot LED is a continuing blink seeded by key press
  (first toggle 520/584 units, then 600-unit half-period); 2 + events exact.
- `led_settings`: unmasked FUNCTION+CH channel page LED composition and release-time digit
  application (channel 12, SLIDE to in page, channel 17); 4 events exact.
- `led_sync`: unmasked sync settings page — steady `0x56ac03` LED word and immediate page
  open on BACK+WRITE/NEXT scan detection (no 75 ms delay); 1 event exact.
- LED shared-rule batch: playback seeds the selected-slot LED; pattern-slot change / WRITE/NEXT
  arm seeds it; PITCH WRITE/NEXT shows cursor LED + accent/slide; FUNCTION exits subpages on
  release; MIDI Continue resets blink; sync page flashes source/rate LEDs (~508 ms half-period).
  `play_pattern`, `play_long`, `play_up`, `edit_pitch`, `midi_key_start`, `midi_sync`,
  `trig_gate`, `trig_clock` now pass with `led_flash_mask 0` (fully unmasked LEDs).
- `led_long`: edit-mode slot LED is a continuing blink — first toggle 520 units after seeding,
  then 600-unit half-period; service mode ADC writes bypass normal mode/track updates; tempo
  low+high and group/mode sweep POWER blink countdown corrected.
- Global edit-blink phase: selected-slot LED blink is a free-running 600-unit half-period (first
  toggle 584 units after warm t0), paused during playback, with a separate slot-enabled flag
  seeded by slot/white-key/WRITE events; FUNCTION subpage exits redraw the normal LED 30 units
  later so it lands on the current blink phase.
- Internal-playback slot blink is a timed 570/600-unit schedule; STOP cancels edit blink and
  leaves the slot LED in its current phase; settings close forces the slot LED on, local
  START/STOP clears it, and FUNCTION is consumed while the channel page is open for the CH
  close combo. `midi_pitch`, `tap_write`, `settings_sync` now pass with `led_flash_mask 0`.
- Track-mode LED composition: slot/START LEDs are published in TRACK PLAY/WRITE too, and a
  valid track fixture seeds the initial slot LED; TRACK PLAY/WRITE slot/section/selection
  words and section-B timing match stock (both unmasked).
- Section keys when already in that section clear the selected-slot LED; switching sections
  keeps it. `panel_pitch` now passes fully unmasked.
- RAND (CLEAR+START/STOP in PATTERN WRITE): overwrites the selected pattern with a four-recipe
  random pattern; `tools/rand_smoke.mjs` covers it.
- `edit_ops`: slot blink timer restarts on normal-mode key activity with a non-zero slot; FUNCTION-page CPY/PST chord redraws the full 0x1db word. Now unmasked.
- `service_panel`: BACK/WRITE panel-test key masks and power-blink countdown sequence match; unmasked now.
- `settings_channel`: FUNCTION page only in PATTERN WRITE; FUNCTION+CH closes on the next key scan path; START closes settings on press. Unmasked now.
- `track_write` + `track_play`: track-mode selection/debounce, PITCH/transpose page, track-position
  FUNCTION page, CLEAR reset, STOP post-blink, track advance/section publish and section-B timing
  all match stock; both unmasked.

Status: **slices 1–48 done**; parity is **46/46 MATCH** (40 golden traces + `boot_init` + web
WASM smoke + browser engine smoke + ARM firmware smoke + SysEx round-trip). Boot/EEPROM init,
web/WASM + board-compatible engine adapter, the live `/emu/` switch, GD32 Δ HAL, ARM firmware
build, SysTick/ADC/I2C/USB device HAL, ARM smoke, `.syx` packaging and hardware bring-up docs are
complete. TD-3-MO descriptor selection is deferred (not needed for this unit). Physical-board
validation is the only remaining item: see `docs/DEVICE_BRINGUP.md`.

## Layout

```
base/include/td3.h     public API/types (core state, IO callbacks, EEPROM backend hooks)
base/app/              clean-room core: td3.c (UI/sequencer/storage/tracks/LED/MIDI), knobs.c,
                       pitch.c, usb.c, boot.c
base/device/           GD32F350 HAL: gd32.c (GPIO/I2C/LED/keys/CV/MIDI/ADC+DMA/SysTick),
                       gd32_usb.c (DWC2-style USBFS device)
firmware/              custom firmware entry, startup/linker
web/                   td3_web.c WASM shim, td3-engine.js board adapter, web/ui front panel,
                       web/audio worklet voice
site/                  landing page published by tools/publish_site.sh to gh-pages
tests/                 host parity runners + boot_init + panel_pitch
tools/                 parity.sh, trace_diff.mjs, web/engine/arm/syx smoke tests, td3fw.py,
                       publish_site.sh (builds + publishes the site/emu to gh-pages)
traces/                golden traces, scripts, EEPROM fixtures
docs/                  MAP.md (RE map/status), DEVICE_BRINGUP.md (hardware checklist)
docs/MAP.md    1.3.7 firmware address -> td3-base module map (the porting checklist)
traces/        golden traces from stock 1.3.7 (the parity oracle)
tools/         trace recorder / differ (parity tests)
```

## Parity workflow

1. Golden traces are recorded from **Behringer's unmodified 1.3.7 image** running on the Unicorn
   board model (`td3-re/emu/record_golden.mjs`) — see `traces/README.md`.
2. A scenario script drives the port (native host build or browser WASM build) and emits the same
   JSON shape (observables only: LED word, pitch CV, gate/accent/slide, MIDI bytes, EEPROM hash).
3. `tools/trace_diff.mjs expected.json actual.json` reports every mismatch. A slice is done when
   its scenarios match exactly.

## Hardware summary (from the RE; details in docs/MAP.md)

- GD32F350C8T6, Cortex-M4, 168 MHz, 64 KB flash (app at `0x08002800`), 8 KB SRAM.
- Panel: 24 keys (8 scan blocks × 3 cols, PB0–PB2 active low, row counter clocked by PA6),
  23-bit LED word (`0x20000398`) shifted out PB14 data / PB12 clk / PB13 latch,
  ADC IN0 TEMPO, IN1 TRACK/GROUP, IN2 MODE (continuous scan + DMA ch0 ring).
- Sound outputs: pitch CV = TIMER1 CH0 (`0x40000034`, 255 counts/semitone, C2 at 6120),
  gate = PB5, accent = PB3 (active low), slide = PA3.
- Storage: 64 KB I2C EEPROM bit-banged on PB10/PB11 (64 patterns at 0x0000–0x0FFF, 7 tracks at
  0x1000–0x16FF, Poly Chain 0x3000, settings 0x3080, calibration 0x3100/0x3180).
- MIDI: DIN MIDI OUT on USART0 (STAT0 0x1C, DATA 0x28): FA start, F8 clocks 24 ppqn, note on/off
  velocity 0x50 normal / 0x70 accent. USB MIDI device not modelled yet in the oracle.

## Credits / provenance

Firmware image © Music Tribe / Behringer; this project is an independent interoperability effort
and is not affiliated with Behringer. Reverse-engineering notes and the Unicorn board model live
in <https://github.com/garyburton/td3-re>. Unicorn.js is rebuilt with unicorn-engine PRs #2344 and
#2459. License: MPL-2.0 (see `LICENSE`).
