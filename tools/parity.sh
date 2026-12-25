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
exit $status
