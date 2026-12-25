/**
 * TD3Voice — Node self-contained test suite.
 *
 * Run:  node web/audio/test/voice.test.mjs
 *
 * Exits with code 0 on success, non-zero on failure.
 * No test framework required — plain assertions only.
 */

import { TD3Voice, createVoice } from '../td3-voice.js';

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

const SR = 44100;

function assert(cond, msg) {
  if (!cond) {
    console.error('  FAIL:', msg);
    process.exitCode = 1;
  } else {
    console.log('  ok');
  }
}

function approx(a, b, tol, msg) {
  const ok = Math.abs(a - b) <= tol;
  if (!ok) {
    console.error(`  FAIL: ${msg} — expected ${b} ± ${tol}, got ${a}`);
    process.exitCode = 1;
  } else {
    console.log('  ok');
  }
}

/** Compute RMS of a Float32Array */
function rms(buf) {
  let s = 0;
  for (let i = 0; i < buf.length; i++) s += buf[i] * buf[i];
  return Math.sqrt(s / buf.length);
}

/** Compute peak absolute value */
function peak(buf) {
  let p = 0;
  for (let i = 0; i < buf.length; i++) {
    const a = Math.abs(buf[i]);
    if (a > p) p = a;
  }
  return p;
}

/** Compute DC offset (mean) */
function dcOffset(buf) {
  let s = 0;
  for (let i = 0; i < buf.length; i++) s += buf[i];
  return s / buf.length;
}

/** Detect fundamental pitch via zero-crossing rate */
function estimatePitch(buf, sampleRate) {
  // Count zero crossings, find period
  let zc = 0;
  let firstZC = -1, lastZC = -1;
  for (let i = 1; i < buf.length; i++) {
    if ((buf[i-1] <= 0 && buf[i] > 0) || (buf[i-1] >= 0 && buf[i] < 0)) {
      zc++;
      if (firstZC < 0) firstZC = i - 1;
      lastZC = i;
    }
  }
  if (zc < 2) return 0;
  const periodSamples = (lastZC - firstZC) / (zc - 1);
  return sampleRate / periodSamples;
}

/** Find the peak frequency bin via simple DFT at known frequencies */
function spectralPeak(buf, sampleRate, freqs) {
  const N = buf.length;
  let bestFreq = 0;
  let bestMag = 0;
  for (const f of freqs) {
    // Goertzel-like single-bin DFT
    let re = 0, im = 0;
    const omega = 2 * Math.PI * f / sampleRate;
    for (let i = 0; i < N; i++) {
      const t = i * omega;
      re += buf[i] * Math.cos(t);
      im += buf[i] * Math.sin(t);
    }
    const mag = re * re + im * im;
    if (mag > bestMag) {
      bestMag = mag;
      bestFreq = f;
    }
  }
  return bestFreq;
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

let pass = 0, fail = 0;

function test(name, fn) {
  console.log(`\n--- ${name}`);
  try {
    fn();
    pass++;
  } catch (e) {
    console.error(`  FAIL (exception): ${e.message}`);
    process.exitCode = 1;
    fail++;
  }
}

// ===========================================================================
// 1. Finite output & no NaN at default and extreme knob settings
// ===========================================================================

test('default params produce finite output', () => {
  const v = new TD3Voice(SR);
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
  const buf = v.render(200);
  for (const s of buf) {
    assert(isFinite(s) && !isNaN(s), 'sample is finite');
  }
  assert(buf.length === 200, 'correct buffer length');
});

test('extreme knob settings produce no NaN', () => {
  const v = new TD3Voice(SR);
  // All knobs at 0
  v.setParams({
    cutoff: 0, resonance: 0, envelope: 0, decay: 0, accent: 0,
    distortion: 0, tone: 0, level: 0, volume: 0, tune: 0,
    waveform: 0, distortionOn: 0,
  });
  v.setPins({ cv: 0, gate: 1, accent: 0, slide: 0 });
  let buf = v.render(500);
  for (const s of buf) {
    assert(isFinite(s) && !isNaN(s), `extreme low sample ${s} is finite`);
  }

  // All knobs at 1
  v.reset();
  v.setParams({
    cutoff: 1, resonance: 1, envelope: 1, decay: 1, accent: 1,
    distortion: 1, tone: 1, level: 1, volume: 1, tune: 1,
    waveform: 1, distortionOn: 1,
  });
  v.setPins({ cv: 65535, gate: 1, accent: 1, slide: 0 });
  buf = v.render(500);
  for (const s of buf) {
    assert(isFinite(s) && !isNaN(s), `extreme high sample ${s} is finite`);
  }
});

test('out-of-range CV produces no NaN', () => {
  const v = new TD3Voice(SR);
  // NaN CV
  v.setPins({ cv: NaN, gate: 1 });
  let buf = v.render(200);
  for (const s of buf) {
    assert(isFinite(s) && !isNaN(s), `NaN CV sample ${s} is finite`);
  }
  // Negative CV
  v.setPins({ cv: -9999, gate: 1 });
  buf = v.render(200);
  for (const s of buf) {
    assert(isFinite(s) && !isNaN(s), `negative CV sample ${s} is finite`);
  }
  // Huge CV
  v.setPins({ cv: 999999, gate: 1 });
  buf = v.render(200);
  for (const s of buf) {
    assert(isFinite(s) && !isNaN(s), `huge CV sample ${s} is finite`);
  }
  // undefined CV (should be ignored)
  v.setPins({ gate: 1 });
  buf = v.render(200);
  for (const s of buf) {
    assert(isFinite(s) && !isNaN(s), `undefined CV sample ${s} is finite`);
  }
});

// ===========================================================================
// 2. Silence / decay to ~0 when gate off
// ===========================================================================

test('output decays to ~0 after gate-off', () => {
  const v = new TD3Voice(SR);
  // Short decay so release finishes quickly
  v.setParams({ level: 1, volume: 1, decay: 0.02, cutoff: 0.5, resonance: 0 });
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });

  // Let it ring for 50 ms
  v.render(Math.round(0.05 * SR));

  // Gate off
  v.setPins({ gate: 0 });
  // Wait for release (with fast decay, ~200 ms is plenty)
  const buf = v.render(Math.round(0.5 * SR));
  const last200 = buf.slice(buf.length - 200);
  const rmsVal = rms(last200);
  assert(rmsVal < 0.001, `gate-off RMS ${rmsVal} is near zero`);
});

