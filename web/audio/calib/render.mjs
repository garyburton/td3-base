#!/usr/bin/env node
// Render TD-3 voice calibration scenarios with the current DSP core.
// Usage: node render.mjs [--out DIR] [--rate 48000]
// Writes 16-bit mono WAVs named <scenario>.wav to DIR (default ./out).

import { TD3Voice } from "../td3-voice.js";
import fs from "node:fs";
import path from "node:path";

const args = process.argv.slice(2);
let OUT = path.join(path.dirname(new URL(import.meta.url).pathname), "out");
let RATE = 48000;
for (let i = 0; i < args.length; i++) {
  if (args[i] === "--out") OUT = args[++i];
  else if (args[i] === "--rate") RATE = Number(args[++i]);
}
fs.mkdirSync(OUT, { recursive: true });

// CV for an arbitrary frequency: semis = 12*log2(f/65.406), cv = 6120 + 255*semis
export const cvForHz = (hz) => 6120 + 255 * 12 * Math.log2(hz / 65.406);
const CV_D3 = cvForHz(146.83); // D3, the note seen in the Mr Card pattern
const CV_136 = cvForHz(136.3); // the held note in the loopop resonance demo (~C#3 flat)

const base = { cutoff: 0.5, resonance: 0.5, envelope: 0.5, decay: 0.5, accent: 0.5,
  distortion: 0.5, tone: 0.5, level: 0.8, volume: 0.8, tune: 0.5, waveform: 0, distortionOn: 0 };

// Scenario shape: { name, dur, params, sweeps: {knob:[from,to,t0,t1]}, pins: fn(t)=>{cv,gate,accent,slide} }
export function builtinScenarios() {
  const held = (name, over, dur = 3.0) => ({
    name, dur,
    params: { ...base, ...over },
    pins: () => ({ cv: CV_136, gate: 1, accent: 0, slide: 0 }),
  });
  return [
    held("held_c1_r1_e0", { cutoff: 1, resonance: 1, envelope: 0 }),
    held("held_c1_r1_e05", { cutoff: 1, resonance: 1, envelope: 0.5 }),
    held("held_c07_r1_e0", { cutoff: 0.7, resonance: 1, envelope: 0 }),
    held("held_c085_r1_e0", { cutoff: 0.85, resonance: 1, envelope: 0 }),
    held("held_c1_r05_e0", { cutoff: 1, resonance: 0.5, envelope: 0 }),
    held("held_c1_r0_e0", { cutoff: 1, resonance: 0, envelope: 0 }),
    held("held_c05_r05_e05", { cutoff: 0.5, resonance: 0.5, envelope: 0.5 }),
    held("held_c0_r05_e0", { cutoff: 0, resonance: 0.5, envelope: 0 }),
    // envelope-knob depth scenarios (cutoff low, res mid, decay 0.3): env 0 vs 1
    held("held_c035_r05_e0_d03", { cutoff: 0.35, resonance: 0.5, envelope: 0, decay: 0.3 }),
    held("held_c035_r05_e1_d03", { cutoff: 0.35, resonance: 0.5, envelope: 1, decay: 0.3 }),
    {
      name: "held_c035_r05_e1_d03_acc", dur: 3.0,
      params: { ...base, cutoff: 0.35, resonance: 0.5, envelope: 1, decay: 0.3 },
      pins: () => ({ cv: CV_136, gate: 1, accent: 1, slide: 0 }),
    },
    {
      // slide glide timing: D3 held, then a legato slide up to C4 at t = 0.4 s
      name: "slide_glide", dur: 1.2,
      params: { ...base, cutoff: 0.55, resonance: 0.4, envelope: 0.4, decay: 0.5 },
      pins: (t) => (t < 0.4
        ? { cv: CV_D3, gate: 1, accent: 0, slide: 0 }
        : { cv: cvForHz(261.63), gate: 1, accent: 0, slide: 1 }),
    },
    {
      name: "sweep_cutoff", dur: 6.5,
      params: { ...base, resonance: 0.3, envelope: 0 },
      sweeps: { cutoff: [0, 1, 0.5, 4.5] },
      pins: () => ({ cv: CV_D3, gate: 1, accent: 0, slide: 0 }),
    },
    {
      name: "sweep_res", dur: 6.5,
      params: { ...base, cutoff: 0.6, envelope: 0 },
      sweeps: { resonance: [0, 1, 0.5, 4.5] },
      pins: () => ({ cv: CV_D3, gate: 1, accent: 0, slide: 0 }),
    },
    {
      name: "sweep_env", dur: 6.5,
      params: { ...base, cutoff: 0.4, resonance: 0.5 },
      sweeps: { envelope: [0, 1, 0.5, 4.5] },
      pins: () => ({ cv: CV_D3, gate: 1, accent: 0, slide: 0 }),
    },
    // 16-step, 0.1339 s gate pulses at D3 with accents on steps 3 and 11 (pattern-like)
    ...[0.05, 0.5, 1.0].map((cut, i) => ({
      name: ["pulse_16_d3_low", "pulse_16_d3_mid", "pulse_16_d3_high"][i], dur: 4.5,
      params: { ...base, cutoff: cut, resonance: 0.5, envelope: 0.5 },
      pins: (t) => {
        const step = Math.floor(t / 0.1339) % 16;
        const ph = (t / 0.1339) % 1;
        return { cv: CV_D3, gate: ph < 0.95 ? 1 : 0, accent: (step === 3 || step === 11) ? 1 : 0, slide: 0 };
      },
    })),
  ];
}

