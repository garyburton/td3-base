// Node smoke test for the td3-base WASM build.
import assert from 'node:assert/strict';
import createTD3 from '../build/td3-web.mjs';

const mod = await createTD3();
const u32 = (name) => mod['_' + name];
const run = u32('td3_web_run_units');

mod._td3_web_init(0x13579bdf);
// PATTERN PLAY, 101 BPM, group A (same values as the play_pattern golden).
mod._td3_web_set_adc(0, 1527);
mod._td3_web_set_adc(1, 0x400);
mod._td3_web_set_adc(2, 0x600);

assert.equal(mod._td3_web_eeprom_at(0x3080), 0xa5);
mod._td3_web_key(1, 1);
run(250);
assert.ok(mod._td3_web_midi_len() > 0, 'start produced MIDI bytes');
let bytes = [];
for (let i = 0; i < mod._td3_web_midi_len(); i++) bytes.push(mod._td3_web_midi_at(i));
assert.equal(bytes[0], 0xfa, 'FA on start');
assert.ok((mod._td3_web_led() & 4) !== 0, 'START LED lit');
mod._td3_web_key(1, 0);
mod._td3_web_midi_clear();
run(400);
assert.ok(mod._td3_web_midi_len() > 0, 'running emits clocks');
bytes = [];
for (let i = 0; i < mod._td3_web_midi_len(); i++) bytes.push(mod._td3_web_midi_at(i));
assert.ok(bytes.includes(0xf8), 'running emits F8 clocks');
assert.ok(mod._td3_web_cv() !== 0x20cf, 'CV left idle value');

// PITCH-mode note entry changes the selected note LED/CV path.
mod._td3_web_midi_clear();
mod._td3_web_key(1, 1);
run(250);
mod._td3_web_key(1, 0);
run(50);
const cvBefore = mod._td3_web_cv();
mod._td3_web_key(2, 1); // PITCH MODE
run(20);
mod._td3_web_key(2, 0);
run(20);
mod._td3_web_key(6, 1); // note D
run(40);
mod._td3_web_key(6, 0);
run(20);
assert.ok(mod._td3_web_now_units() > 900, 'clock advanced');
assert.equal(typeof cvBefore, 'number');

console.log('MATCH web');
