/**
 * TD3Voice — Pure DSP core for a TD-3 / TB-303-style monophonic analog voice.
 *
 *                  ┌─────────┐    ┌──────────┐    ┌──────┐    ┌───────────┐
 *   CV ──────────▶ │  Osc    │───▶│ 3-pole   │───▶│ VCA  │───▶│ Distortion│
 *   tune ─────────▶│ saw/    │    │ resonant │    │ env  │    │ (tanh)    │
 *   waveform ─────▶│ square  │    │ lowpass  │    │ gate │    │           │
 *                  └─────────┘    └──────────┘    └──────┘    └─────┬─────┘
 *                       ▲               ▲                          │
 *                       │ envelope mod  │ accent boost              │
 *                       │               │ res boost                 │
 *                       └───────┬───────┘                          │
 *                               │                                  │
 *                          ┌────┴─────┐                     ┌──────┴──────┐
 *                          │ Envelope  │                     │ Tone shelf  │
 *                          │ AD gen    │                     │ (high-shelf)│
 *                          │ gate/accent                     └──────┬──────┘
 *                          └──────────┘                             │
 *                                                             ┌─────┴─────┐
 *                                                             │ DC block  │
 *                                                             │ Level/Vol │
 *                                                             │ + softclip│
 *                                                             └───────────┘
 *
 * API (ES module — no DOM, no WebAudio, no external deps):
 *
 *   import { TD3Voice, createVoice } from './td3-voice.js';
 *
 *   const voice = new TD3Voice(sampleRate);       // 44_100, 48_000, etc.
 *   // or: const voice = createVoice(sampleRate);
 *
 *   voice.setParams({
 *     cutoff,       // 0..1  filter cutoff frequency
 *     resonance,    // 0..1  filter resonance (high = self-oscillation)
 *     envelope,     // 0..1  envelope → filter cutoff modulation depth
 *     decay,        // 0..1  envelope decay time
 *     accent,       // 0..1  accent amount / sensitivity
 *     distortion,   // 0..1  distortion drive (when distortionOn=1)
 *     tone,         // 0..1  high-shelf tilt (0.5 = flat)
 *     level,        // 0..1  pre-master gain
 *     volume,       // 0..1  master volume
 *     tune,         // 0..1  oscillator detune (0.5 = centre, no detune)
 *     waveform,     // 0     saw,  1 = square
 *     distortionOn, // 0     off, 1 = on
 *   });
 *   // Any subset of keys may be passed; missing keys keep their last value.
 *
 *   voice.setPins({ cv, gate, accent, slide });
 *     cv:      raw TIMER1 count (0..65535); 6120 = C2 (65.406 Hz), ~255/semitone.
 *     gate:    0 or 1 — note on/off.
 *     accent:  0 or 1 — accent active-high for the current note.
 *     slide:   0 or 1 — portamento / glide (~25 ms tau); no envelope retrigger
 *                        (matches hardware: level flat across the slide).
 *   // Any subset of keys; missing keys keep their last value.
 *
 *   voice.processSample() → Float32 sample in [-1, 1] (soft-clipped).
 *   voice.render(count)   → Float32Array of `count` samples.
 *   voice.reset()          → clear all internal state (envelope, filters, phase).
 *
 * All parameter changes are internally one-pole smoothed (no zipper noise).
 * The output is soft-limited so peak amplitude never exceeds ~1.0.
 * No per-sample allocations in the hot path.
 *
 * @module td3-voice
 */

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

/** One-pole smoothing coefficient for a given time-constant in seconds. */
function smoothCoeff(sampleRate, tau) {
  return 1 - Math.exp(-1 / (sampleRate * Math.max(tau, 1e-6)));
}

/** Clamp value to [lo, hi], returning NaN → lo. */
// Envelope → cutoff modulation scale (1.0 = old behaviour: cutoff x2 at env=1)
const ENV_SWEEP = 16.0;

function clamp(v, lo, hi) {
  if (typeof v !== 'number' || !isFinite(v)) return lo;
  return v < lo ? lo : v > hi ? hi : v;
}

