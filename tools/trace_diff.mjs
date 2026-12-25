#!/usr/bin/env node
// Compare a golden trace (stock 1.3.7) with a trace produced by the td3-base port.
// Usage: node tools/trace_diff.mjs expected.json actual.json [--max N]
// Exit code 0 = identical, 1 = differences (printed as path: expected != actual).
//
// Two trace shapes are supported:
//  - checkpoint traces (steps[]): every field must match after applying led_flash_mask
//  - event traces (press_events[]/run_events[]): event order and values must match exactly;
//    timestamps may differ by time_tolerance units (led_time_tolerance for LED edges)
import fs from 'fs';

const [expectedPath, actualPath, ...rest] = process.argv.slice(2);
if (!expectedPath || !actualPath) {
  console.error('usage: trace_diff.mjs expected.json actual.json [--max N]');
  process.exit(2);
}
const maxIdx = rest.indexOf('--max');
const maxOut = maxIdx >= 0 ? Number(rest[maxIdx + 1]) : 60;
const a = JSON.parse(fs.readFileSync(expectedPath, 'utf8'));
const b = JSON.parse(fs.readFileSync(actualPath, 'utf8'));
// Optional flashing-LED mask from the golden trace (bits that blink with the beat).
const flashMask = a.led_flash_mask ? (parseInt(a.led_flash_mask, 16) >>> 0) : 0;
function maskLed(v) {
  if (!flashMask || typeof v !== 'string' || !/^0x[0-9a-f]+$/i.test(v)) return v;
  return '0x' + (((parseInt(v, 16) >>> 0) & ~flashMask) >>> 0).toString(16);
}

const diffs = [];
const cap = () => diffs.length >= maxOut + 1;

function walk(x, y, path, key) {
  if (cap()) return;
  if (key === 'led') { x = maskLed(x); y = maskLed(y); }
  if (typeof x !== typeof y) { diffs.push(`${path}: expected ${JSON.stringify(x)} != actual ${JSON.stringify(y)}`); return; }
  if (x === null || y === null || typeof x !== 'object') {
    if (x !== y) diffs.push(`${path}: expected ${JSON.stringify(x)} != actual ${JSON.stringify(y)}`);
    return;
  }
  if (Array.isArray(x) || Array.isArray(y)) {
    if (!Array.isArray(x) || !Array.isArray(y)) { diffs.push(`${path}: array expected, got ${typeof y}`); return; }
    if (x.length !== y.length) diffs.push(`${path}.length: expected ${x.length} != actual ${y.length}`);
    const n = Math.min(x.length, y.length);
    for (let i = 0; i < n; i++) walk(x[i], y[i], `${path}[${i}]`, key);
    return;
  }
  const keys = new Set([...Object.keys(x), ...Object.keys(y)]);
  for (const k of keys) {
    if (!(k in x)) { diffs.push(`${path}.${k}: unexpected in actual (${JSON.stringify(y[k])})`); continue; }
    if (!(k in y)) { diffs.push(`${path}.${k}: missing in actual (expected ${JSON.stringify(x[k])})`); continue; }
    walk(x[k], y[k], `${path}.${k}`, k);
  }
}

/* ---- event traces: compare event streams with timestamp tolerances ---- */

const isEventTrace = Array.isArray(a.press_events) || Array.isArray(a.run_events) || Array.isArray(a.events);
const timeTol = a.time_tolerance != null ? Number(a.time_tolerance) : 0;
const ledTol = a.led_time_tolerance != null ? Number(a.led_time_tolerance) : timeTol;
const cvTol = a.cv_value_tolerance != null ? Number(a.cv_value_tolerance) : 0;

function evFields(e) {
  const o = {};
  for (const k of Object.keys(e).sort()) if (k !== 'u') o[k] = k === 'led' ? maskLed(e[k]) : e[k];
  return o;
}
function evBody(e) { return JSON.stringify(evFields(e)); }
// Note pitches are 255 counts apart, so a 128-count tolerance cannot hide a semitone error;
// it only absorbs sub-tick glide samples (TIMER14 100 us phase inside a 0.5 ms trace unit).

