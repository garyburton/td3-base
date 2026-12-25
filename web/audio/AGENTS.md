# TD-3 browser audio engine — agent brief

You are working in `/workspace/td3-re` (GitHub `garyburton/td3-re`, branch `main`), the
reverse-engineering repo + GitHub Pages site for the Behringer TD-3. This directory,
`web/audio/`, is for the **custom browser audio engine** — the analog voice that turns the
firmware's CV/gate/accent/slide outputs into sound in the web emulator.

Your job: build a better, clean-architecture TD-3/TB-303-style monophonic voice in this
directory and wire it into the existing front-panel emulator (`web/ui/handlers.js`) without
disturbing the emulator, panel, firmware parity work, or page packaging.

## Why this lives here (not in `td3-base`)

The real TD-3's sound comes from its analog oscillator/filter/VCA/envelope/accent/slide
circuitry; the GD32F350 firmware only computes pitch CV, gate, accent and slide pins. The
clean-room firmware port is in `/workspace/td3-base` and deliberately has no audio DSP.
Therefore the voice model is a **host/web-side** component of the emulator, owned by `td3-re`
under `web/audio/`. Keep the DSP core separable from WebAudio plumbing so it can later be
lifted into a reusable package/repo or compiled to WASM/AudioWorklet if needed.

## Current state of the emulator (read these before editing)

- `web/ui/index.html` loads `handlers.js` then `panel.js`. The panel is an SVG + hit-target UI;
  `panel.js` owns the picture/LED/key hit-targets and exposes `window.TD3UI`:
  - `TD3UI.knobs[id].get()` → 0..1. IDs: `tune`, `cutoff`, `resonance`, `envelope`, `decay`,
    `accent`, `distortion`, `tone`, `level`, `tempo`, `volume`.
  - `TD3UI.selectors[id].get()` → index (`group` 0..6, `mode` 0..3). These feed the firmware's
    ADC knobs; not audio params.
  - `TD3UI.switches[id].get()` → 0/1: `waveform` (0 saw, 1 square), `distortionOn` (0 off, 1 on).
  - `TD3UI.leds` / `TD3UI.setLed` are LED-only; do not touch.
- `web/ui/handlers.js` runs the stock 1.3.7 firmware on the Unicorn WASM board model and owns:
  - key/ADC/LED wiring, board polling in `frame()`, audio init on first pointer/key gesture,
    and the current placeholder WebAudio voice.
  - Existing audio-related code is in `ensureAudio()`, `audioParams()`, `applyAudioParams()`,
    `cvToFreq()`, `audioStep()`, and `window.TD3Engine` / `window.__audio`. You may replace the
    internals of these audio functions, but preserve the rest of `handlers.js` behavior.
- Board signals polled each animation frame (pin-level outputs of the emulated CPU):
  - `gateNow = (board.gpio[1].octl >>> 5) & 1` — PB5 gate, high while note on.
  - `accentNow = (((board.gpio[1].octl >>> 3) & 1) === 0) ? 1 : 0` — PB3 accent, **active low**.
  - `slideNow = ((board.gpio[0].octl >>> 3) & 1)` — PA3 slide, high while glide/legato.
  - `cvNow = board.timers[0x40000000].chcv[0] >>> 0` — TIMER1 CH0 pitch CV, 0..0xffff-ish.
  - Pitch formula: `semis = (cv - 6120) / 255`; C2 (MIDI 36) is CV 6120, frequency
    `65.406 * 2^(semis/12)`; current clamp 20..1200 Hz. Notes are ~255 counts apart.
- `handlers.js` exposes for debugging/tests:
  - `window.TD3Engine = { board, audio, running, cv(), gate(), accent(), slide() }`.
  - `window.__audio` (current graph object with `ctx`, `osc`, `pre`, `shaper`, `toneFilter`,
    `filt`, `vca`, `master`, `analyser`), `window.audioRms()` (RMS from analyser), and
    `window.board.midiTx`.
  - The page sets `window.td3Ready = true` and `document.documentElement.dataset.td3 = "ready"`.
- Browser audio cannot start without a user gesture. `handlers.js` has global `pointerdown` /
  `keydown` capture listeners calling `ensureAudio()`. Keep this working.