/** Convert a raw TIMER1 CV count to frequency in Hz. */
function cvToFreq(cv) {
  if (typeof cv !== 'number' || !isFinite(cv)) cv = 6120;
  cv = clamp(cv, 0, 65535);
  const semis = (cv - 6120) / 255;
  const freq = 65.406 * Math.pow(2, semis / 12);
  return clamp(freq, 20, 1200);
}

// ---------------------------------------------------------------------------
// Smoothing group — all knob-derived parameters smoothed per-sample
// ---------------------------------------------------------------------------

const SMOOTH_TAU = {
  // (sampleRate, tau) -> coeff
  // Tau values: cutoff/resonance ~12 ms, envelope/decay ~8 ms,
  //             level/volume ~4 ms, waveform/distOn ~2 ms
  cutoff:       0.012,
  resonance:    0.012,
  envelope:     0.008,
  decay:        0.008,
  accent:       0.008,
  distortion:   0.006,
  tone:         0.008,
  level:        0.004,
  volume:       0.004,
  tune:         0.006,
  waveform:     0.002,
  distortionOn: 0.002,
};

// ---------------------------------------------------------------------------
// TD3Voice
// ---------------------------------------------------------------------------

export class TD3Voice {
  /**
   * @param {number} sampleRate  Audio sample rate in Hz (≥ 8 000).
   */
  constructor(sampleRate) {
    if (typeof sampleRate !== 'number' || !isFinite(sampleRate) || sampleRate < 8000) {
      throw new RangeError(`TD3Voice: invalid sampleRate ${sampleRate}`);
    }
    this.sampleRate = sampleRate;

    // ---- pre‑compute smoothing coefficients (re‑computed in reset() too) ----
    this._coeffs = {};
    for (const [k, tau] of Object.entries(SMOOTH_TAU)) {
      this._coeffs[k] = smoothCoeff(sampleRate, tau);
    }

    // ---- smoothed parameter state (current value & target) ----
    this._param = {};   // current smoothed value
    this._target = {};  // requested value (set by setParams)

    // Defaults (all 0..1)
    const defaults = {
      cutoff: 0.5, resonance: 0.5, envelope: 0.5, decay: 0.5,
      accent: 0.5, distortion: 0.0, tone: 0.5, level: 0.7, volume: 0.7,
      tune: 0.5, waveform: 0, distortionOn: 0,
    };
    for (const [k, v] of Object.entries(defaults)) {
      this._param[k] = v;
      this._target[k] = v;
    }

    // ---- pin state ----
    this._cv = 6120;
    this._gate = 0;
    this._accentPin = 0;
    this._slide = 0;
    this._prevGate = 0;

    // ---- derived frequency state ----
    this._targetFreq = 65.406;
    this._currentFreq = 65.406;

    // ---- oscillator ----
    this._phase = 0.0;

    // ---- 4-stage ladder filter state (output from stage 3 = ~18 dB/oct) ----
    this._s1 = 0.0;
    this._s2 = 0.0;
    this._s3 = 0.0;
    this._s4 = 0.0;
    this._g = 0.0;           // pre-computed filter coefficient
    this._resAmount = 0.0;   // pre-computed resonance feedback amount

    // ---- envelope ----
    this._env = 0.0;
    this._envTarget = 0.0;
    this._attackCoeff = 1 - Math.exp(-1 / (sampleRate * 0.0015)); // 1.5 ms attack

    // ---- tone shelf state ----
    this._toneLp = 0.0;

    // ---- DC blocker state ----
    this._dcX = 0.0;
    this._dcY = 0.0;

    // ---- glide coefficient (pre-computed) ----
    // Slide glide time constant: the Mr Card TD-3 hardware clip's slides
    // settle 95 % of the interval in ~75 ms (pitch track, steps 6->7 and
    // 14->15), i.e. an exponential tau of ~25 ms.
    this._glideCoeff = smoothCoeff(sampleRate, 0.025);

    // ---- accent gain smoother (avoids a click when accent switches mid-note) ----
    this._accentGain = 1.0;
    this._accentCoeff = smoothCoeff(sampleRate, 0.006);
  }

