# TD-3 Browser Audio Engine

Pure-JS monophonic analog voice for the Behringer TD-3 web emulator.
No external dependencies, no build step — ES modules served directly from
GitHub Pages.

## Architecture

```
web/audio/
├── td3-voice.js            # Pure DSP core (no DOM/WebAudio)
├── td3-audio-worklet.js    # AudioWorkletProcessor (browser only)
├── td3-audio-engine.js     # Main-thread engine factory
├── README.md
└── test/
    ├── voice.test.mjs      # DSP unit tests (Node)
    └── worklet.test.mjs    # Module smoke tests (Node)
```

### Signal flow

```
CV ──▶ Osc ──▶ 4-pole ladder ──▶ VCA ──▶ Distortion ──▶ Tone shelf
tune     saw/   resonant          env    (tanh)         (high-shelf)
waveform square lowpass           gate
         ▲        ▲                  ▲
         │        │ envelope mod     │ accent boost
         │        │ res boost        │
         └── Envelope AD gen ────────┘
                                       │
                                       ▼
                                  DC block ──▶ Level/Vol ──▶ Softclip
                                  (3.5 Hz HPF)   + makeup     (tanh)
```

### Pin contract (from emulated firmware, per frame)

| Pin     | Source                               | Range    | Meaning                     |
|---------|--------------------------------------|----------|-----------------------------|
| CV      | `board.timers[0x40000000].chcv[0]`   | 0–65535  | Pitch (6120 = C2 ≈ 65.4 Hz) |
| Gate    | `board.gpio[1].octl >>> 5`           | 0/1      | Note on/off                 |
| Accent  | `((board.gpio[1].octl >>> 3) & 1)===0`| 0/1     | Active-low → active-high    |
| Slide   | `board.gpio[0].octl >>> 3`           | 0/1      | Portamento / glide (~25 ms τ, 95 % settle in ~75 ms — measured on TD-3 hardware); no envelope retrigger: level is flat across the slide and the decay continues, so keep DECAY long enough for audible slides |

### Panel control mapping (0..1)

| Control       | Mapping / Range                                          |
|---------------|----------------------------------------------------------|
| cutoff        | 30–12 000 Hz, `30 * 400^cutoff`, + envelope sweep        |
| resonance     | 0 → ~4.0 (self-oscillation threshold), quadratic curve    |
| envelope      | Filter env depth: cutoff ×(1 + 16·envelope) at full env (≈4 oct); ×1.7 more with accent; plus small residual resonance env (res²·0.75) even at env=0 |
| decay         | 20 ms – 3 s, accent shortens ×0.6                        |
| accent        | VCA accent boost: `0.55 + 0.45 * accent`                 |
| distortion    | Drive 1–3, normalized tanh (`tanh(drive*x)/tanh(drive)`) |
| tone          | 800 Hz high-shelf: highs muted at 0 → flat at 0.5 → ×2 (+6 dB) at 1 |
| level         | Pre-master gain: 0.15 at 0 → 1.15 at 1                    |
| volume        | Master volume multiplier                                  |
| tune          | Detune ±50 cents                                         |
| waveform      | 0 = sawtooth, 1 = square                                 |
| distortionOn  | 0 = bypass, 1 = on                                       |

Gain staging: preGain = 0.15 + 1.0 * level (range 0.15-1.15).  Mid knobs
(level=0.5, volume=0.5) with envelope/resonance at 0 give onset RMS ~0.086
(peak ~0.16); with envelope=0.5 and resonance=0.5 it is ~0.052 (peak ~0.16).
At level=1, volume=1 the peak is ~0.52 - well under the softclip ceiling.
Distortion (drive 1 + 2*dist, normalized tanh) adds ~+3 dB RMS at max, with
audible harmonics.

## API

### `td3-voice.js` — pure DSP core

