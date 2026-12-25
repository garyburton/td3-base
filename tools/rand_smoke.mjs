import assert from 'node:assert/strict';
import { createEngine } from '../web/td3-engine.js';
const board = await createEngine();
board.adcChannels[0] = 1527; board.adcChannels[1] = 0x400; board.adcChannels[2] = 0x200; // PATTERN WRITE
board.runUnits(20);
const BASE = 32 * 0x40; // group ADC 0x400 -> pattern group block 32
const before = Array.from({length: 0x38}, (_, i) => board.eepromByte(BASE + i));
board.setKey(0, 1); board.setKey(1, 1);            // CLEAR + START/STOP
board.runUnits(200);
board.setKey(0, 0); board.setKey(1, 0);
const after = Array.from({length: 0x38}, (_, i) => board.eepromByte(BASE + i));
assert.notDeepEqual(after, before, 'RAND overwrites the selected pattern block');
const steps = after[0x32];
assert.ok(steps === 12 || steps === 16, 'RAND sets a valid step count');
const mask = after[0x34] | (after[0x35] << 8);
assert.ok(mask !== 0, 'RAND writes a note-start mask');
assert.ok(!board.midiTx.includes(0xfa), 'RAND does not start playback');
console.log('MATCH rand');
