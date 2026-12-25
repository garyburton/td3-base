/**
 * Node smoke tests for the AudioWorklet and engine modules.
 *
 * Verifies that the modules parse, import, and expose the expected API
 * surface.  Full AudioWorklet / AudioContext integration can only be
 * tested in a real browser.
 *
 * Run:  node web/audio/test/worklet.test.mjs
 *       node --check web/audio/td3-audio-worklet.js
 *       node --check web/audio/td3-audio-engine.js
 */

// ---------------------------------------------------------------------------
// Stub AudioWorklet globals for Node
// ---------------------------------------------------------------------------
if (typeof globalThis.AudioWorkletProcessor === 'undefined') {
  globalThis.AudioWorkletProcessor = class AudioWorkletProcessor {
    constructor() { this.port = { onmessage: null, postMessage() {} }; }
  };
}
if (typeof globalThis.registerProcessor === 'undefined') {
  globalThis.registerProcessor = (name, ctor) => {
    globalThis.__registeredProcessors = globalThis.__registeredProcessors || {};
    globalThis.__registeredProcessors[name] = ctor;
  };
}
// sampleRate is a global in the AudioWorklet scope
if (typeof globalThis.sampleRate === 'undefined') {
  globalThis.sampleRate = 44100;
}

import { strict as assert } from 'node:assert';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const AUDIO_DIR = path.resolve(__dirname, '..');

let exitCode = 0;
function ok(cond, msg) {
  if (!cond) { console.error('  FAIL:', msg); exitCode = 1; }
  else { console.log('  ok'); }
}

// ===========================================================================
// 1. Worklet module parses and registers the processor
// ===========================================================================

console.log('\n--- Worklet module imports and registers processor');
const workletMod = await import('../td3-audio-worklet.js');
const processors = globalThis.__registeredProcessors || {};
ok('td3-audio-worklet' in processors,
   'registerProcessor("td3-audio-worklet", ...) was called');

const ProcCtor = processors['td3-audio-worklet'];
ok(typeof ProcCtor === 'function', 'processor constructor is a function');

// Instantiate and verify basic shape
const instance = new ProcCtor();
ok(typeof instance.process === 'function', 'processor has process() method');
ok(instance.port !== undefined, 'processor has port');
ok(typeof instance.port.postMessage === 'function', 'port has postMessage');

// ===========================================================================
// 2. Worklet processor wraps TD3Voice correctly
// ===========================================================================

console.log('\n--- Worklet processor wraps TD3Voice');
// Send params via port message
instance.port.onmessage({ data: { type: 'params', data: { cutoff: 0.3, resonance: 0.7 } } });
// Send pins via port message
instance.port.onmessage({ data: { type: 'pins', data: { cv: 6120, gate: 1, accent: 0, slide: 0 } } });

// Process a buffer
const outputs = [[new Float32Array(128)]];
const result = instance.process([], outputs, {});
ok(result === true, 'process() returns true');

// Samples should be finite
for (let i = 0; i < 128; i++) {
  ok(isFinite(outputs[0][0][i]) && !isNaN(outputs[0][0][i]),
     `output sample ${i} is finite`);
}

// ===========================================================================
// 3. Unknown messages are ignored (no throw)
// ===========================================================================

console.log('\n--- Unknown messages are silently ignored');
instance.port.onmessage({ data: { type: 'unknown', data: {} } });
instance.port.onmessage({ data: null });
instance.port.onmessage({ data: 'string' });
instance.port.onmessage({});
console.log('  ok (no throw)');

// ===========================================================================
// 4. Reset message works
// ===========================================================================

console.log('\n--- Reset message works');
instance.port.onmessage({ data: { type: 'reset' } });
const outputs2 = [[new Float32Array(64)]];
instance.process([], outputs2, {});
for (let i = 0; i < 64; i++) {
  ok(isFinite(outputs2[0][0][i]) && !isNaN(outputs2[0][0][i]),
     `post-reset sample ${i} is finite`);
}

// ===========================================================================
// 5. Engine module parses and exports createTD3Audio
// ===========================================================================

console.log('\n--- Engine module exports');
const engineMod = await import('../td3-audio-engine.js');
ok(typeof engineMod.createTD3Audio === 'function',
   'createTD3Audio is exported');

// ===========================================================================
// 6. Engine analyser getter works in stubbed worklet mode
// ===========================================================================