  // -----------------------------------------------------------------------
  // Public API
  // -----------------------------------------------------------------------

  /**
   * Set panel controls. Any subset of keys is accepted.
   * @param {Object} params
   */
  setParams(params) {
    if (!params || typeof params !== 'object') return;
    for (const k of Object.keys(this._target)) {
      if (k in params) {
        const v = clamp(+params[k], 0, 1);
        this._target[k] = v;
      }
    }
  }

  /**
   * Set pin-level control signals.
   * @param {Object} pins  { cv?, gate?, accent?, slide? }
   */
  setPins(pins) {
    if (!pins || typeof pins !== 'object') return;
    if ('cv' in pins) {
      const c = +pins.cv;
      if (isFinite(c)) this._cv = clamp(c, 0, 65535);
    }
    if ('gate' in pins)  this._gate   = pins.gate ? 1 : 0;
    if ('accent' in pins) this._accentPin = pins.accent ? 1 : 0;
    if ('slide' in pins) this._slide  = pins.slide ? 1 : 0;
  }

  /**
   * Process one audio sample.
   * @returns {number}  Float32 sample in [-1, 1].
   */
  processSample() {
    // ----- 1. Smooth all parameters -----
    this._smoothParams();

    // ----- 2. Gate / envelope / frequency logic -----
    this._gateLogic();

    // ----- 3. Oscillator -----
    const oscOut = this._oscillate();

    // ----- 4. Filter (3-pole resonant lowpass) -----
    const filtered = this._filter(oscOut);

    // ----- 5. VCA (envelope gain) -----
    let sample = filtered * this._vcaGain();

    // ----- 6. Distortion -----
    sample = this._applyDistortion(sample);

    // ----- 7. Tone (high-shelf) -----
    sample = this._toneShelf(sample);

    // ----- 8. DC blocker (before gain stage so residual DC is not amplified) -----
    sample = this._dcBlock(sample);

    // ----- 9. Level + Volume (with make-up gain folded into preGain) -----
    // preGain: 0.15 at level=0 → ~1.15 at level=1 (~1.15× original max).
    // Gives mid-knob RMS ~0.08-0.09 with comfortable headroom before softclip.
    const levelVal = this._param.level;
    const volVal   = this._param.volume;
    const preGain  = 0.15 + 1.0 * levelVal;
    sample = sample * preGain * volVal;

    // ----- 10. Soft clip / limiter -----
    sample = this._softClip(sample);

    // Final NaN guard (should never trigger — all stages are guarded)
    if (!isFinite(sample) || isNaN(sample)) sample = 0;
    return Math.fround(sample);
  }

  /**
   * Render `count` samples into a Float32Array.
   * @param {number} count
   * @returns {Float32Array}
   */
  render(count) {
    const n = Math.max(0, count | 0);
    const out = new Float32Array(n);
    for (let i = 0; i < n; i++) {
      out[i] = this.processSample();
    }
    return out;
  }

  /**
   * Reset all internal state (envelope, filters, phase, DC blocker).
   * Smoothing coefficients are preserved; parameter targets are kept.
   */
  reset() {
    this._phase = 0.0;
    this._s1 = 0.0;
    this._s2 = 0.0;
    this._s3 = 0.0;
    this._s4 = 0.0;
    this._env = 0.0;
    this._envTarget = 0.0;
    this._toneLp = 0.0;
    this._dcX = 0.0;
    this._dcY = 0.0;
    this._currentFreq = 65.406;
    this._targetFreq = 65.406;
    this._prevGate = 0;
    // Reset smoothed params to their targets
    for (const k of Object.keys(this._param)) {
      this._param[k] = this._target[k];
    }
    this._g = 0.0;
    this._resAmount = 0.0;
    this._accentGain = 1.0;
  }

  // -----------------------------------------------------------------------
  // Internal — parameter smoothing
  // -----------------------------------------------------------------------