// ===========================================================================
// 3. Pitch tracking: C2 vs C3 octave = 2x frequency
// ===========================================================================

test('C2 (CV 6120) vs C3 (CV 9180) octave ratio ~2', () => {
  const v = new TD3Voice(SR);
  v.setParams({ cutoff: 1, resonance: 0, level: 1, volume: 1,
                envelope: 0, decay: 0.5, tune: 0.5 });
  v.setPins({ gate: 1, accent: 0, slide: 0 });

  // Render C2
  v.reset();
  v.setPins({ cv: 6120, gate: 1 });
  const c2buf = v.render(Math.round(0.2 * SR));
  // Skip the first few ms for settling
  const c2steady = c2buf.slice(Math.round(0.02 * SR));
  const c2freq = estimatePitch(c2steady, SR);
  console.log(`    C2 pitch estimate: ${c2freq.toFixed(2)} Hz (expected ~65.4)`);

  // Render C3
  v.reset();
  v.setPins({ cv: 9180, gate: 1 });
  const c3buf = v.render(Math.round(0.2 * SR));
  const c3steady = c3buf.slice(Math.round(0.02 * SR));
  const c3freq = estimatePitch(c3steady, SR);
  console.log(`    C3 pitch estimate: ${c3freq.toFixed(2)} Hz (expected ~130.8)`);

  if (c2freq > 0 && c3freq > 0) {
    const ratio = c3freq / c2freq;
    approx(ratio, 2.0, 0.2, `C3/C2 frequency ratio ${ratio.toFixed(3)} ≈ 2`);
  } else {
    // Fallback: spectral peak test
    console.log('    Zero-crossing failed, trying spectral peak test...');
    // Try spectral peak at known frequencies
    const c2peak = spectralPeak(c2steady, SR, [60, 65, 70, 130]);
    const c3peak = spectralPeak(c3steady, SR, [65, 130, 140, 260]);
    console.log(`    C2 spectral peak: ${c2peak} Hz, C3: ${c3peak} Hz`);
    if (c2peak > 0 && c3peak > 0) {
      const ratio = c3peak / c2peak;
      approx(ratio, 2.0, 0.3, `C3/C2 spectral ratio ${ratio.toFixed(3)} ≈ 2`);
    }
  }
});

// ===========================================================================
// 4. Attack/decay envelope shape
// ===========================================================================

