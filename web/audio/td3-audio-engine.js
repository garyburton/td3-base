/**
 * TD3AudioEngine — Main-thread audio engine for the TD-3 emulator.
 *
 * Creates an AudioContext, loads the AudioWorklet module, and builds a
 * TD3Voice → AnalyserNode → destination chain.  Falls back to a plain
 * WebAudio-node graph if AudioWorklet / addModule is unavailable.
 *
 * Usage:
 *   import { createTD3Audio } from './td3-audio-engine.js';
 *
 *   const engine = await createTD3Audio({ assetBase: '../' });
 *   // engine.kind        "worklet" | "fallback"
 *   // engine.ctx         AudioContext
 *   // engine.node        AudioWorkletNode or osc (fallback root)
 *   // engine.analyser    AnalyserNode (fftSize 2048, on master output)
 *   // engine.rms()       RMS from analyser
 *   // engine.setParams(p) — forward to voice
 *   // engine.setPins(p)   — forward to voice
 *   // engine.resume()    — resume AudioContext (autoplay gesture)
 *
 * No DOM / window access at module top level.
 *
 * @module td3-audio-engine
 */

// ---------------------------------------------------------------------------
// Fallback engine — plain WebAudio node graph (no worklet)
// ---------------------------------------------------------------------------

function buildFallback(ctx) {
  const osc = ctx.createOscillator();
  osc.type = 'sawtooth';
  osc.frequency.value = 65.4;

  const pre = ctx.createGain();
  const shaper = ctx.createWaveShaper();
  shaper.oversample = '2x';

  const toneFilter = ctx.createBiquadFilter();
  toneFilter.type = 'highshelf';
  toneFilter.frequency.value = 400;

  const filt = ctx.createBiquadFilter();
  filt.type = 'lowpass';
  filt.Q.value = 10;
  filt.frequency.value = 700;

  const vca = ctx.createGain();
  vca.gain.value = 0.0001;

  const master = ctx.createGain();
  master.gain.value = 0.0001;

  const analyser = ctx.createAnalyser();
  analyser.fftSize = 2048;

  osc.connect(pre);
  pre.connect(shaper);
  shaper.connect(toneFilter);
  toneFilter.connect(filt);
  filt.connect(vca);
  vca.connect(master);
  master.connect(analyser);
  analyser.connect(ctx.destination);

  osc.start();

  // Internal parameter cache
  const params = {
    cutoff: 0.5, resonance: 0.5, envelope: 0.5, decay: 0.5,
    accent: 0.5, distortion: 0, tone: 0.5, level: 0.7, volume: 0.7,
    tune: 0.5, waveform: 0, distortionOn: 0,
  };

  let prevGate = 0;

  const engine = {
    ctx,
    node: osc,
    analyser,
    kind: 'fallback',

    setParams(p) {
      if (!p || typeof p !== 'object') return;
      for (const k of Object.keys(params)) {
        if (k in p) params[k] = Math.min(1, Math.max(0, +p[k]));
      }

      const t = ctx.currentTime;

      // Waveform switch
      const wave = params.waveform >= 0.5 ? 'square' : 'sawtooth';
      if (engine._lastWave !== wave) {
        osc.type = wave;
        engine._lastWave = wave;
      }

      // Tune detune
      const tuneCents = (params.tune - 0.5) * 100;
      osc.detune.setTargetAtTime(tuneCents, t, 0.01);

      // Level
      pre.gain.setTargetAtTime(0.15 + 0.85 * params.level, t, 0.02);

      // Tone high-shelf
      toneFilter.gain.setTargetAtTime((params.tone - 0.5) * 24, t, 0.02);

      // Filter Q (resonance)
      filt.Q.setTargetAtTime(24 * params.resonance, t, 0.02);

      // Filter cutoff (memoized to reduce setTargetAtTime calls)
      const cut = 100 * Math.pow(60, params.cutoff);
      if (engine._lastCut !== cut) {
        engine._lastCut = cut;
        filt.frequency.setTargetAtTime(cut, t, 0.03);
      }

      // Master volume
      master.gain.setTargetAtTime(params.volume, t, 0.04);

      // Distortion waveshaper
      const distOn = params.distortionOn >= 0.5;
      const dist = params.distortion;
      const driveKey = distOn ? dist.toFixed(3) : 'off';
      if (engine._lastDriveKey !== driveKey) {
        engine._lastDriveKey = driveKey;
        if (distOn && dist > 0.005) {
          shaper.curve = makeTanhCurve(1 + 25 * dist);
        } else {
          shaper.curve = null;
        }
      }
    },

    setPins(pins) {
      if (!pins || typeof pins !== 'object') return;

      const cv = ('cv' in pins) ? Math.min(65535, Math.max(0, +pins.cv)) : 6120;
      const gate = ('gate' in pins) ? (+pins.gate ? 1 : 0) : 0;
      const accentPin = ('accent' in pins) ? (+pins.accent ? 1 : 0) : 0;
      const slide = ('slide' in pins) ? (+pins.slide ? 1 : 0) : 0;

      const t = ctx.currentTime;
      const semis = (cv - 6120) / 255;
      const freq = Math.min(1200, Math.max(20, 65.406 * Math.pow(2, semis / 12)));

      const accAmt = 0.55 + 0.45 * params.accent;
      const lvl = accentPin ? accAmt : 0.55;

      if (gate && !prevGate) {
        // Gate rising
        if (slide) osc.frequency.setTargetAtTime(freq, t, 0.05);
        else osc.frequency.setValueAtTime(freq, t);

        vca.gain.cancelScheduledValues(t);
        vca.gain.setValueAtTime(Math.max(0.0001, vca.gain.value), t);
        vca.gain.linearRampToValueAtTime(lvl, t + 0.003);

        filt.Q.setTargetAtTime(24 * params.resonance + (accentPin ? 4 : 0), t, 0.02);

        filt.frequency.cancelScheduledValues(t);
        const cut = 100 * Math.pow(60, params.cutoff);
        const envm = 3 * params.envelope;
        const peak = Math.min(10000, cut * (1 + envm * (accentPin ? 1.7 : 1)));
        filt.frequency.setValueAtTime(peak, t);
        const dec = 0.03 + 1.17 * params.decay;
        filt.frequency.setTargetAtTime(cut, t + 0.01, (dec * (accentPin ? 0.6 : 1)) / 2.5);

      } else if (!gate && prevGate) {
        // Gate falling
        vca.gain.cancelScheduledValues(t);
        const dec = 0.03 + 1.17 * params.decay;
        vca.gain.setTargetAtTime(0.0001, t, Math.max(0.01, dec * 0.55));

      } else if (gate) {
        // Gate sustained
        if (slide) osc.frequency.setTargetAtTime(freq, t, 0.05);
        else osc.frequency.setTargetAtTime(freq, t, 0.003);
      }

      prevGate = gate;
    },

    resume() {
      return ctx.resume();
    },
  };

  return engine;
}

