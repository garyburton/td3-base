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
| `boot_eeprom.bin/.json` | EEPROM contents after blank-EEPROM boot (defaults + 64 patterns) |
| `eeprom_panel.bin`, `eeprom_play.bin` | EEPROM after each scenario |

`play_pattern.json` is an **event trace**: `press_events` cover the 250-unit key hold,
`run_events` the 1400 units after release (offset by `press_units` when merged). The differ
compares one merged timeline: event order and values must match exactly; timestamps may differ
by `time_tolerance` units (LED edges by `led_time_tolerance`). This absorbs the stock key-scan /
display-refresh tick phase without weakening the sequence or values.

## Re-recording

```sh
cd /workspace/td3-re/emu && node record_golden.mjs /workspace/td3-base/traces
```