test('envelope shape: fast attack then decay', () => {
  const v = new TD3Voice(SR);
  v.setParams({ cutoff: 0.3, resonance: 0.2, envelope: 0.3, decay: 0.3,
                level: 1, volume: 1, tune: 0.5 });
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });

  // Render 500 ms
  const buf = v.render(Math.round(0.5 * SR));

  // Find peak in first few ms
  let peakIdx = 0;
  let peakVal = 0;
  const search = Math.round(0.01 * SR); // first 10 ms
  for (let i = 0; i < search && i < buf.length; i++) {
    const a = Math.abs(buf[i]);
    if (a > peakVal) { peakVal = a; peakIdx = i; }
  }
  assert(peakVal > 0.01, `attack peak ${peakVal} > 0.01`);
  console.log(`    peak at sample ${peakIdx} (${(peakIdx/SR*1000).toFixed(1)} ms), value ${peakVal.toFixed(4)}`);

  // Check that the signal decays over time (envelope decay)
  // Compare first 100 ms vs last 100 ms
  const first = Math.round(0.05 * SR);
  const last  = Math.round(0.45 * SR);
  const rmsFirst = rms(buf.slice(0, first));
  const rmsLast  = rms(buf.slice(last, buf.length));
  console.log(`    RMS first 50 ms: ${rmsFirst.toFixed(5)}, RMS last 50 ms: ${rmsLast.toFixed(5)}`);
  assert(rmsLast < rmsFirst, 'RMS decays over time');
});

// ===========================================================================
// 5. Accent note louder than normal
// ===========================================================================

test('accented note is louder than normal note', () => {
  const v = new TD3Voice(SR);
  v.setParams({ cutoff: 0.5, resonance: 0.2, envelope: 0.3, decay: 0.3,
                accent: 0.8, level: 1, volume: 1, tune: 0.5 });

  // Normal note (no accent pin)
  v.reset();
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
  const normalBuf = v.render(Math.round(0.1 * SR));
  const normalRMS = rms(normalBuf);

  // Accented note
  v.reset();
  v.setPins({ cv: 6120, gate: 1, accent: 1, slide: 0 });
  const accentBuf = v.render(Math.round(0.1 * SR));
  const accentRMS = rms(accentBuf);

  console.log(`    Normal RMS: ${normalRMS.toFixed(5)}, Accent RMS: ${accentRMS.toFixed(5)}`);
  assert(accentRMS > normalRMS * 1.1, `accent RMS ${accentRMS} > normal RMS ${normalRMS}`);
});

// ===========================================================================
// 6. Higher cutoff raises high-frequency energy
// ===========================================================================

test('higher cutoff raises high-frequency energy', () => {
  // Use saw wave (lots of harmonics)
  const v = new TD3Voice(SR);
  v.setParams({ resonance: 0, envelope: 0, decay: 0.5,
                level: 1, volume: 1, tune: 0.5, waveform: 0 });

  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });

  // Low cutoff
  v.reset();
  v.setParams({ cutoff: 0.1 });
  const lowCutBuf = v.render(Math.round(0.15 * SR));
  const lowCutSlice = lowCutBuf.slice(Math.round(0.02 * SR));

  // High cutoff
  v.reset();
  v.setParams({ cutoff: 0.9 });
  const highCutBuf = v.render(Math.round(0.15 * SR));
  const highCutSlice = highCutBuf.slice(Math.round(0.02 * SR));

  // Measure spectral energy at ~1300 Hz (20th harmonic of C2)
  const testFreq = 1300;
  const N = lowCutSlice.length;
  function energyAt(buf, f) {
    let re = 0, im = 0;
    const omega = 2 * Math.PI * f / SR;
    for (let i = 0; i < N; i++) {
      const t = i * omega;
      re += buf[i] * Math.cos(t);
      im += buf[i] * Math.sin(t);
    }
    return re * re + im * im;
  }

  const lowE = energyAt(lowCutSlice, testFreq);
  const highE = energyAt(highCutSlice, testFreq);
  console.log(`    Low cutoff energy at ${testFreq} Hz: ${lowE.toExponential(3)}`);
  console.log(`    High cutoff energy at ${testFreq} Hz: ${highE.toExponential(3)}`);

  // High cutoff should pass more high-frequency energy
  // (note: the envelope modulation interacts, but at env=0 it shouldn't)
  assert(highE > lowE * 1.5, 'higher cutoff → more high-frequency energy');
});