```js
import { TD3Voice, createVoice } from './td3-voice.js';

const voice = new TD3Voice(44100);

voice.setParams({
  cutoff: 0.5, resonance: 0.3, envelope: 0.5, decay: 0.5,
  accent: 0.5, distortion: 0, tone: 0.5, level: 0.7, volume: 0.7,
  tune: 0.5, waveform: 0, distortionOn: 0,
});

voice.setPins({ cv: 6120, gate: 1, accent: 0, slide: 0 });

const sample = voice.processSample();  // Float32, [-1, 1]
const buffer = voice.render(512);       // Float32Array

voice.reset();  // clear all internal state
```

### `td3-audio-engine.js` — main-thread engine

```js
import { createTD3Audio } from './td3-audio-engine.js';

const engine = await createTD3Audio({ assetBase: '../' });

engine.kind        // "worklet" | "fallback"
engine.ctx         // AudioContext
engine.node        // AudioWorkletNode or OscillatorNode
engine.analyser    // AnalyserNode (fftSize=2048)

engine.setParams(p)  // forward to voice
engine.setPins(p)    // forward to voice
engine.resume()      // resume AudioContext (autoplay gesture)
engine.rms()         // RMS from analyser (Float32)
```

### Message protocol (worklet port messages)

| Type      | Data                                      | Action          |
|-----------|-------------------------------------------|-----------------|
| `params`  | `{ cutoff, resonance, envelope, ... }`    | `voice.setParams(data)` |
| `pins`    | `{ cv, gate, accent, slide }`            | `voice.setPins(data)`   |
| `reset`   | —                                         | `voice.reset()`         |

Unknown messages are silently ignored.

### Fallback behaviour

If `AudioWorklet` / `addModule` is unavailable or fails, `createTD3Audio`
builds a plain WebAudio node graph (OscillatorNode → WaveShaper →
BiquadFilter → Gain → Analyser → destination) that approximates the TD-3
voice.  The same `setParams`/`setPins`/`rms()` API works.

The fallback analyser is the one connected to the graph (created inside
`buildFallback`).  In worklet mode, the exposed analyser is the shared one
on the worklet → analyser → destination path.

## Browser debugging hooks

Set by `web/ui/handlers.js`:

```
window.TD3Engine = { board, audio, running, cv(), gate(), accent(), slide() }
window.__audio   = { ctx, node, analyser, engine }     // engine = TD3AudioEngine
window.audioRms() → Float32                            // RMS from analyser
engine.kind      // "worklet" or "fallback"
```

Audio starts on the first `pointerdown` or `keydown` gesture (autoplay rule).

## Published layout

The site build (`tools/publish_site.sh`) copies:

```
emu/audio/td3-voice.js
emu/audio/td3-audio-worklet.js
emu/audio/td3-audio-engine.js
```

`handlers.js` resolves the worklet URL from `assetBase`:
- `/ui/` layout: `assetBase = "../"` → `../audio/td3-audio-worklet.js`
- `/emu/` layout: `assetBase = "./"` → `./audio/td3-audio-worklet.js`

## Tests

```sh
# DSP core tests (16 groups: pitch, envelope, filter, distortion, gain, etc.)
node web/audio/test/voice.test.mjs

# Module smoke tests (imports, messages, analyser, syntax checks)
node web/audio/test/worklet.test.mjs

# Syntax check all browser files
node --check web/audio/td3-voice.js
node --check web/audio/td3-audio-worklet.js
node --check web/audio/td3-audio-engine.js
```

### Browser verification steps

1. `cd /workspace/td3-re/web && python3 -m http.server 8123`
2. Open `http://localhost:8123/ui/`
3. Confirm `window.td3Ready === true`, no console errors
4. Click a panel control → `window.__audio.engine.kind` is `"worklet"` (or `"fallback"`)
5. `AudioContext.state` is `"running"` after gesture
6. Play notes (PITCH MODE or Pattern Play) → `window.audioRms() > 0`
7. Knobs/switches change sound live; volume 0 silences; extreme params stay finite