  _smoothParams() {
    for (const k of Object.keys(this._param)) {
      const c = this._coeffs[k];
      const t = this._target[k];
      const cur = this._param[k];
      this._param[k] = cur + c * (t - cur);
    }
  }

  // -----------------------------------------------------------------------
  // Internal — gate / envelope / frequency
  // -----------------------------------------------------------------------

  _gateLogic() {
    const gate = this._gate;
    const prevGate = this._prevGate;
    const slide = this._slide;
    const cv = this._cv;

    // Update target frequency from CV
    this._targetFreq = cvToFreq(cv);

    // Detect gate edge
    const rising  = gate && !prevGate;
    const falling = !gate && prevGate;
    this._prevGate = gate;

    // ---- Handle gate-on ----
    if (rising) {
      if (!slide) {
        // Normal note: set frequency immediately, retrigger envelope
        this._currentFreq = this._targetFreq;
        // Exponential attack (1 ms time constant) to avoid click from instant jump
        this._envTarget = 1.0;
      } else {
        // Slide/legato: frequency glides, no envelope retrigger
        // (current freq continues smoothing toward target)
      }
    }

    // ---- Handle gate-off ----
    // Gate-off: envTarget stays at 0, release happens in the envelope update below
    // (no action needed here — the envelope section handles it)

    // ---- Glide / frequency update ----
    if (slide) {
      this._currentFreq += this._glideCoeff * (this._targetFreq - this._currentFreq);
    } else if (gate) {
      // During sustained gate (non-slide), snap to target
      this._currentFreq = this._targetFreq;
    }
    // Clamp
    this._currentFreq = clamp(this._currentFreq, 20, 1200);

    // ---- Envelope per-sample update ----
    const decayKnob = this._param.decay;
    const accentKnob = this._param.accent;
    const isAccented = this._accentPin;

    // Decay time: 20 ms at min knob → ~3 s at max knob
    const decayBase = 0.02 + 3.0 * decayKnob;
    // Accent shortens decay
    const decayTime = isAccented ? decayBase * 0.6 : decayBase;

    // Slide/legato: NO envelope retrigger (hardware measurement on the Mr Card
    // clip: level is flat across the slide boundary with no attack transient,
    // the envelope just keeps its natural decay).  A slide stays audible when
    // the DECAY knob is long enough, exactly as on the hardware.

    // Envelope state machine: attack → decay (gate on) or release (gate off)
    // _envTarget is 1.0 during attack, 0.0 otherwise
    if (this._env < this._envTarget) {
      // Exponential attack toward target (1.0 on note-on, 0.3 on slide-reopen)
      this._env += this._attackCoeff * (this._envTarget - this._env);
      if (this._env >= this._envTarget - 1e-8) {
        this._env = this._envTarget;
        this._envTarget = 0.0; // attack done → switch to decay/release
      }
    } else if (gate) {
      // Gate on, attack complete: decay
      const decayFac = Math.exp(-1 / (this.sampleRate * decayTime));
      this._env *= decayFac;
    } else {
      // Gate off: release (capped to ~5-25 ms so notes don't smear across steps)
      const releaseTime = Math.min(0.005 + 0.020 * decayKnob, 0.035);
      const relFac = Math.exp(-1 / (this.sampleRate * releaseTime));
      this._env *= relFac;
    }

    // Floor at 0
    if (this._env < 1e-10) { this._env = 0.0; this._envTarget = 0.0; }
  }

  // -----------------------------------------------------------------------
  // Internal — oscillator
  // -----------------------------------------------------------------------

  _oscillate() {
    const freq = this._currentFreq;
    const tune = (this._param.tune - 0.5) * 100; // cents, -50..+50
    const waveform = this._param.waveform;         // 0=saw, 1=square

    // Detune applied as cents offset
    const detuneRatio = Math.pow(2, tune / 1200);
    const oscFreq = freq * detuneRatio;

    // Advance phase
    this._phase += oscFreq / this.sampleRate;
    if (this._phase >= 1.0) this._phase -= 1.0;

    // Generate waveform
    let out;
    if (waveform < 0.5) {
      // Sawtooth: -1 to 1
      out = 2.0 * this._phase - 1.0;
    } else {
      // Square: -1 to 1, 50% duty
      out = this._phase < 0.5 ? 1.0 : -1.0;
    }

    return out;
  }