/** Build a tanh waveshaper curve. */
function makeTanhCurve(drive) {
  const n = 1024;
  const c = new Float32Array(n);
  const k = Math.tanh(drive) || 1;
  for (let i = 0; i < n; i++) {
    const x = (i * 2) / (n - 1) - 1;
    c[i] = Math.tanh(drive * x) / k;
  }
  return c;
}

// ---------------------------------------------------------------------------
// Public factory
// ---------------------------------------------------------------------------

/**
 * Create the TD-3 audio engine.
 *
 * @param {Object}  opts
 * @param {string}  opts.assetBase  Base URL for resolving the worklet module.
 *                                  "../" under /ui/, "./" under /emu/.
 * @param {AudioContext} [opts.audioContext]  Existing AudioContext (optional).
 * @returns {Promise<Object>} engine
 */
export async function createTD3Audio(opts = {}) {
  const assetBase = opts.assetBase || './';
  const existingCtx = opts.audioContext || null;

  // ---------- AudioContext ----------
  let ctx;
  if (existingCtx) {
    ctx = existingCtx;
  } else {
    const AC = globalThis.AudioContext || globalThis.webkitAudioContext;
    if (!AC) {
      throw new Error('TD3AudioEngine: no AudioContext available');
    }
    ctx = new AC();
  }
  ctx.resume().catch(() => {}); // gesture window — resume before any async

  // ---------- Buffered state for pre-ready calls ----------
  let pendingParams = [];
  let pendingPins = [];
  let inner = null;

  function flushPending() {
    if (!inner) return;
    for (const p of pendingParams) { inner.setParams(p); }
    for (const p of pendingPins)   { inner.setPins(p); }
    pendingParams = [];
    pendingPins = [];
  }

  // ---------- Analyser (shared for both paths) ----------
  const analyser = ctx.createAnalyser();
  analyser.fftSize = 2048;

  // ---------- Try worklet path ----------
  let workletFailed = false;
  let node = null;

  if (ctx.audioWorklet && typeof ctx.audioWorklet.addModule === 'function') {
    try {
      let workletUrl;
      if (typeof location !== 'undefined' && location.href) {
        workletUrl = new URL(assetBase + 'audio/td3-audio-worklet.js', location.href).href;
      } else {
        // Fallback for non-browser environments (Node tests)
        workletUrl = assetBase + 'audio/td3-audio-worklet.js';
      }
      await ctx.audioWorklet.addModule(workletUrl);

      node = new AudioWorkletNode(ctx, 'td3-audio-worklet');
      node.connect(analyser);
      analyser.connect(ctx.destination);

      inner = {
        kind: 'worklet',
        analyser,  // same analyser connected to the graph
        setParams(p) { node.port.postMessage({ type: 'params', data: p }); },
        setPins(p)   { node.port.postMessage({ type: 'pins', data: p }); },
      };

      flushPending();
    } catch (e) {
      console.warn('[TD3Audio] AudioWorklet failed, using fallback:', e.message);
      workletFailed = true;
      if (node) { try { node.disconnect(); } catch (_) {} node = null; }
      inner = null;
    }
  } else {
    workletFailed = true;
  }

  // ---------- Fallback ----------
  if (workletFailed) {
    inner = buildFallback(ctx);
    flushPending(); // flush any buffered params/pins into the fallback engine
  }

  // ---------- Public API ----------
  const publicEngine = {
    get kind()      { return inner ? inner.kind : 'none'; },
    get ctx()       { return ctx; },
    get node()      { return node || (inner ? inner.node : null); },
    get analyser()  { return inner ? inner.analyser : analyser; },

    setParams(p) {
      if (inner) inner.setParams(p);
      else pendingParams.push(p);
    },

    setPins(p) {
      if (inner) inner.setPins(p);
      else pendingPins.push(p);
    },

    resume() {
      return ctx.resume();
    },

    rms() {
      const an = this.analyser;
      if (!an) return 0;
      const buf = new Float32Array(an.fftSize);
      an.getFloatTimeDomainData(buf);
      let s = 0;
      for (let i = 0; i < buf.length; i++) s += buf[i] * buf[i];
      return Math.sqrt(s / buf.length);
    },
  };

  return publicEngine;
}