// ===========================================================================
// 7. High resonance gives strong resonant / self-oscillating peak
// ===========================================================================

test('high resonance produces strong spectral peak near cutoff', () => {
  const v = new TD3Voice(SR);

  // Helper: measure spectral energy at a given frequency via Goertzel-like DFT
  function energyAt(buf, f) {
    let re = 0, im = 0;
    const omega = 2 * Math.PI * f / SR;
    for (let i = 0; i < buf.length; i++) {
      const t = i * omega;
      re += buf[i] * Math.cos(t);
      im += buf[i] * Math.sin(t);
    }
    return re * re + im * im;
  }

  // Test at two cutoff positions
  const cutoffs = [0.3, 0.7];

  for (const c of cutoffs) {
    const expectedCutoff = 30 * Math.pow(400, c); // Hz

    // High resonance
    v.reset();
    v.setParams({ cutoff: c, resonance: 0.9, envelope: 0, decay: 0.5,
                  level: 1, volume: 0.7, tune: 0.5, waveform: 0 });
    v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
    const bufHi = v.render(Math.round(0.2 * SR));
    const steadyHi = bufHi.slice(Math.round(0.03 * SR));

    // Low resonance
    v.reset();
    v.setParams({ cutoff: c, resonance: 0.0, envelope: 0, decay: 0.5,
                  level: 1, volume: 0.7, tune: 0.5, waveform: 0 });
    v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
    const bufLo = v.render(Math.round(0.2 * SR));
    const steadyLo = bufLo.slice(Math.round(0.03 * SR));

    // Measure energy at the fundamental (65.4 Hz) and near the cutoff
    const fund = 65.406;
    const nearCutoff = expectedCutoff;

    const fundHi = energyAt(steadyHi, fund);
    const cutHi  = energyAt(steadyHi, nearCutoff);
    const fundLo = energyAt(steadyLo, fund);
    const cutLo  = energyAt(steadyLo, nearCutoff);

    // Ratio of cutoff-energy to fundamental-energy should be higher at high resonance
    const ratioHi = (fundHi > 1e-20) ? cutHi / fundHi : cutHi;
    const ratioLo = (fundLo > 1e-20) ? cutLo / fundLo : cutLo;

    console.log(`    cutoff=${c} (~${expectedCutoff.toFixed(0)} Hz):`);
    console.log(`      res=0.9  fundE=${fundHi.toExponential(3)} cutE=${cutHi.toExponential(3)} ratio=${ratioHi.toExponential(3)}`);
    console.log(`      res=0.0  fundE=${fundLo.toExponential(3)} cutE=${cutLo.toExponential(3)} ratio=${ratioLo.toExponential(3)}`);

    assert(ratioHi > ratioLo * 2,
      `cutoff=${c}: resonance boosts spectral energy near cutoff (ratioHi=${ratioHi.toExponential(3)} > ratioLo=${ratioLo.toExponential(3)})`);
  }
});

test('self-oscillation at high resonance stays bounded and near cutoff', () => {
  const v = new TD3Voice(SR);

  // Push resonance very high (near self-oscillation) at a known cutoff
  v.setParams({ cutoff: 0.5, resonance: 0.98, envelope: 0, decay: 0.5,
                level: 0.5, volume: 0.3, tune: 0.5, waveform: 0 });
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });

  // Render long enough for oscillation to build up
  const buf = v.render(Math.round(0.5 * SR));
  const steady = buf.slice(Math.round(0.2 * SR)); // skip initial transient

  // Must be bounded (no NaN, no blowup)
  for (const s of steady) {
    assert(isFinite(s) && !isNaN(s), 'self-oscillation sample is finite');
  }

  const p = peak(steady);
  console.log(`    Self-oscillation peak: ${p.toFixed(4)} (must be ≤ 1.0)`);
  assert(p <= 1.0, `self-oscillation peak ${p.toFixed(4)} ≤ 1.0`);
  assert(p > 0.01, `self-oscillation produces audible output (peak=${p.toFixed(4)})`);

  // Find the dominant frequency of the self-oscillation
  const expectedCutoff = 30 * Math.pow(400, 0.5); // ~600 Hz
  let bestFreq = 0;
  let bestMag = 0;
  for (let f = 50; f <= 3000; f += 10) {
    let re = 0, im = 0;
    const omega = 2 * Math.PI * f / SR;
    for (let i = 0; i < steady.length; i++) {
      const t = i * omega;
      re += steady[i] * Math.cos(t);
      im += steady[i] * Math.sin(t);
    }
    const mag = re * re + im * im;
    if (mag > bestMag) { bestMag = mag; bestFreq = f; }
  }
  console.log(`    Self-oscillation frequency: ${bestFreq} Hz (expected near ${expectedCutoff.toFixed(0)} Hz)`);
  assert(bestFreq > expectedCutoff * 0.3 && bestFreq < expectedCutoff * 3,
    `self-oscillation frequency ${bestFreq} Hz within range of cutoff ${expectedCutoff.toFixed(0)} Hz`);
});