console.log('\n--- Engine exposes analyser correctly in worklet mode');

// Stub minimal AudioContext + AudioWorkletNode + addModule for Node
class StubAnalyser {
  constructor() { this.fftSize = 2048; this._buf = new Float32Array(2048); }
  getFloatTimeDomainData(buf) {
    for (let i = 0; i < buf.length; i++) buf[i] = this._buf[i] || 0;
  }
  connect() {}
  disconnect() {}
}
function stubParam(v) {
  return {
    value: v || 0,
    setTargetAtTime() {},
    setValueAtTime() {},
    cancelScheduledValues() {},
    linearRampToValueAtTime() {},
  };
}
class StubAudioNode {
  constructor() {
    this.gain = stubParam();
    this.frequency = stubParam();
    this.Q = stubParam();
    this.detune = stubParam();
    this.type = 'sawtooth';
  }
  get curve() { return null; }
  set curve(v) {}
  connect() {}
  disconnect() {}
  start() {}
  stop() {}
}
const stubbedCtx = {
  audioWorklet: {
    addModule() { return Promise.resolve(); },
  },
  destination: new StubAudioNode(),
  createAnalyser() { return new StubAnalyser(); },
  createOscillator() { return new StubAudioNode(); },
  createGain() { return new StubAudioNode(); },
  createWaveShaper() { return new StubAudioNode(); },
  createBiquadFilter() { return new StubAudioNode(); },
  resume() { return Promise.resolve(); },
  get currentTime() { return 0; },
};
globalThis.AudioWorkletNode = class AudioWorkletNode extends StubAudioNode {
  constructor(ctx, name) {
    super();
    this.port = { postMessage() {}, onmessage: null };
  }
};

const eng = await engineMod.createTD3Audio({
  assetBase: './',
  audioContext: stubbedCtx,
});

ok(eng.kind === 'worklet', `engine kind is "worklet" (got "${eng.kind}")`);
ok(eng.analyser !== undefined && eng.analyser !== null,
   'engine.analyser is defined in worklet mode');
ok(typeof eng.analyser.fftSize === 'number',
   `engine.analyser.fftSize = ${eng.analyser.fftSize}`);
ok(typeof eng.rms === 'function', 'engine.rms is a function');
// rms() should return 0 on a silent analyser (no crash)
const r = eng.rms();
ok(typeof r === 'number' && isFinite(r) && r >= 0,
   `engine.rms() returns valid number (${r.toExponential(3)})`);

// Verify the same with a non-zero buffer (simulate signal)
eng.analyser._buf[0] = 0.5;
eng.analyser._buf[1] = -0.3;
const r2 = eng.rms();
ok(r2 > 0, `engine.rms() > 0 when signal present (${r2.toFixed(6)})`);

// Restore
delete globalThis.AudioWorkletNode;

// ===========================================================================
// 7. node --check all browser files for syntax errors
// ===========================================================================

console.log('\n--- Syntax check (node --check)');
const filesToCheck = [
  'td3-audio-worklet.js',
  'td3-audio-engine.js',
];
for (const f of filesToCheck) {
  const fullPath = path.join(AUDIO_DIR, f);
  try {
    const { execSync } = await import('node:child_process');
    execSync(`node --check "${fullPath}"`, { stdio: 'pipe' });
    console.log(`  ok  ${f} (--check)`);
  } catch (e) {
    console.error(`  FAIL ${f}: ${e.message}`);
    exitCode = 1;
  }
}

// ===========================================================================
// 8. TD3Voice import chain works from the worklet
// ===========================================================================

console.log('\n--- TD3Voice import chain works');
const { TD3Voice } = await import('../td3-voice.js');
ok(typeof TD3Voice === 'function', 'TD3Voice class available');
const voice = new TD3Voice(44100);
voice.setParams({ cutoff: 0.5, resonance: 0.3 });
voice.setPins({ cv: 6120, gate: 1 });
const s = voice.processSample();
ok(isFinite(s) && !isNaN(s), 'voice produces valid sample');

// ===========================================================================
// Summary
// ===========================================================================

console.log(`\n${'='.repeat(50)}`);
if (exitCode) {
  console.log(`WORKLET TESTS FAILED (exit code ${exitCode})`);
} else {
  console.log('ALL WORKLET TESTS PASSED');
}
process.exit(exitCode);
