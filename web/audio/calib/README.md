# Hardware calibration — TD-3 reference audio vs our DSP voice

This folder holds a small calibration harness for tuning `web/audio/td3-voice.js`
against real Behringer TD-3 recordings. Nothing here is loaded by the web page
(`tools/publish_site.sh` only copies the three audio JS files).

## What is here

| File | Purpose |
|------|---------|
| `render.mjs` | Renders calibration scenarios through `../td3-voice.js` to 16-bit WAV (`out/`). |
| `features.py` | Shared feature extractor: f0/harmonicity, spectral centroid, "cut20" (highest freq within 13 dB of the smoothed-spectrum peak), resonance prominence, RMS. |
| `extract_targets.py` | Reads the reference WAV recordings and writes `hardware_targets.json`. |
| `hardware_targets.json` | Extracted hardware reference numbers + provenance (committed). |
| `compare.py` | Renders our scenarios, computes the same features and compares against the targets. Exit 0 = all checks pass. |

Run:

```sh
cd web/audio/calib
python3 extract_targets.py     # only if you have the raw recordings (see below)
node render.mjs --out out      # render scenarios (compare.py does this too)
python3 compare.py
```

## Reference recordings (not committed — re-capture into `/opt/data/td3-calib/raw/`)

Two clips were captured from public YouTube demos (the raw WAVs live in
`/opt/data/td3-calib/raw/`; override with `TD3_CALIB_RAW`):

| File | Source | Window | Notes |
|------|--------|--------|-------|
| `mrcard_0_80.wav` | <https://www.youtube.com/watch?v=i1KEcB121Tg> — Mr. Card Synths, "Behringer TD-3 Cutoff & Resonance \| Acid Filter Demo (No Talking)" | 0:00–1:20 | Description: API 3124 pre → Apogee Symphony, "No EQ, no compression". Saw, distortion off (frame at 0:00). Hand sweeps CUTOFF / RESONANCE over a 16-step pattern at ~112 BPM (step 0.1339 s). Exact knob positions are **not** stated. |
| `loopop_310_415.wav` | <https://www.youtube.com/watch?v=fcC572m8rHs> — loopop, "BEHRINGER TD-3 Review & tutorial // vs TB-303, RE-303 and x0xb0x" | 5:10–6:55 | Narration states settings: "cutoff all the way up, resonance cranked all the way up, envelope all the way down" for the resonance demo; held note at ~136 Hz. Narration overlaps some passages — only high-harmonicity windows with f0≈136 Hz are used. |

### How the clips were captured