  // -----------------------------------------------------------------------
  // Internal — 4-stage resonant ladder filter (output from stage 3 = ~18 dB/oct)
  //
  // Topology: 4 cascaded one-pole stages with NEGATIVE feedback from stage 4
  // (tanh in the feedback path for self-limiting).  The resonant peak sits at
  // the effective cutoff frequency, tracks the cutoff knob, and does not
  // blow up DC gain (DC gain ≤ 1).
  //
  // Self-oscillation threshold: feedback amount k ≈ 4.0 (at cutoff ωc).
  // -----------------------------------------------------------------------

  _filter(input) {
    // Effective cutoff: base cutoff modulated by envelope
    const cutoffKnob = this._param.cutoff;
    const envMod = this._param.envelope;
    const isAccented = this._accentPin;
    const resKnob = this._param.resonance;

    // Map cutoff knob (0..1) to frequency (30 Hz .. 12 kHz, exponential)
    const baseCutoff = 30 * Math.pow(400, cutoffKnob);

    // Even with the ENVELOPE knob at 0 the real TD-3/303 resonance gives some
    // cutoff motion (loopop: "resonance always has an envelope even though the
    // envelope is all the way down").  Add a small resonance-dependent term.
    const residualEnv = resKnob * resKnob * 0.75;

    // Envelope modulation depth.  The ENVELOPE knob needs to sweep a wide range
    // (loopop's hardware envelope demo moves brightness ~2.8x across the knob,
    // ~1.5 octaves of filter opening), so the knob term is scaled by ENV_SWEEP
    // on top of the residual term.  At env=1 (unaccented) the cutoff opens by
    // ENV_SWEEP octaves-ish (base * (1 + ENV_SWEEP)); accent adds x1.7.
    const envDepth = (envMod * ENV_SWEEP + residualEnv) * (isAccented ? 1.7 : 1.0);
    const envAmount = this._env * envDepth;

    // Effective cutoff: base + envelope sweep up
    const effectiveCutoff = clamp(baseCutoff * (1.0 + envAmount), 20, 16000);
    this._effCutoff = effectiveCutoff;

    // ---- Zero-delay-feedback (TPT) 4-pole ladder ----
    // Each stage: v = g*(x - s); y = v + s; s = y + v  (trapezoidal one-pole).
    // g = G/(1+G) with G = tan(pi*fc/fs) (pre-warped).  Solving the feedback
    // loop x = input - k*tanh(y4) together with the four-stage chain
    //   y4 = A*x + B,  A = g^4,  B = b*(g^3*s1 + g^2*s2 + g*s3 + s4), b = 1-g
    // by a couple of fixed-point iterations keeps the resonant peak (and
    // self-oscillation) at the cutoff frequency across the whole knob range,
    // unlike a naive Euler cascade whose loop phase collapses near Nyquist.
    const G = Math.tan(Math.PI * Math.min(effectiveCutoff, this.sampleRate * 0.45) / this.sampleRate);
    const g = G / (1 + G);
    this._g = clamp(g, 1e-8, 0.99999);

    // Resonance feedback amount: knob 0 -> 0, knob 1 -> ~4 (self-oscillation
    // threshold of the 4-stage ladder); accent adds a small boost.
    const resBase = resKnob * resKnob * 4.0;
    const resBoost = isAccented ? 0.15 * (1.0 - resKnob * resKnob) : 0;
    const k = clamp(resBase + resBoost, 0, 3.98);
    this._resAmount = k;

    const a = g, b = 1 - g;
    const s1 = this._s1, s2 = this._s2, s3 = this._s3, s4 = this._s4;
    const A = a * a * a * a;
    const B = a * a * a * b * s1 + a * a * b * s2 + a * b * s3 + b * s4;

    // Solve y4 = A*(input - k*tanh(y4)) + B (2 fixed-point iterations is plenty:
    // A <= 1 and the tanh derivative is bounded)
    let y4 = A * input + B;
    for (let i = 0; i < 2; i++) y4 = A * (input - k * Math.tanh(y4)) + B;
    const x0 = input - k * Math.tanh(y4);

    const v1 = g * (x0 - s1), y1 = v1 + s1; this._s1 = y1 + v1;
    const v2 = g * (y1 - s2), y2 = v2 + s2; this._s2 = y2 + v2;
    const v3 = g * (y2 - s3), y3 = v3 + s3; this._s3 = y3 + v3;
    const v4 = g * (y3 - s4), y4o = v4 + s4; this._s4 = y4o + v4;

    // Denormal prevention
    if (Math.abs(this._s4) < 1e-12) this._s4 = 0;

    // Output from stage 3 for ~18 dB/oct (3-pole) rolloff
    return y3;
  }

