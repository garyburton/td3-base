#!/bin/sh
# Run the host parity scenarios against the golden traces.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
"$ROOT/build.sh" --host
status=0
"$ROOT/build/panel_pitch" "$ROOT/traces/boot_eeprom.bin" "$ROOT/build/panel_pitch.json"
node "$ROOT/tools/trace_diff.mjs" "$ROOT/traces/panel_pitch.json" "$ROOT/build/panel_pitch.json" || status=1
"$ROOT/build/play_pattern" "$ROOT/traces/boot_eeprom.bin" "$ROOT/build/play_pattern.json"
node "$ROOT/tools/trace_diff.mjs" "$ROOT/traces/play_pattern.json" "$ROOT/build/play_pattern.json" || status=1
for name in play_long play_up; do
  if [ -f "$ROOT/traces/$name.json" ]; then
    "$ROOT/build/play_long" "$ROOT/traces/boot_eeprom.bin" "$ROOT/build/$name.json" "$ROOT/traces/$name.phases"
    node "$ROOT/tools/trace_diff.mjs" "$ROOT/traces/$name.json" "$ROOT/build/$name.json" || status=1
  fi
done
for name in edit_pitch edit_ops tap_write play_transpose play_range track_write track_play settings_channel settings_sync settings_sync_select midi_notes midi_sysex midi_sync midi_key_start midi_cc midi_pitch usb_notes usb_sysex usb_pattern usb_enum usb_ep usb_ep2 usb_ep3 usb_ctrl usb_stall usb_stall_in usb_stall_out service_panel service_tuning trig_gate trig_clock led_keys led_pitch led_slot led_blink led_settings led_sync led_long; do
  if [ -f "$ROOT/traces/$name.json" ]; then
    "$ROOT/build/edit_run" "$ROOT/traces/boot_eeprom.bin" "$ROOT/traces/$name.script" "$ROOT/build/$name.json" "$ROOT/traces/$name.phases"
    node "$ROOT/tools/trace_diff.mjs" "$ROOT/traces/$name.json" "$ROOT/build/$name.json" || status=1
  fi
done
"$ROOT/build/boot_init" || status=1
"$ROOT/build.sh" --web >/dev/null
node "$ROOT/tools/web_smoke.mjs" || status=1
node "$ROOT/tools/engine_smoke.mjs" || status=1
node "$ROOT/tools/rand_smoke.mjs" || status=1
"$ROOT/build.sh" --arm >/dev/null
node "$ROOT/tools/arm_smoke.mjs" || status=1
python3 "$ROOT/tools/syx_smoke.py" || status=1
exit $status