// ===========================================================================
// 8. Waveform switch changes harmonic content
// ===========================================================================

test('waveform switch changes harmonic content', () => {
  const v = new TD3Voice(SR);
  v.setParams({ cutoff: 0.8, resonance: 0, envelope: 0, decay: 0.5,
                level: 1, volume: 1, tune: 0.5 });

  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });

  // Sawtooth
  v.reset();
  v.setParams({ waveform: 0 });
  const sawBuf = v.render(Math.round(0.15 * SR));
  const sawSteady = sawBuf.slice(Math.round(0.02 * SR));

  // Square
  v.reset();
  v.setParams({ waveform: 1 });
  const sqrBuf = v.render(Math.round(0.15 * SR));
  const sqrSteady = sqrBuf.slice(Math.round(0.02 * SR));

  // Compare harmonic content — square has only odd harmonics,
  // saw has all harmonics. Compare energy at 3rd harmonic (C2=65.4, 3rd=196.2 Hz)
  function harmonicMag(buf, harmonic) {
    const f = 65.406 * harmonic;
    let re = 0, im = 0;
    const omega = 2 * Math.PI * f / SR;
    for (let i = 0; i < buf.length; i++) {
      const t = i * omega;
      re += buf[i] * Math.cos(t);
      im += buf[i] * Math.sin(t);
    }
    return re * re + im * im;
  }

  const saw2 = harmonicMag(sawSteady, 2);
  const saw3 = harmonicMag(sawSteady, 3);
  const saw4 = harmonicMag(sawSteady, 4);
  const sqr2 = harmonicMag(sqrSteady, 2);
  const sqr3 = harmonicMag(sqrSteady, 3);
  const sqr4 = harmonicMag(sqrSteady, 4);

  console.log(`    Saw 2nd: ${saw2.toExponential(3)}, 3rd: ${saw3.toExponential(3)}, 4th: ${saw4.toExponential(3)}`);
  console.log(`    Sqr 2nd: ${sqr2.toExponential(3)}, 3rd: ${sqr3.toExponential(3)}, 4th: ${sqr4.toExponential(3)}`);

  // Square wave: odd harmonics (1,3,5...) should dominate; even (2,4) should be weak
  // Sawtooth: all harmonics present
  // This is a qualitative check — exact values depend on filter response
  // At minimum, the two waveforms should produce different spectra
  const sawSpec = (saw2 + saw3 + saw4);
  const sqrSpec = (sqr2 + sqr3 + sqr4);
  const ratio = Math.abs(sawSpec - sqrSpec) / Math.max(sawSpec, sqrSpec);
  console.log(`    Spectral difference ratio: ${ratio.toFixed(4)}`);
  assert(ratio > 0.05, `waveforms produce different harmonic content (ratio=${ratio.toFixed(4)})`);
});

// ===========================================================================
// 9. Distortion adds harmonics / level
// ===========================================================================

