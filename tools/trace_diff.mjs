#!/usr/bin/env node
// Compare a golden trace (stock 1.3.7) with a trace produced by the td3-base port.
// Usage: node tools/trace_diff.mjs expected.json actual.json [--max N]
// Exit code 0 = identical, 1 = differences (printed as path: expected != actual).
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

const diffs = [];
function walk(x, y, path) {
  if (diffs.length >= maxOut + 1) return;
  if (typeof x !== typeof y) { diffs.push(`${path}: expected ${JSON.stringify(x)} != actual ${JSON.stringify(y)}`); return; }
  if (x === null || y === null || typeof x !== 'object') {
    if (x !== y) diffs.push(`${path}: expected ${JSON.stringify(x)} != actual ${JSON.stringify(y)}`);
    return;
  }
  if (Array.isArray(x) || Array.isArray(y)) {
    if (!Array.isArray(x) || !Array.isArray(y)) { diffs.push(`${path}: array expected, got ${typeof y}`); return; }
    if (x.length !== y.length) diffs.push(`${path}.length: expected ${x.length} != actual ${y.length}`);
    const n = Math.min(x.length, y.length);
    for (let i = 0; i < n; i++) walk(x[i], y[i], `${path}[${i}]`);
    return;
  }
  const keys = new Set([...Object.keys(x), ...Object.keys(y)]);
  for (const k of keys) {
    if (!(k in x)) { diffs.push(`${path}.${k}: unexpected in actual (${JSON.stringify(y[k])})`); continue; }
    if (!(k in y)) { diffs.push(`${path}.${k}: missing in actual (expected ${JSON.stringify(x[k])})`); continue; }
    walk(x[k], y[k], `${path}.${k}`);
  }
}
walk(a, b, '$');
if (!diffs.length) { console.log('MATCH', expectedPath, '==', actualPath); process.exit(0); }
console.log(`DIFF ${diffs.length > maxOut ? maxOut + '+' : diffs.length} difference(s):`);
for (const d of diffs.slice(0, maxOut)) console.log('  ' + d);
process.exit(1);
