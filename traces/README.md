# Golden traces (td3-base parity oracle)

Recorded from Behringer TD-3 firmware 1.3.7 (official image, unmodified) running on the
Unicorn board model in `td3-re/emu/record_golden.mjs`.

Each trace is a JSON file of observable outputs (no internal RAM addresses), so the clean-room
C port can be compared against it directly:

- `led` — 23-bit LED word decoded from the shift register pins (PB14 data, PB12 clk, PB13 latch)
- `cv` — pitch CV compare value written to TIMER1 CH0 (`0x40000034`); 255 counts/semitone, C2 at 6120
- `gate` — PB5 (1 = note sounding)
- `accent` — PB3 inverted (1 = accented note; the pin is active low)
- `slide` — PA3 (1 = slide/portamento)
- `midi` — bytes sent on USART0 (DIN MIDI OUT)
- `eeprom` — sha256 of the whole 64 KB EEPROM; images saved as `*.bin`

Time unit: 1 unit = 84000 core cycles at 168 MHz = **0.5 ms** (2 units/ms); timestamps in `u`.

`led_flash_mask` lists LED bits that flash with the beat (here `0x400000`, the selected
pattern's LED) and are masked out by `tools/trace_diff.mjs`; all other bits must match exactly.

| file | what |
|---|---|
| `panel_pitch.json` | PATTERN WRITE panel script: PITCH MODE note entry, DOWN/UP octave modifiers, TIME MODE, WRITE/NEXT, ACCENT/UP/DOWN, FUNCTION, ACCENT/SLIDE section |
| `play_pattern.json` | PATTERN PLAY: START/STOP held 250 units, then 1400 units of playback: CV/gate/accent/slide/LED edges and MIDI OUT bytes |
| `play_long.json` | PATTERN PLAY block 0 (16 steps straight, 2 bars): notes, ties, rests, slides + descending glide, accented note, pattern wrap, 6150 units |
| `play_up.json` | PATTERN PLAY block 16 (16 steps straight, 13 notes): accents, slides + descending and **ascending** glide, 2600 units |
| `edit_pitch.json` | scripted PATTERN WRITE edit: pitch entry/audition, WRITE/NEXT preview + accent/slide toggles, START save, playback with edited glide; 5770 units |
| `edit_ops.json` | scripted storage ops: FUNCTION+CPY/PST between slots, section B select, hold-pattern+CLEAR; verifies EEPROM via initial/final hashes (LED events masked) |
| `tap_write.json` | running PATTERN WRITE tap-write: CLEAR wipes timing + starts metronome, WRITE/NEXT short/long taps set notes, START/STOP saves timing + stops; 143 events, EEPROM byte-exact |
| `usb_stall.json` | invalid GET_DESCRIPTOR type 4 stalls EP0 both ways; stall latch persists while GET_INTERFACE replies and vendor/SET_DESCRIPTOR are ignored |
| `usb_stall_in.json` | reserved IN request stalls IN only (1), then class request to interface 2 ORs both stalls (3); endpoint-recipient request ignored |
| `usb_stall_out.json` | reserved OUT request stalls OUT only (2), then SET_INTERFACE alt1 ORs both (3); class request interface 0 accepted |
| `service_panel.json` | cold-boot FUNCTION+COPY panel test: key LED clear-on-release plus TEMPO/GROUP/MODE sweep POWER blink countdown; 15 events exact |
| `service_tuning.json` | cold-boot FUNCTION+6 tuning tone: A repeat gate cycle, DOWN/UP/6 octave and note keys, ACCENT repeat toggle, SLIDE steady-tone delay; 22 events exact |
| `trig_gate.json` | TRIG source 3 PA10 start/stop gate: rising FA, falling CC123+FC; 17 events exact |
| `trig_clock.json` | TRIG source 3 TIMER2 CH0 capture clock: first capture starts pattern, subsequent captures emit F8 + sequencer ticks; 68 events exact |
| `led_keys.json` | unmasked LED parity: FUNCTION page includes selected pattern slot LED, key scan seeds pattern LED blink phase; 2 events exact |
| `led_pitch.json` | unmasked LED parity: PITCH/TIME page entry/exit and held white-key note LEDs (all 8 keys); 35 events exact |
| `led_slot.json` | unmasked LED parity: pattern-select key seeds slot LED blink phase and retains slot LED; PITCH held-note LEDs; 13 events exact |
| `led_blink.json` | unmasked LED parity: edit-mode slot LED blink seeding/toggle; 2 events exact |
| `led_settings.json` | unmasked LED parity: FUNCTION+CH out/in channel page words and release-time digit updates; 4 events exact |
| `led_sync.json` | unmasked LED parity: sync settings page steady 0x56ac03 and immediate BACK+WRITE/NEXT page open; 1 event exact |
| `led_long.json` | unmasked LED parity: edit slot LED continuing blink (first toggle 520 units, then 600-unit half-period); 4 events exact |
| `track_write.json` | scripted TRACK WRITE: track entry append (WRITE/NEXT), transpose/position, DEL/INS with EEPROM rewrite, playback/stop; 293 events, EEPROM byte-exact |
| `track_play.json` | scripted TRACK PLAY: 5-entry track chaining (slide/glide, ties, transpositions, track wrap), START/STOP; 642 events, EEPROM byte-exact |
| `settings_channel.json` | scripted FUNCTION+CH channel pages: out channel 12 -> 15, in channel 17 (omni), EEPROM `0x3081/0x3082`, playback with MIDI OUT on channel 15 and STOP CC123 on channel 1; 51/51 non-LED events exact, EEPROM byte-exact (LED masked) |
| `settings_sync.json` | scripted BACK+WRITE/NEXT sync page: source/rate selects, 3 s timeout close, then pattern select + playback; 46/46 non-LED events exact (LED masked) |
| `settings_sync_select.json` | scripted sync page source/rate EEPROM writes (`0x308A/B`) ending on USB / 48PPQ; EEPROM-exact (LED masked) |
| `midi_notes.json` | DIN MIDI notes: velocity/accent threshold (`>0x60`), 44-unit gate hold-off after note-off, channel filter (in=2), omni (in=16), vel-0 note-off, soft-thru echo; 66/66 events exact, EEPROM byte-exact |
| `midi_sysex.json` | DIN SysEx writes `0x1B` source=MIDI, `0x1A` rate=48PPQ, `0x0E` out=11/in=omni and `0x75` read-all echo suppression; 20/20 events exact, EEPROM byte-exact |
| `midi_sync.json` | external MIDI clock (source=MIDI): FA + F8 clocks, FC stop, FB continue + clocks; 65/65 non-LED events exact (LED masked) |
| `midi_key_start.json` | clock source MIDI + local START key prior to F8 clocks (4-clock pre-roll); 34/34 non-LED events exact (LED masked) |
| `usb_notes.json` | USB-MIDI notes/off via class RX ring, live voice + USB→DIN forwarding; 20/20 events exact |
| `usb_sysex.json` | USB settings writes `1B`/`1A`/`0E` with ACK streams + forwarding, `75` → `76` settings reply; 96/96 events exact |
| `usb_pattern.json` | USB pattern reads `77` → `78` replies, pattern write `78` sanitizer + ACK, read-back + EEPROM write-back; 508/508 events exact |
| `usb_enum.json` | host enumeration through DWC2-style USB controller + stock USB stack: device/config/string descriptors, SET_ADDRESS, SET_CONFIGURATION, GET_CONFIGURATION; 187/187 bytes exact (EP1 IN/EP2 OUT configured) |
| `usb_ep.json` | USB MIDI end to end through controller endpoints: EP2 OUT notes + DIN soft-thru, EP2 OUT `0x1B` request + EP1 IN 16-byte ACK packet stream; 224/224 events exact |
| `usb_ep2.json` | large USB-only replies through controller endpoints: EP2 OUT `0x77` → EP1 IN 164-byte reply and EP2 OUT `0x75` → EP1 IN 28-byte reply (64-byte chunking/busy-flag handshake); 379/379 events exact |
| `usb_ep3.json` | `0x78` pattern write and `0x77` read-back through real EP2 OUT/EP1 IN (≤64-byte OUT chunks); ACK + 164-byte reply + EEPROM exact; 367/367 events |
| `usb_ctrl.json` | EP0 class-control: interface-recipient GET_DESCRIPTOR `0x21`/other 58-byte blobs, GET_INTERFACE alt byte, SET_INTERFACE alt0; 305/305 events exact |
| `midi_cc.json` | DIN CC/pitch-bend/program/aftertouch echo incl. 2-byte stale-data padding; pitch-bend ±0x1FE around note base CV with clamps; 66/66 events exact |
| `midi_pitch.json` | PITCH-mode MIDI note entry: `0xb0` sentinel for notes ≥0x30, velocity accent, live CV; save + playback; 68/68 events, EEPROM exact |
| `edit_pitch.script`, `edit_ops.script`, `track_*.script`, `settings_*.script` | key/adc scripts shared by `emu/record_edit.mjs` and `tests/edit_run.c` |
| `play_long.phases`, `play_up.phases`, `edit_*.phases`, `track_*.phases`, `settings_*.phases` | trace config for the runner: phase hints plus scenario/eeprom/script/mask/tolerances |
| `play_transpose.json` | PITCH MODE + key held during PATTERN PLAY; transposition applies at pattern loop restart (MIDI/CV exact) |
| `play_range.json` | held PATTERN keys while playing select an inclusive pattern range applied at the next pattern boundary; MIDI/CV exact |
| `boot_eeprom.bin/.json` | EEPROM contents after blank-EEPROM boot (defaults + 64 patterns) |
| `eeprom_panel.bin`, `eeprom_play.bin`, `eeprom_long.bin`, `eeprom_up.bin` | EEPROM after each scenario |
| `track_fixture.bin` | EEPROM fixture for track traces (blocks 1/2/3/11 + track 0 = 5 entries) |
| `eeprom_track_write.bin`, `eeprom_track_play.bin` | EEPROM after each track scenario |
| `eeprom_settings_channel.bin`, `eeprom_settings_sync.bin`, `eeprom_settings_sync_select.bin` | EEPROM after each settings scenario |
| `eeprom_midi_notes.bin`, `eeprom_midi_sysex.bin`, `eeprom_midi_sync.bin`, `eeprom_midi_key_start.bin`, `eeprom_midi_cc.bin`, `eeprom_midi_pitch.bin` | EEPROM after each MIDI scenario |
| `eeprom_usb_notes.bin`, `eeprom_usb_sysex.bin`, `eeprom_usb_pattern.bin`, `eeprom_usb_enum.bin`, `eeprom_usb_ep.bin`, `eeprom_usb_ep2.bin`, `eeprom_usb_ep3.bin`, `eeprom_usb_ctrl.bin` | EEPROM after each USB scenario |

Event traces (`play_pattern`, `play_long`, `play_up`): `press_events` cover the 250-unit key
hold, `run_events` the units after release (offset by `press_units` when merged). The differ
compares one merged timeline: event order and values must match exactly (plus `cv_value_tolerance`
if non-zero; 0 on the extended traces, where glide samples are bit-exact), timestamps within
`time_tolerance` units (`led_time_tolerance` for LED edges). LED events whose masked value did
not change (pure flashing-bit toggles) are ignored. This absorbs the stock key-scan /
display-refresh tick phase without weakening the sequence or values.

The `.phases` files carry `scan_phase_cycles` (within-bin hint, calibrated so the first glide
sample tick count matches stock) and `timer14_phase_cycles` (0: 84,000 = 5 × 16,800) so the port's
5 ms scan tick and 100 µs glide tick line up with the trace reference point. Track traces also
carry `f8_delay_cycles 6720`: the stock main loop drains MIDI clock bytes slightly after the
TIMER13 tick, so the port schedules F8 emission at tick + 6720 cycles to keep clock bytes in the
same trace units as stock (calibrated on `track_play`; `track_write` is unaffected but uses the
same value). The scan hint for track traces (677,040 cycles = 8.06 units) absorbs the stock
emulator's 20,000-cycle interrupt-service quantization relative to the 5 ms scan grid; the stock
scan tick phase itself is ~8.25 units.

## Re-recording

```sh
cd /workspace/td3-re/emu
node record_golden.mjs /workspace/td3-base/traces   # panel_pitch + play_pattern + EEPROMs
node record_long.mjs /workspace/td3-base/traces     # play_long (block 0)
node record_up.mjs /workspace/td3-base/traces       # play_up (block 16)
node record_edit.mjs /workspace/td3-base/traces edit_pitch   # scripted edit trace
node record_edit.mjs /workspace/td3-base/traces edit_ops     # scripted storage trace
node record_edit.mjs /workspace/td3-base/traces track_write  # TRACK WRITE trace
node record_edit.mjs /workspace/td3-base/traces track_play   # TRACK PLAY trace
```
LED parity is unmasked (`led_flash_mask: "0x0"`) for all panel/edit/track/settings_channel/
settings_sync/service traces; the remaining masks on some `midi_*`/`usb_*`/`service_tuning` and
`settings_sync_select` traces are trace-level masks only (their event/CV/MIDI/EEPROM data is
exact). Edit traces verify EEPROM hashes, CV/gate/accent/slide and MIDI streams alongside LED
events.
After recording an event trace with glide segments, verify the within-bin `scan_phase_cycles`
hint (recorder defaults to bin+0.17 units; the calibrated values are 8.17 for `play_long` and
4.20 for `play_up`) by checking that the first glide CV sample's tick count matches stock; then
update the hint in both `.json` and `.phases`.