test('distortion adds harmonics and level', () => {
  const v = new TD3Voice(SR);
  v.setParams({ cutoff: 1, resonance: 0, envelope: 0, decay: 0.5,
                tone: 0.5, level: 0.5, volume: 0.5, tune: 0.5, waveform: 0 });

  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });

  // Without distortion
  v.reset();
  v.setParams({ distortionOn: 0, distortion: 0 });
  const cleanBuf = v.render(Math.round(0.15 * SR));
  const cleanSteady = cleanBuf.slice(Math.round(0.02 * SR));
  const cleanRMS = rms(cleanSteady);

  // With distortion
  v.reset();
  v.setParams({ distortionOn: 1, distortion: 0.7 });
  const distBuf = v.render(Math.round(0.15 * SR));
  const distSteady = distBuf.slice(Math.round(0.02 * SR));
  const distRMS = rms(distSteady);

  // Measure high-frequency energy (10th harmonic = 654 Hz)
  function energyAtFreq(buf, f) {
    let re = 0, im = 0;
    const omega = 2 * Math.PI * f / SR;
    for (let i = 0; i < buf.length; i++) {
      const t = i * omega;
      re += buf[i] * Math.cos(t);
      im += buf[i] * Math.sin(t);
    }
    return re * re + im * im;
  }

  const cleanE = energyAtFreq(cleanSteady, 654);
  const distE  = energyAtFreq(distSteady, 654);

  console.log(`    Clean RMS: ${cleanRMS.toFixed(5)}, Dist RMS: ${distRMS.toFixed(5)}`);
  console.log(`    Clean energy at 654 Hz: ${cleanE.toExponential(3)}, Dist: ${distE.toExponential(3)}`);

  // Distortion should add energy (either RMS or high-freq harmonics)
  const rmsHigher = distRMS > cleanRMS * 1.05;
  const harmHigher = distE > cleanE * 2;
  assert(rmsHigher || harmHigher, 'distortion increases RMS or harmonic energy');
});

// ===========================================================================
// 10. Slide glides frequency without retrigger spike
// ===========================================================================

test('slide glides frequency without retrigger spike', () => {
  const v = new TD3Voice(SR);
  v.setParams({ cutoff: 0.8, resonance: 0, envelope: 0.5, decay: 0.5,
                level: 1, volume: 1, tune: 0.5, waveform: 0 });

  // Start a note on C2
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
  // Let it settle for 50 ms
  const settle1 = v.render(Math.round(0.05 * SR));

  // Now change CV while slide is active (legato to C3)
  v.setPins({ cv: 9180, gate: 1, accent: 0, slide: 1 });
  const glideBuf = v.render(Math.round(0.15 * SR));

  // Check for no envelope retrigger spike: the envelope should be decaying
  // (not jumping back to 1). If it retriggered, there would be a sharp increase.
  // Look at the difference between consecutive samples in the first few ms of glide
  const checkLen = Math.min(Math.round(0.01 * SR), glideBuf.length);
  let maxDelta = 0;
  for (let i = 1; i < checkLen; i++) {
    const d = Math.abs(glideBuf[i] - glideBuf[i-1]);
    if (d > maxDelta) maxDelta = d;
  }

  // Compare with a normal retrigger (no slide)
  v.reset();
  v.setParams({ cutoff: 0.8, resonance: 0, envelope: 0.5, decay: 0.5,
                level: 1, volume: 1, tune: 0.5, waveform: 0 });
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
  v.render(Math.round(0.05 * SR));
  v.setPins({ cv: 9180, gate: 1, accent: 0, slide: 0 });
  const retrigBuf = v.render(Math.round(0.01 * SR));
  let retrigMaxDelta = 0;
  for (let i = 1; i < retrigBuf.length; i++) {
    const d = Math.abs(retrigBuf[i] - retrigBuf[i-1]);
    if (d > retrigMaxDelta) retrigMaxDelta = d;
  }

  console.log(`    Max delta during glide: ${maxDelta.toFixed(6)}`);
  console.log(`    Max delta during retrigger: ${retrigMaxDelta.toFixed(6)}`);

  // Glide should not produce a spike as large as a retrigger
  // (the envelope doesn't jump to 1 during slide)
  assert(maxDelta < retrigMaxDelta * 1.5 || maxDelta < 0.3,
         'slide has no retrigger spike');
});

// ===========================================================================
// 11. Rapid knob sweeps produce no NaN and bounded sample-to-sample delta
// ===========================================================================

