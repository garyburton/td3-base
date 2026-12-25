import fs from 'fs';
import { createRequire } from 'module';
import { TD3Board } from '/workspace/td3-re/emu/td3emu.mjs';
const require = createRequire(import.meta.url);
const MUnicorn = require('/workspace/td3-re/unicorn.js/dist/unicorn_arm.js');
const uc = await MUnicorn();
const fw = fs.readFileSync('/workspace/td3-base/build/td3-firmware.bin');
const b = new TD3Board(uc);
b.init(fw, { log: () => {}, eeprom: new Uint8Array(65536).fill(0xff) });
let ok = true;
for (let i = 0; i < 400; i++) {
  if (!b.runCycles(84000)) { console.log('FAULT', i, b.lastError, b.pc().toString(16)); ok = false; break; }
}
if (ok && b.eeprom[0x3080] !== 0xa5) { console.log('DIFF arm: eeprom defaults not written'); process.exit(1); }
if (ok && (b.ledWord >>> 0) === 0) { console.log('DIFF arm: LED word zero'); process.exit(1); }
if (ok && ((b.usb.get(0x50000018) ?? 0) >>> 0) !== 0xb8d0) { console.log('DIFF arm: USB GINTMSK not configured'); process.exit(1); }
if (ok) {
  // Drive the ADC knobs to PATTERN PLAY/101 BPM and press START through the HAL key matrix.
  b.adcChannels[0] = 1527; b.adcChannels[1] = 0x400; b.adcChannels[2] = 0x600;
  b.setKey(1, 1);
  for (let i = 0; i < 300; i++) {
    if (!b.runCycles(84000)) { console.log('DIFF arm: fault after key press', b.lastError); ok = false; break; }
  }
  if (ok && !(b.midiTx || []).includes(0xfa)) { console.log('DIFF arm: key matrix did not start MIDI FA'); ok = false; }
}
if (ok) console.log('MATCH arm');
process.exit(ok ? 0 : 1);