- The emulator is ~30–40× slower than wall time (about 3–9 M cycles/s in the browser), while
  emulated timing is correct. `frame()` runs the board for ~9 ms per animation frame and calls
  `audioStep()` once per frame. The current audio graph runs in real AudioContext time, so the
  audio engine receives control changes at UI/rAF rate (~16 ms) and must smooth them. Do not
  assume sample-rate control updates from `audioStep()`; build continuous audio in the
  WebAudio graph or an AudioWorklet.

## Current placeholder voice (baseline, not a spec)

`handlers.js` currently creates one `OscillatorNode` (sawtooth/square) → `WaveShaperNode`
(tanh distortion) → high-shelf `BiquadFilterNode` tone → lowpass `BiquadFilterNode` → VCA gain
→ master gain → analyser → destination. Parameter mapping (0..1 knobs):
- cutoff: `100 * 60^cutoff` Hz (100..6000 Hz); resonance: `24 * resonance` Q;
  envelope: `3 * envelope`; decay: `0.03 + 1.17 * decay` seconds.
- level: pre-gain `.15 + .85 * level`; volume: master gain; tune: `(tune - .5) * 100` cents
  detune; waveform switch saw/square.
- distortion: optional tanh curve `1 + 25 * distortion`, oversample `2x`.
- On gate rising: set oscillator frequency (slide glides with `setTargetAtTime` tau .05 s,
  otherwise immediate), retrigger VCA to accent-scaled level (`accentNow ? .55 + .45*accent :
  .55`), Q `+4` on accent, filter env peak `cut * (1 + envm*(accent?1.7:1))` then decay toward
  cutoff over `dec * (accent?.6:1) / 2.5`. Gate falling fades VCA with tau `dec*.55`.
- Note: this is a quick approximation: 12 dB DF2 biquad, no real 18 dB/oct 303 filter or
  self-oscillation, no proper envelope/decay/vintage character, rAF-rate params, clicks possible,
  no limiter. Improve substantially; you do not have to preserve its formulas.

## What to build

Goal: a convincing, stable, click-free TD-3/TB-303-style monophonic analog voice for the
browser emulator, driven by the board pins above and the panel's analog controls:
- Controls that are **firmware-read** (not yours to synthesize): `tempo`, `group`, `mode`.
  They must remain wired to ADC/key handling in `handlers.js`.
- Analog controls you own: `tune`, `cutoff`, `resonance`, `envelope`, `decay`, `accent`,
  `distortion`, `tone`, `level`, `volume`, `waveform` (saw/square), `distortionOn`.
- Voice requirements:
  - Monophonic oscillator with saw/square switch, pitch tracking from CV, tune detune.
  - Resonant low-pass filter with TD-3-like character (aim for ~18 dB/oct / 3-pole character;
    resonant enough to whistle/self-oscillate at high resonance; cutoff and envelope depth from
    knobs; accent increases level and filter env/resonance; decay knob controls envelope decay).
  - Gate handling: sharp attack, gate-off decay, slide/legato glide without retrigger click.
  - Accent input should boost loudness and filter/envelope response.
  - Distortion (switchable) and tone/level/volume controls; sensible gain staging and a limiter
    or soft clip on the master to avoid speaker damage/clipping.
  - Parameter changes should be smoothed (no zipper noise); avoid DC pops and NaNs when knobs
    change quickly or CV is out of range.
  - Works with the browser's autoplay gesture rule and resumes audio on interaction.
  - Real-time performance in the browser; no external CDN, packages, network requests, or build
    step required to serve the static site. Modern ES modules are fine.

### Recommended architecture

Keep it simple to integrate and safe to serve from GitHub Pages:

1. Put a **pure DSP core** in `web/audio/` (e.g. `td3-voice.js` or a single `td3-audio.js`)
   that can run sample-by-sample without DOM/WebAudio dependencies. This makes Node-level DSP
   tests possible and keeps a later C/WASM port realistic.
2. Wrap it either in:
   - an **AudioWorkletProcessor** (`web/audio/td3-audio-worklet.js`) for sample-accurate,
     glitch-free synthesis (recommended if the static page/HTTP server supports module
     worklets), with messages/Atomic params for control changes; or
   - a WebAudio node graph driven by the core, if you prefer no worklet (keep smoothing and
     CPU cost sane).
   If using a worklet, provide a graceful fallback to the current graph if
   `AudioWorklet`/module loading fails.