  // -----------------------------------------------------------------------
  // Internal — VCA gain
  // -----------------------------------------------------------------------

  _vcaGain() {
    const accentKnob = this._param.accent;
    const isAccented = this._accentPin;
    // Normal level at 0.55, accent boosts toward 1.0
    const accAmt = 0.55 + 0.45 * accentKnob;
    // Smooth the accent gain switch (~6 ms) so switching accent with the gate
    // open (e.g. a legato/slide step) doesn't produce a click.
    const target = isAccented ? accAmt / 0.55 : 1.0;
    this._accentGain += this._accentCoeff * (target - this._accentGain);
    return 0.55 * this._accentGain * this._env;
  }

  // -----------------------------------------------------------------------
  // Internal — distortion (tanh waveshaper)
  // -----------------------------------------------------------------------

  _applyDistortion(sample) {
    const distOn = this._param.distortionOn;
    if (distOn < 0.5) return sample;
    // Moderate drive: 1 (clean) → 3 (heavy).  Normalized tanh preserves
    // small-signal gain ~= drive/tanh(drive).  At drive=3 that's ~3.01x (+9.5 dB),
    // but downstream softclip compression reduces the output RMS increase to
    // ~+3..+6 dB at the final output.
    const drive = 1 + 2 * this._param.distortion;
    const k = Math.tanh(drive);
    if (k < 1e-12) return sample;
    return Math.tanh(drive * sample) / k;
  }

  // -----------------------------------------------------------------------
  // Internal — tone (high-shelf)
  // -----------------------------------------------------------------------

  _toneShelf(sample) {
    const tone = this._param.tone;       // 0..1, 0.5 = flat
    const gain = (tone - 0.5) * 2;       // -1..+1

    // One-pole lowpass at ~800 Hz
    const g = 1 - Math.exp(-2 * Math.PI * 800 / this.sampleRate);
    this._toneLp += g * (sample - this._toneLp);

    const lows = this._toneLp;
    const highs = sample - lows;
    // Attenuate or boost highs
    return lows + highs * (1 + gain);
  }

  // -----------------------------------------------------------------------
  // Internal — DC blocker (one-pole highpass, ~3.5 Hz cutoff)
  // -----------------------------------------------------------------------

  _dcBlock(sample) {
    // One-pole highpass at ~14 Hz (R=0.998 @ 44.1k).  Kills DC within ~30 ms
    // while leaving the audio band (≥ 65 Hz) essentially untouched.
    const R = 0.998;
    const y = sample - this._dcX + R * this._dcY;
    this._dcX = sample;
    this._dcY = y;
    return y;
  }

  // -----------------------------------------------------------------------
  // Internal — soft clipper / limiter
  // -----------------------------------------------------------------------

  _softClip(sample) {
    // tanh provides a smooth soft-clip; stays within [-1, +1]
    return Math.tanh(sample);
  }
}

/**
 * Convenience factory.
 * @param {number} sampleRate
 * @returns {TD3Voice}
 */
export function createVoice(sampleRate) {
  return new TD3Voice(sampleRate);
}

// ESM default export
export default TD3Voice;
