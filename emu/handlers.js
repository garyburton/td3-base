// Wire the TD-3 front panel to the td3-base WASM engine (stock assets fallback via ?stock=1 where present) and a WebAudio voice.
// Loaded before panel.js; exposes window.TD3Handlers synchronously, engine initialises on window load.
(() => {
"use strict";

const assetBase = /\/ui\/(?:index\.html)?$/.test(location.pathname) ? "../" : "./";

// Firmware key id -> LED bit (table at flash 0x0800D82C; only LEDs drawn on this panel).
const LED_MAP = [
  ["startStop", 0x4], ["pitchMode", 0x10], ["function", 0x8],
  ["c", 0x400000], ["cs", 0x200000], ["d", 0x100000], ["ds", 0x80000], ["e", 0x40000],
  ["f", 0x20000], ["fs", 0x10000], ["g", 0x8000], ["gs", 0x4000], ["a", 0x2000],
  ["as", 0x1000], ["b", 0x800], ["c2", 0x400],
  ["down", 0x200], ["up", 0x100], ["accentKey", 0x40], ["timeMode", 0x80], ["slide", 0x20],
];

// ADC values that land in each firmware decoder band.
const MODE_ADC = [0xc00, 0x900, 0x600, 0x200]; // Track write, Track play, Pattern play, Pattern write
const GROUP_ADC = [0x180, 0x400, 0x600, 0x800, 0x9f0, 0xbf0, 0xe00];

// Minimum emulated hold before a tap releases. Delayed commands (START/STOP, CLEAR, BACK) need
// ~75 ms emulated = 12.6M cycles; WRITE/NEXT must stay short so a click remains a tap.
const MIN_HOLD = { 0: 18e6, 1: 18e6, 22: 18e6, 23: 3.5e6 };
const DEFAULT_HOLD = 6e6;

let board = null, running = false, uc = null, snapshot = null;
let paceLast = 0, paceDebt = 0;
const CYCLES_PER_MS = 168000;   // real TD-3 core clock: 168 MHz
const MAX_DEBT_MS = 50;
let audio = null;
let held = new Set();          // keys whose pointer/keyboard is currently down
const downAt = new Map();      // key -> emulated cycle count when pressed
const releaseAt = new Map();   // key -> emulated cycle count at which to release
let cvNow = 0, gateNow = 0, accentNow = 0, slideNow = 0;

const ui = () => window.TD3UI || {};

function bpmToAdc(bpm) {
  if (bpm <= 40) return 0x10;
  if (bpm <= 120) return Math.round((bpm - 40) * 0x7d2 / 0x50);
  return Math.round(0x7f0 + (bpm - 120) * 0x7f1 / 0xb4);
}

function applyAdc() {
  if (!board) return;
  const u = ui();
  const mode = u.selectors?.mode?.get?.() ?? 0;
  const group = u.selectors?.group?.get?.() ?? 0;
  const tempo = u.knobs?.tempo?.get?.() ?? 0.5;
  board.adcChannels[0] = bpmToAdc(40 + tempo * 260);
  board.adcChannels[1] = GROUP_ADC[group] ?? GROUP_ADC[0];
  board.adcChannels[2] = MODE_ADC[mode] ?? MODE_ADC[0];
}

function pressKey(key) {
  if (!board) return;
  releaseAt.delete(key);
  board.setKey(key, 1);
  downAt.set(key, board.insnTotal);
}

function releaseKey(key) {
  if (!board) return;
  const start = downAt.get(key) ?? board.insnTotal;
  const min = MIN_HOLD[key] ?? DEFAULT_HOLD;
  downAt.delete(key);
  releaseAt.set(key, Math.max(board.insnTotal, start + min));
}

function processReleases() {
  if (!board) return;
  for (const [key, at] of [...releaseAt]) {
    if (board.insnTotal < at) continue;
    if (held.has(key)) continue; // still physically held (e.g. shift-click latch)
    releaseAt.delete(key);
    board.setKey(key, 0);
  }
}

function updateLeds() {
  if (!board || !window.TD3UI?.setLed) return;
  const w = board.ledWord >>> 0;
  for (const [id, mask] of LED_MAP) window.TD3UI.setLed(id, (w & mask) !== 0);
}

// ---- WebAudio voice driven by the emulated panel pins --------------------------------

/**
 * Read panel knob/switch values and return a params object for the engine.
 * Keys match the TD3Voice.setParams() API.
 */
function audioParams() {
  const u = ui();
  const k = (id, d = 0.5) => u.knobs?.[id]?.get?.() ?? d;
  const sw = (id) => u.switches?.[id]?.get?.() ?? 0;
  return {
    cutoff:       k("cutoff"),
    resonance:    k("resonance"),
    envelope:     k("envelope"),
    decay:        k("decay"),
    accent:       k("accent"),
    distortion:   k("distortion"),
    tone:         k("tone"),
    level:        k("level"),
    volume:       k("volume"),
    tune:         k("tune"),
    waveform:     sw("waveform"),
    distortionOn: sw("distortionOn"),
  };
}

// Prevent re-entrant async engine loading
let audioLoading = false;

/**
 * Ensure the audio engine exists.  Creates AudioContext synchronously
 * (required for browser autoplay gesture), then loads the engine module
 * asynchronously.  Falls back silently on failure.
 */
function ensureAudio() {
  if (audio) { audio.ctx?.resume?.().catch(() => {}); return; }
  if (audioLoading) return;

  const AC = window.AudioContext || window.webkitAudioContext;
  if (!AC) return;

  const ctx = new AC();
  ctx.resume().catch(() => {}); // gesture window — resume before any async
  audioLoading = true;

  // Set up a minimal placeholder so the rms() / __audio shape is available
  // even before the engine finishes loading.
  const placeholder = {
    ctx,
    node: null,
    analyser: null,
    engine: null,
    _resolve: null,
  };
  audio = placeholder;
  window.__audio = placeholder;
  window.audioRms = () => {
    const an = placeholder.analyser || placeholder._analyser;
    if (!an) return 0;
    const buf = new Float32Array(an.fftSize || 2048);
    try { an.getFloatTimeDomainData(buf); } catch (_) { return 0; }
    let s = 0; for (const x of buf) s += x * x;
    return Math.sqrt(s / buf.length);
  };

  // Async: load the engine module
  const engineUrl = new URL(assetBase + "audio/td3-audio-engine.js", location.href).href;
  import(engineUrl)
    .then((mod) => mod.createTD3Audio({ assetBase, audioContext: ctx }))
    .then((engine) => {
      audio = {
        ctx: engine.ctx,
        node: engine.node,
        analyser: engine.analyser,
        engine,
      };
      window.__audio = audio;
      window.audioRms = () => engine.rms();
      audioLoading = false;
      ctx.resume().catch(() => {});
      // Send current params and pins now that engine is ready
      if (board) flushAudioState();
      console.log("[TD3Audio] Engine ready (" + engine.kind + ")");
    })
    .catch((err) => {
      console.warn("[TD3Audio] Engine load failed:", err.message);
      // Keep the placeholder so the page doesn't crash; sound is absent.
      audioLoading = false;
    });
}

/**
 * Read board pins + panel params and send them to the engine.
 */
function flushAudioState() {
  if (!audio || !audio.engine) return;
  const eng = audio.engine;
  eng.setParams(audioParams());
  eng.setPins({ cv: cvNow, gate: gateNow, accent: accentNow, slide: slideNow });
}

function audioStep() {
  if (!board) return;
  // PB5 gate (high), PB3 accent (active low), PA3 slide (high), TIMER1 CH0 pitch CV.
  const octlB = (board.gpio?.[1]?.octl ?? 0) >>> 0;
  gateNow = (octlB >>> 5) & 1;
  accentNow = ((octlB >>> 3) & 1) === 0 ? 1 : 0;
  slideNow = ((board.gpio?.[0]?.octl ?? 0) >>> 3) & 1;
  cvNow = (board.timers?.[0x40000000]?.chcv?.[0] ?? 0) >>> 0;
  if (!audio || !audio.engine) return;
  const eng = audio.engine;
  eng.setParams(audioParams());
  eng.setPins({ cv: cvNow, gate: gateNow, accent: accentNow, slide: slideNow });
}

window.TD3Handlers = {
  onButtonDown(id, key) {
    ensureAudio();
    held.add(key);
    pressKey(key);
  },
  onButtonUp(id, key) {
    held.delete(key);
    releaseKey(key);
  },
  onKnob(id, value) {
    if (id === "tempo") applyAdc();
    if (audio && audio.engine) audioStep();
  },
  onSelector(id, index, label) {
    applyAdc();
  },
  onSwitch(id, index, label) {
    if (audio && audio.engine) audioStep();
  },
  onJack(id) {
    // Jacks are panel decoration in the browser emulator; FILTER IN/SYNC IN can't be
    // patched without a second signal source.
  },
};

// Browsers need a user gesture before WebAudio can make sound; start on any panel interaction.
window.addEventListener("pointerdown", () => { try { ensureAudio(); } catch (_) {} }, { capture: true, passive: true });
window.addEventListener("keydown", () => { try { ensureAudio(); } catch (_) {} }, { capture: true });

function showError(msg) {
  console.error("[td3]", msg);
  if (document.getElementById("td3-error")) return;
  const d = document.createElement("div");
  d.id = "td3-error";
  d.textContent = "TD-3 emulator failed to load: " + msg;
  Object.assign(d.style, {
    position: "fixed", left: "12px", right: "12px", bottom: "12px", zIndex: 10,
    padding: "10px 14px", borderRadius: "8px", background: "#3a1515", color: "#ffd8d8",
    font: "14px/1.4 system-ui, sans-serif", boxShadow: "0 4px 18px rgba(0,0,0,.4)",
  });
  document.body.appendChild(d);
}

function loadScript(src) {
  return new Promise((resolve, reject) => {
    const s = document.createElement("script");
    s.src = src;
    s.onload = resolve;
    s.onerror = () => reject(new Error("could not load " + src));
    document.head.appendChild(s);
  });
}

function scheduleFrame() {
  if (document.hidden) setTimeout(frame, 60); else requestAnimationFrame(frame);
}

function frame() {
  if (!running) return;
  const t0 = performance.now();
  if (!paceLast) paceLast = t0;
  let elapsed = t0 - paceLast;
  paceLast = t0;
  if (elapsed < 0) elapsed = 0;
  if (elapsed > MAX_DEBT_MS) elapsed = MAX_DEBT_MS;
  paceDebt += elapsed * CYCLES_PER_MS;
  const maxDebt = MAX_DEBT_MS * CYCLES_PER_MS;
  if (paceDebt > maxDebt) paceDebt = maxDebt;
  board.setWatchdog(500);
  while (paceDebt > 0 && performance.now() - t0 < 9) {
    const chunk = Math.min(20000, Math.ceil(paceDebt));
    if (!board.runCycles(chunk)) {
      running = false;
      showError(board.lastError || "runCycles failed");
      break;
    }
    paceDebt -= chunk;
  }
  board.setWatchdog(0);
  if (!running) return;
  processReleases();
  updateLeds();
  audioStep();
  scheduleFrame();
}

async function start() {
  try {
    const qs = new URLSearchParams(location.search);
    const useStock = qs.has("stock") || (window.TD3_DEFAULT_STOCK && !qs.has("base"));
    if (!useStock) {
      const { createEngine } = await import(new URL(assetBase + "td3-engine.js?v=17e774f", location.href).href);
      board = await createEngine({
        moduleUrl: new URL(assetBase + "td3-web.mjs?v=17e774f", location.href).href,
      });
    } else {
      await loadScript(new URL(assetBase + "unicorn_arm.js", location.href).href);
      if (!window.MUnicorn) throw new Error("MUnicorn missing from unicorn_arm.js");
      const { TD3Board } = await import(new URL(assetBase + "td3emu.js", location.href).href);
      const [imgBuf, snapResp] = await Promise.all([
        fetch(assetBase + "stock.bin", { cache: "no-cache" }),
        fetch(assetBase + "snapshot.json", { cache: "no-cache" }),
      ]);
      if (!imgBuf.ok) throw new Error("stock.bin HTTP " + imgBuf.status);
      if (!snapResp.ok) throw new Error("snapshot.json HTTP " + snapResp.status);
      const img = new Uint8Array(await imgBuf.arrayBuffer());
      snapshot = await snapResp.json();
      uc = await window.MUnicorn();
      board = new TD3Board(uc);
      board.init(img, { log: (m) => console.log("[board]", m) });
      board.loadState(JSON.parse(JSON.stringify(snapshot)));
    }
    window.board = board;
    applyAdc();
    // Keys pressed while the engine was loading become live now.
    for (const key of held) pressKey(key);
    running = true;
    paceLast = 0; paceDebt = 0;
    window.td3Ready = true;
    document.documentElement.dataset.td3 = "ready";
    scheduleFrame();
  } catch (e) {
    showError(e && e.stack || e);
    document.documentElement.dataset.td3 = "error";
  }
}

window.TD3Engine = {
  get board() { return board; },
  get audio() { return audio; },
  get running() { return running; },
  cv: () => cvNow, gate: () => gateNow, accent: () => accentNow, slide: () => slideNow,
};

if (document.readyState === "complete") start();
else window.addEventListener("load", start, { once: true });
})();