test('rapid knob sweeps: no NaN, bounded delta', () => {
  const v = new TD3Voice(SR);
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });

  // Render 2000 samples while rapidly changing params
  for (let i = 0; i < 2000; i++) {
    // Sweep params randomly
    v.setParams({
      cutoff: Math.random(),
      resonance: Math.random(),
      envelope: Math.random(),
      decay: Math.random(),
      level: Math.random(),
      volume: Math.random(),
      tune: Math.random(),
      waveform: Math.random() > 0.5 ? 1 : 0,
      distortionOn: Math.random() > 0.5 ? 1 : 0,
      distortion: Math.random(),
    });
    const s = v.processSample();
    assert(isFinite(s) && !isNaN(s), `rapid sweep sample ${i}: ${s} is finite`);
  }

  // Now test bounded sample-to-sample delta (after settling, no attack transient)
  v.reset();
  v.setParams({ level: 1, volume: 1, envelope: 0, cutoff: 0.5, resonance: 0 });
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
  const buf = v.render(2000);
  // Skip first 100 samples (attack transient)
  const steady = buf.slice(100);
  let maxDelta = 0;
  for (let i = 1; i < steady.length; i++) {
    const d = Math.abs(steady[i] - steady[i-1]);
    if (d > maxDelta) maxDelta = d;
  }
  console.log(`    Max sample-to-sample delta (steady-state): ${maxDelta.toFixed(6)}`);
  // Sawtooth wave through 3-pole filter at moderate cutoff. The saw's
  // phase wrap creates a fast edge; the filter limits the per-sample delta.
  // Max should be well under 1.0 for stable operation.
  assert(maxDelta < 0.85, `max delta ${maxDelta} bounded (< 0.85)`);
});

// ===========================================================================
// 12. Peak output <= 1.0
// ===========================================================================

test('peak output never exceeds 1.0', () => {
  const v = new TD3Voice(SR);

  // Test various extreme settings
  const configs = [
    { cutoff: 1, resonance: 1, envelope: 1, decay: 1, accent: 1,
      distortion: 1, tone: 0.5, level: 1, volume: 1, tune: 0.5,
      waveform: 1, distortionOn: 1 },
    { cutoff: 0, resonance: 1, envelope: 1, decay: 1, accent: 1,
      distortion: 1, tone: 1, level: 1, volume: 1, tune: 1,
      waveform: 0, distortionOn: 1 },
    { cutoff: 1, resonance: 1, envelope: 0, decay: 0, accent: 0,
      distortion: 1, tone: 0, level: 1, volume: 1, tune: 0,
      waveform: 0, distortionOn: 1 },
    { cutoff: 0.5, resonance: 0.5, envelope: 0.5, decay: 0.5, accent: 0.5,
      distortion: 0.5, tone: 0.5, level: 0.5, volume: 0.5, tune: 0.5,
      waveform: 1, distortionOn: 0 },
  ];

  for (let ci = 0; ci < configs.length; ci++) {
    v.reset();
    v.setParams(configs[ci]);
    v.setPins({ cv: 6120 + (ci * 255), gate: 1, accent: ci % 2, slide: 0 });
    const buf = v.render(1000);
    const p = peak(buf);
    assert(p <= 1.0, `config ${ci}: peak ${p.toFixed(6)} ≤ 1.0`);
    assert(isFinite(p) && !isNaN(p), `config ${ci}: peak is finite`);
  }

  // Also test with accent and gate-off
  v.reset();
  v.setParams({ level: 1, volume: 1, distortionOn: 1, distortion: 1,
                cutoff: 1, resonance: 1 });
  v.setPins({ cv: 65535, gate: 1, accent: 1, slide: 0 });
  const buf = v.render(2000);
  const p = peak(buf);
  assert(p <= 1.0, `extreme accent: peak ${p.toFixed(6)} ≤ 1.0`);
});

// ===========================================================================
// 13. DC offset small
// ===========================================================================

test('DC offset is small', () => {
  const v = new TD3Voice(SR);

  // Test DC offset across several steady-state configurations
  const configs = [
    { waveform: 0, cutoff: 0.5, resonance: 0 },
    { waveform: 1, cutoff: 0.5, resonance: 0 },
    { waveform: 0, cutoff: 0.8, resonance: 0.3 },
    { waveform: 1, cutoff: 0.3, resonance: 0.7 },
  ];

  for (const cfg of configs) {
    v.reset();
    v.setParams({ ...cfg, envelope: 0, decay: 0.5, level: 1, volume: 0.7,
                  tune: 0.5, distortionOn: 0 });
    v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
    const buf = v.render(Math.round(0.2 * SR));
    const steady = buf.slice(Math.round(0.05 * SR));
    const dc = dcOffset(steady);
    const p = peak(steady);
    const dcRatio = p > 0.001 ? Math.abs(dc) / p : Math.abs(dc);
    console.log(`    cfg cutoff=${cfg.cutoff} res=${cfg.resonance} wf=${cfg.waveform}: DC=${dc.toFixed(6)}, peak=${p.toFixed(4)}, ratio=${dcRatio.toFixed(4)}`);
    // Threshold scaled for new preGain range (0.15→4.0, ~4x previous gain)
    assert(Math.abs(dc) < 0.04, `DC offset ${dc.toFixed(6)} < 0.04`);
  }
});