function cmpEventStream(name, exp, act) {
  exp = Array.isArray(exp) ? exp : [];
  act = Array.isArray(act) ? act : [];
  const split = (arr) => ({
    led: arr.filter((e) => 'led' in e),
    seq: arr.filter((e) => !('led' in e)),
  });
  const E = split(exp), A = split(act);
  for (const kind of ['seq', 'led']) {
    const tol = kind === 'led' ? ledTol : timeTol;
    const es = E[kind], as = A[kind];
    if (es.length !== as.length) diffs.push(`${name}.${kind}.length: expected ${es.length} != actual ${as.length}`);
    const n = Math.min(es.length, as.length);
    let shownTime = 0;
    for (let i = 0; i < n && !cap(); i++) {
      const be = evBody(es[i]), ba = evBody(as[i]);
      if (be !== ba) {
        let ok = false;
        if (cvTol > 0) {
          const fe = evFields(es[i]), fa = evFields(as[i]);
          const ke = Object.keys(fe);
          if (ke.length === 1 && ke[0] === 'cv' && typeof fa.cv === 'string') {
            const ve = parseInt(fe.cv, 16), va = parseInt(fa.cv, 16);
            if (Number.isFinite(ve) && Number.isFinite(va) &&
                Math.abs(ve - va) <= cvTol) ok = true;
          }
        }
        if (!ok) diffs.push(`${name}.${kind}[${i}]: expected ${be} != actual ${ba}`);
      }
      if (typeof es[i].u === 'number' && typeof as[i].u === 'number') {
        const du = Math.abs(es[i].u - as[i].u);
        if (du > tol && shownTime < 12) {
          diffs.push(`${name}.${kind}[${i}].u: expected ${es[i].u} actual ${as[i].u} (delta ${du} > ${tol}) event ${be}`);
          shownTime++;
        }
      }
    }
  }
}

if (isEventTrace) {
  const skip = new Set(['press_events', 'run_events', 'events']);
  for (const k of new Set([...Object.keys(a), ...Object.keys(b)])) {
    if (skip.has(k)) continue;
    if (!(k in b)) { diffs.push(`$.${k}: missing in actual`); continue; }
    walk(a[k], b[k], `$.${k}`, k);
  }
  // Compare one merged timeline: run_events coordinates are shifted by press_units.
  const merge = (t) => {
    if (Array.isArray(t.events)) return t.events.map((e) => ({ ...e })).sort((x, y) => (x.u || 0) - (y.u || 0));
    const pu = Number(t.press_units != null ? t.press_units : 250);
    const press = (t.press_events || []).map((e) => ({ ...e }));
    const run = (t.run_events || []).map((e) => ({ ...e, u: Number(e.u) + pu }));
    return press.concat(run).sort((x, y) => (x.u || 0) - (y.u || 0));
  };
  // Drop LED events whose masked value did not change (pure flashing-bit toggles).
  const normalizeLed = (arr, t) => {
    let prev = t.initial && t.initial.led != null ? maskLed(t.initial.led) : null;
    const out = [];
    for (const e of arr) {
      if ('led' in e) {
        const v = maskLed(e.led);
        if (prev !== null && v === prev) continue;
        prev = v;
        out.push({ ...e, led: v });
      } else out.push(e);
    }
    return out;
  };
  cmpEventStream('$.events', normalizeLed(merge(a), a), normalizeLed(merge(b), b));
} else {
  walk(a, b, '$');
}

if (!diffs.length) { console.log('MATCH', expectedPath, '==', actualPath); process.exit(0); }
console.log(`DIFF ${diffs.length > maxOut ? maxOut + '+' : diffs.length} difference(s):`);
for (const d of diffs.slice(0, maxOut)) console.log('  ' + d);
process.exit(1);
