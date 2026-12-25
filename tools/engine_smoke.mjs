import assert from 'node:assert/strict';
import { createEngine } from '../web/td3-engine.js';

const board = await createEngine();
// Pattern Play at 101 BPM, group A.
board.adcChannels[0] = 1527;
board.adcChannels[1] = 0x400;
board.adcChannels[2] = 0x600;
board.setKey(1, 1);
board.runUnits(250);
assert.ok(board.midiTx.includes(0xfa), 'START emits FA through board.midiTx');
assert.ok((board.ledWord & 4) !== 0, 'START LED in board.ledWord');
board.setKey(1, 0);
board.midiTx.length = 0;
board.runUnits(400);
assert.ok(board.midiTx.includes(0xf8), 'running emits clocks');
assert.notEqual(board.timers[0x40000000].chcv[0], 0x20cf, 'CV timer reflects playback');
assert.equal(board.eepromByte(0x3080), 0xa5, 'boot defaults accessible');
assert.equal(board.runCycles(84000), true, 'runCycles API compatible');
console.log('MATCH engine');