3. Integrate from `handlers.js`: replace the current audio creation/param/step internals with
   your engine, preserving key/LED/ADC/firmware code and the public `window.TD3Engine` /
   `window.__audio` / `window.audioRms()` debugging hooks (an analyser on the master output is
   required for verification; expose equivalent fields or clearly document replacements).
4. Package new files for the site. `tools/publish_site.sh` explicitly copies `web/ui/*` and
   assets to `build/site/emu/`; add a copy of `web/audio/` to `$OUT/emu/audio/` (and ensure the
   page references it correctly for both source `/ui/` and published `/emu/`). `handlers.js`
   already computes `assetBase` (`../` on `/ui/...`, `./` on `/emu/...`); use it for module/worklet
   URLs so both layouts work.
5. Keep `web/` serving layout working: `cd web && python3 -m http.server 8123`, open
   `http://localhost:8123/ui/`. No bundler/npm install should be needed.

### Scope / file boundaries

You own:
- `web/audio/**` (new engine, tests, notes)
- the audio-only sections of `web/ui/handlers.js` (audio creation/params/step/wiring)
- the audio-related addition to `tools/publish_site.sh` (copy `web/audio/` to the site)

Do **not** alter:
- `web/td3emu.js`, `web/snapshot.json`, `web/stock.bin`,
  `web/unicorn_arm.js`, firmware/image files, or `/workspace/td3-base` parity code.
- `web/ui/panel.js`, `index.html`, SVG/panel visuals, key ids, ADC mappings, LED code, or
  `TD3Handlers` button/selector behavior (except passing analog knob/switch changes into your
  engine; `onKnob`/`onSwitch` already exist).
- Don't commit credentials/secrets. Keep changes scoped to audio files; if you commit, leave
  the tree runnable and don't commit half-done work.

## Verification (do actual checks, not just "looks right")

Run a local server and test in a real browser:
1. `cd /workspace/td3-re/web && python3 -m http.server 8123`
2. Open `http://localhost:8123/ui/`. Confirm page loads (`window.td3Ready === true`), no
   console errors, panel/LEDs/keys still work.
3. Click a panel control to satisfy autoplay; check `window.__audio`/`TD3Engine.audio` exists and
   `AudioContext.state === "running"`.
4. Switch MODE to Play (selector `mode` → pattern play is index 2 in panel UI; `applyAdc` handles
   it), press START/STOP (hold long enough in emulated time), verify audio comes out:
   - `window.audioRms()` > 0 during notes, decays to ~0 after note-off;
   - normal vs accented steps differ in level; filter cutoff/resonance/decay/envelope/volume
     knobs change sound audibly/live; waveform switch saw/square; distortion on/off adds
     harmonics/level; slide/glide passes without clicks.
   - PITCH MODE in Pattern Write + play keys also produces clear pitched notes.
5. Test both: source layout `/ui/` (`assetBase="../"`) and packaged layout: run
   `tools/publish_site.sh` only if needed or manually copy to a temp `emu/` dir and check
   `/emu/` path, because the published site puts `handlers.js` at `/emu/` (`assetBase="./"`) and
   new `audio/` assets at `/emu/audio/`.
6. Add lightweight automated checks under `web/audio/test/` where possible (e.g. Node imports
   the pure DSP core and asserts finite output, gate on/off envelope, accent level, pitch
   tracking, filter response/no NaN, extreme params). Document commands in
   `web/audio/README.md` if you add tests.

## Deliverable checklist

- [ ] `web/audio/` engine module(s) with clear API and no external dependencies.
- [ ] `handlers.js` wired to the new engine; firmware board/pins/keys/LEDs unchanged.
- [ ] `tools/publish_site.sh` copies the new audio assets into `/emu/`.
- [ ] Verified in a real browser in both `/ui/` and packaged `/emu/` layout; report commands and
      observed values (RMS, gate/accent behavior, no errors/clicks).
- [ ] Brief `web/audio/README.md` with API, signal flow, tuning notes and test instructions.
- [ ] Only audio-related files changed; leave repo working (no debug garbage).

## Useful references in repo

- `web/ui/handlers.js` — full board polling + existing audio code (read all of it first).
- `web/ui/panel.js` — exact IDs/ranges of knobs, selectors, switches, jacks.
- `README.md` — project layout, emulator notes, how the firmware produces CV/gate/accent/slide.
- `web/README`-style notes are not separate; see main `README.md` sections "Emulator" and
  "Browser page (new front panel)".