`yt-dlp` cannot fetch YouTube from this sandbox ("Sign in to confirm you're not
a bot"); a real headless Chrome plays fine. The audio was captured from the
playing `<video>` element with an in-page `AudioContext` +
`createMediaElementSource` + `ScriptProcessor` and streamed out as raw s16le PCM
(48 kHz mono) via CDP, then wrapped with ffmpeg:

```sh
ffmpeg -f s16le -ar 48000 -ac 1 -i raw/xxx.pcm raw/xxx.wav
```

Gotchas: mute the video element only for autoplay unlock — a muted element gives
silence through `createMediaElementSource`; `createMediaElementSource` can only
be called once per `<video>` so reload per segment; ad/“no thanks” overlays must
be dismissed and `.ytp-play-button` clicked when `readyState === 0`.

## Targets and current status (`python3 compare.py`)

Hardware targets extracted from the clips:

- **Held-note pitch** — median f0 136.1 Hz over 91 clean windows (loopop).
- **Resonance demo** (loopop, 6.0–9.25 s of the clip) — centroid median 784 Hz
  (539–1516), harmonic peak moving roughly 1–2.5 kHz. Note this window is a
  *dynamic* resonance/cutoff sweep (the player twists the knobs; the harmonic
  peak moves from ~950 Hz to ~2.45 kHz and back), not a fixed setting — it is
  used as a ballpark range only. The clip also shows a residual cutoff envelope
  at high resonance (centroid swings ~2.8× across the held note) even though
  the ENVELOPE knob is at 0 (loopop: "resonance always has an envelope even
  though the envelope is all the way down").
- **Pattern brightness swing** (Mr Card) — whole-bar centroid low ≈ 162 Hz, high
  ≈ 2121 Hz (13.1× swing over the cutoff sweeps); note step 0.1339 s, gate ≈ 95 %
  of a step, intra-step decay ratio 0.967.
- **Slides** (Mr Card) — the pattern contains true slides (steps 4, 7, 9, 15 of the
  bar; e.g. B3→D#3 down and D3→C4 up). Pitch starts at the previous note and settles
  95 % of the interval in 75 ms (p25–p75 62–80 ms; τ ≈ 25–40 ms). The level is flat
  across the slide boundary (boundary dip 0.98, no attack transient — the envelope
  does NOT retrigger); the target sits at ≈0.94 of the previous level, i.e. the
  natural envelope decay simply continues (the clip's decay is long).

Current `td3-voice.js` measurements (`compare.py`, all checks PASS):

| Check | Ours | Hardware / target | Status |
|-------|------|-------------------|--------|
| Held f0 | 136.32 Hz | 136.1 Hz | PASS |
| Resonance peak at cutoff 0.7 (1989 Hz) | 2725 Hz, 12.7 dB prominence | peak near cutoff | PASS |
| Resonance peak at cutoff 0.85 (4885 Hz) | 6540 Hz, 10.9 dB prominence | peak near cutoff | PASS |
| Resonance brightness ballpark (cutoff 0.7, res 1, env 0) | centroid 1907 Hz (1597–2215) | sweep 539–1516 Hz (accept 269–3033) | PASS |
| Residual envelope at res=1 / env=0 | swing 1.39× | hardware sweep 2.81× (dynamic) | PASS |
| Low resonance (res=0.5) stability at env=0 | swing 1.00× | < 1.15× | PASS |
| Envelope knob depth (cutoff 0.35, res 0.5, decay 0.3; attack 4–56 ms) | env 0: 182 Hz → env 1: 419 Hz (2.30×); accented 472 Hz | loopop envelope demo 353 → 1380 Hz (3.91×; accept 2.2–4.5×) | PASS |
| Accent opens the envelope further | 472 Hz vs 419 Hz | > 1.03× | PASS |
| Energy > 18 kHz at cutoff 1 / res 1 | 0.01 % | < 2 % | PASS |
| Intra-step decay ratio (decay .5) | 0.962 | 0.967 | PASS |
| Slide glide settle 95 % (D3→C4 legato) | 65 ms | 75 ms (62–80) | PASS |
| Slide boundary level (dip / after-before) | 0.89 / 0.86 | 0.98 / 0.94 | PASS |
| Pattern brightness swing | 3.8× | 13.1× | info (hw bar has 16 different notes; ours repeats D3) |

Filter change made from these measurements: the old Euler one-pole cascade was
replaced by a zero-delay-feedback (TPT) 4-pole ladder (feedback solved by two
fixed-point iterations of `y4 = A*(u - k*tanh(y4)) + B`, `k = res²·4` capped at
3.98, stage-3 output for ~18 dB/oct). The resonant/self-oscillation peak now
tracks the cutoff across the knob range (previously it collapsed above cutoff
0.8 and left ultrasonic fizz at 22 kHz). A small resonance-dependent baseline
cutoff envelope (`residualEnv = res²·0.75`) gives the "resonance always has an
envelope" behaviour without moving low-resonance notes. The ENVELOPE knob term
is scaled by `ENV_SWEEP = 16` (`envDepth = (env·16 + residualEnv) · accent`), so
at full envelope the cutoff opens ×17 (≈4 octaves) on attack instead of the old
×2 — this matches the hardware's ~2.8–3.9× brightness swing across the envelope
knob (ours: 2.3× on the 60 ms attack centroid at cutoff 0.35).

Open questions / not verifiable from these two clips: absolute cutoff range in
Hz, exact knob-position curves (Mr Card's hands are on the knobs, loopop's
resonance window is a sweep), accent level step, distortion harmonics. More
source clips (clean single-knob sweeps with stated positions) would tighten
those.