// ===========================================================================
// 14. Gain staging — mid-knob level and max peak bounds
// ===========================================================================

test('gain staging produces sane levels', () => {
  const v = new TD3Voice(SR);

  // Default all-0.5: onset RMS should be in 0.05-0.12 range
  v.reset();
  v.setParams({ cutoff: 0.5, resonance: 0, envelope: 0, decay: 0.5, accent: 0.5,
                distortion: 0, tone: 0.5, level: 0.5, volume: 0.5, tune: 0.5,
                waveform: 0, distortionOn: 0 });
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
  const buf = v.render(Math.round(1.0 * SR));
  const onset = buf.slice(Math.round(0.02 * SR), Math.round(0.12 * SR));
  const r = rms(onset);
  const p = peak(onset);
  console.log(`    all-0.5: onset RMS=${r.toFixed(4)} peak=${p.toFixed(4)}`);
  assert(r >= 0.05 && r <= 0.12, `default RMS ${r.toFixed(4)} in [0.05, 0.12]`);
  assert(p <= 1.0, `default peak ${p.toFixed(4)} ≤ 1.0`);

  // Level=1, volume=1: peak should be ≤ 1.0
  v.reset();
  v.setParams({ cutoff: 0.5, resonance: 0, envelope: 0, decay: 0.5, accent: 0.5,
                distortion: 0, tone: 0.5, level: 1, volume: 1, tune: 0.5,
                waveform: 0, distortionOn: 0 });
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
  const buf2 = v.render(Math.round(0.25 * SR));
  const onset2 = buf2.slice(Math.round(0.02 * SR), Math.round(0.12 * SR));
  const p2 = peak(onset2);
  console.log(`    lv=1,vo=1: peak=${p2.toFixed(4)}`);
  assert(p2 <= 1.0, `max peak ${p2.toFixed(4)} ≤ 1.0`);

  // Distortion on at default: should be +3..+6 dB RMS vs clean
  v.reset();
  v.setParams({ cutoff: 0.5, resonance: 0, envelope: 0, decay: 0.5, accent: 0.5,
                distortion: 0.9, tone: 0.5, level: 0.5, volume: 0.5, tune: 0.5,
                waveform: 0, distortionOn: 1 });
  v.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });
  const buf3 = v.render(Math.round(0.25 * SR));
  const onset3 = buf3.slice(Math.round(0.02 * SR), Math.round(0.12 * SR));
  const r3 = rms(onset3);
  const ratio = r3 / r;
  const ratioDb = 10 * Math.log10(ratio);
  console.log(`    dist max ratio: ${ratio.toFixed(3)}x = ${ratioDb.toFixed(1)} dB`);
  assert(ratioDb >= 2.0 && ratioDb <= 7.0,
    `distortion RMS increase ${ratioDb.toFixed(1)} dB in [2, 7] dB`);
});

// ===========================================================================
// 15. createVoice factory
// ===========================================================================

test('createVoice factory works', () => {
  const v = createVoice(48000);
  assert(v instanceof TD3Voice, 'createVoice returns TD3Voice instance');
  assert(v.sampleRate === 48000, 'sample rate is 48000');
  v.setPins({ cv: 6120, gate: 1 });
  const s = v.processSample();
  assert(isFinite(s) && !isNaN(s), 'factory-produced voice produces valid sample');
});

// ===========================================================================
// 16. constructor throws on invalid sample rate
// ===========================================================================

test('constructor rejects invalid sample rate', () => {
  let threw = false;
  try { new TD3Voice(0); } catch (e) { threw = true; }
  assert(threw, 'sampleRate=0 throws');

  threw = false;
  try { new TD3Voice(-44100); } catch (e) { threw = true; }
  assert(threw, 'negative sampleRate throws');

  threw = false;
  try { new TD3Voice('bad'); } catch (e) { threw = true; }
  assert(threw, 'non-numeric sampleRate throws');
});

// ===========================================================================
// Summary
// ===========================================================================

console.log(`\n${'='.repeat(50)}`);
if (process.exitCode) {
  console.log(`SOME TESTS FAILED (exit code ${process.exitCode})`);
} else {
  console.log('ALL TESTS PASSED');
}