export function renderScenario(sc, rate = 48000) {
  const v = new TD3Voice(rate);
  v.setParams(sc.params || base);
  const n = Math.round(sc.dur * rate);
  const out = new Float32Array(n);
  const ctrlEvery = Math.round(rate / 100); // 100 Hz control updates
  const sweeps = sc.sweeps || {};
  for (let i = 0; i < n; i++) {
    if (i % ctrlEvery === 0) {
      const t = i / rate;
      const p = { ...(sc.params || base) };
      for (const [k, [from, to, t0, t1]] of Object.entries(sweeps)) {
        const x = Math.min(1, Math.max(0, (t - t0) / (t1 - t0)));
        p[k] = from + (to - from) * x;
      }
      v.setParams(p);
      if (sc.pins) v.setPins(sc.pins(t));
    }
    out[i] = v.processSample();
  }
  return out;
}

export function writeWav(file, floats, rate = 48000) {
  const n = floats.length;
  const buf = Buffer.alloc(44 + n * 2);
  buf.write("RIFF", 0); buf.writeUInt32LE(36 + n * 2, 4); buf.write("WAVEfmt ", 8);
  buf.writeUInt32LE(16, 16); buf.writeUInt16LE(1, 20); buf.writeUInt16LE(1, 22);
  buf.writeUInt32LE(rate, 24); buf.writeUInt32LE(rate * 2, 28); buf.writeUInt16LE(2, 32); buf.writeUInt16LE(16, 34);
  buf.write("data", 36); buf.writeUInt32LE(n * 2, 40);
  for (let i = 0; i < n; i++) {
    const s = Math.max(-1, Math.min(1, floats[i]));
    buf.writeInt16LE(Math.round(s < 0 ? s * 0x8000 : s * 0x7fff), 44 + i * 2);
  }
  fs.writeFileSync(file, buf);
}

// Run when invoked directly
if (import.meta.url === `file://${process.argv[1]}` || process.argv[1].endsWith("render.mjs")) {
  for (const sc of builtinScenarios()) {
    const samples = renderScenario(sc, RATE);
    const f = path.join(OUT, sc.name + ".wav");
    writeWav(f, samples, RATE);
    let peak = 0, sum = 0;
    for (const x of samples) { peak = Math.max(peak, Math.abs(x)); sum += x * x; }
    console.log(`${sc.name}: ${sc.dur}s rms=${Math.sqrt(sum / samples.length).toFixed(4)} peak=${peak.toFixed(3)} -> ${f}`);
  }
}
