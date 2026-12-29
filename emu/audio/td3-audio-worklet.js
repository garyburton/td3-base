/**
 * TD3AudioWorklet — AudioWorkletProcessor for the TD-3 voice engine.
 *
 * Statically imports ./td3-voice.js, creates one TD3Voice at the AudioWorklet
 * global sampleRate, and renders mono output.
 *
 * Message protocol (this.port.postMessage / onmessage):
 *   { type: "params", data: { cutoff, resonance, envelope, decay, accent,
 *                              distortion, tone, level, volume, tune,
 *                              waveform, distortionOn } }
 *       → forwarded to voice.setParams(data)
 *   { type: "pins",   data: { cv, gate, accent, slide } }
 *       → forwarded to voice.setPins(data)
 *   { type: "reset" }
 *       → forwarded to voice.reset()
 *
 * Unknown messages are silently ignored.
 *
 * @module td3-audio-worklet
 */

import { TD3Voice } from './td3-voice.js';

class TD3AudioWorkletProcessor extends AudioWorkletProcessor {
  constructor(options) {
    super();
    this._voice = new TD3Voice(sampleRate);

    this.port.onmessage = (e) => {
      const msg = e.data;
      if (!msg || typeof msg !== 'object') return;
      switch (msg.type) {
        case 'params':
          this._voice.setParams(msg.data);
          break;
        case 'pins':
          this._voice.setPins(msg.data);
          break;
        case 'reset':
          this._voice.reset();
          break;
        // unknown types ignored
      }
    };
  }

  process(inputs, outputs, parameters) {
    const out = outputs[0];
    if (!out || !out[0]) return true;
    const ch = out[0];
    const n = ch.length;
    for (let i = 0; i < n; i++) {
      ch[i] = this._voice.processSample();
    }
    return true;
  }
}

registerProcessor('td3-audio-worklet', TD3AudioWorkletProcessor);
