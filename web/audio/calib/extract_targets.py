#!/usr/bin/env python3
"""Extract hardware reference targets from the two captured TD-3 demo clips.

Input (not committed — re-capture with the notes in README.md):
  <rawdir>/mrcard_0_80.wav       Mr. Card Synths, "Behringer TD-3 Cutoff & Resonance | Acid Filter Demo"
  <rawdir>/loopop_310_415.wav    loopop, "BEHRINGER TD-3 Review & tutorial" 5:10-6:55

Writes hardware_targets.json next to this script.
"""
import json
import os
import sys
import numpy as np
from features import load_wav, analyze_windows, summarize, f0_harmonic, spectral_features

HERE = os.path.dirname(os.path.abspath(__file__))
RAW = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("TD3_CALIB_RAW", "/opt/data/td3-calib/raw")
STEP = 0.1339          # 16th note at ~112 BPM (Mr Card pattern, from onset autocorrelation)
BAR = 16 * STEP


def clean_windows(x, sr, a, b, expect_f0=136.4, tol=2.0, hmin=0.80):
    rows = analyze_windows(x, sr, win=0.25, hop=0.25, start=a, end=b)
    return [r for r in rows if r["harm"] > hmin and abs(r["f0"] - expect_f0) < tol]


def main():
    targets = {
        "source": {
            "mrcard": {"url": "https://www.youtube.com/watch?v=i1KEcB121Tg",
                       "title": "Behringer TD-3 Cutoff & Resonance | Acid Filter Demo (No Talking) - Mr. Card Synths",
                       "file": "mrcard_0_80.wav", "window": "0:00-1:20 of the video",
                       "audio_chain": "API 3124 pre -> Apogee Symphony, 'No EQ, no compression' (description)"},
            "loopop": {"url": "https://www.youtube.com/watch?v=fcC572m8rHs",
                       "title": "BEHRINGER TD-3 Review & tutorial // vs TB-303, RE-303 and x0xb0x - loopop",
                       "file": "loopop_310_415.wav", "window": "5:10-6:55 of the video (Filter & resonance / Envelope chapters)",
                       "audio_chain": "direct, narration overlaps some demos"},
        },
        "targets": {},
    }
    T = targets["targets"]

    # ---------- Mr Card pattern ----------
    p = os.path.join(RAW, "mrcard_0_80.wav")
    if os.path.exists(p):
        x, sr = load_wav(p)
        # bar centroids over the whole clip
        bars = []
        nb = int((len(x) / sr) / BAR)
        for bi in range(nb):
            seg = x[int(bi * BAR * sr):int((bi + 1) * BAR * sr)]
            if len(seg) < BAR * sr * 0.9:
                break
            bars.append((bi, spectral_features(seg[:16384], sr)["centroid"]))
        cens = np.array([c for _, c in bars])
        lo = float(np.median(cens[cens <= np.percentile(cens, 25)]))
        hi = float(np.median(cens[cens >= np.percentile(cens, 75)]))
        T["mrcard_pattern"] = {
            "desc": "16-step acid pattern, hand sweeping CUTOFF/RESONANCE; saw wave, distortion off (frames at 0:00)",
            "step_s": STEP, "bar_s": round(BAR, 4),
            "bar_centroid_low_median": round(lo, 1), "bar_centroid_high_median": round(hi, 1),
            "centroid_swing_ratio": round(hi / max(lo, 1), 2),
            "n_bars": len(bars),
            "note": "bar centroids are whole-bar (16-note) features; low/high groups are the 25th/75th percentile medians over the clip",
        }
        # per-step gate length + intra-step envelope flatness (loud bars, good SNR)
        ratios = []
        for bi in [2, 3, 4, 13, 14, 24, 33, 34]:
            for s in range(16):
                a = int((bi * BAR + s * STEP) * sr)
                seg = x[a:a + int(STEP * sr)]
                if len(seg) < int(STEP * sr * 0.9):
                    continue
                r1 = np.sqrt((seg[int(0.015 * sr):int(0.045 * sr)] ** 2).mean())
                r2 = np.sqrt((seg[int(0.080 * sr):int(0.120 * sr)] ** 2).mean())
                if r1 > 0.02:
                    ratios.append(r2 / r1)
        T["mrcard_pattern"]["intra_step_decay_ratio"] = round(float(np.median(ratios)), 3) if ratios else None
        T["mrcard_pattern"]["intra_step_decay_ratio_n"] = len(ratios)
        # gate length as a fraction of the 16th-note step (last 5 ms block above 25% of step max)
        fracs = []
        for bi in [2, 3, 4, 13, 14, 24, 33, 34]:
            for si in range(16):
                a = int((bi * BAR + si * STEP) * sr)
                seg = x[a:a + int(STEP * sr)]
                if len(seg) < int(STEP * sr * 0.9):
                    continue
                w5 = int(0.005 * sr)
                e = np.array([np.sqrt((seg[i:i + w5] ** 2).mean()) for i in range(0, len(seg) - w5, w5)])
                if e.max() < 0.02:
                    continue
                above = np.where(e > 0.25 * e.max())[0]
                fracs.append((above[-1] + 1) * 0.005 / STEP)
        T["mrcard_pattern"]["gate_fraction_of_step"] = round(float(np.median(fracs)), 3) if fracs else None

        # ---- slide measurements -------------------------------------------------
        # Detect glide steps: pitch at +20 ms vs +110 ms of a step differs > 2 semitones.
        def _f0(seg):
            seg = seg - seg.mean()
            if np.sqrt((seg ** 2).mean()) < 0.01:
                return 0.0
            c = np.correlate(seg, seg, "full")[len(seg) - 1:]
            c = c / (c[0] + 1e-12)
            a, b = int(sr / 500), int(sr / 50)
            i = int(np.argmax(c[a:b]))
            return float(sr / (a + i)) if c[a + i] >= 0.4 else 0.0

        loud_bars = [2, 3, 4, 5, 13, 14, 15, 23, 24]
        settle, tau_est, lvl_ratio, bd_dip = [], [], [], []
        glide_steps = set()
        for b in loud_bars:
            for st in range(16):
                t0 = b * BAR + st * STEP
                p_early = _f0(x[int((t0 + 0.02) * sr):int((t0 + 0.045) * sr)])
                p_late = _f0(x[int((t0 + 0.10) * sr):int((t0 + 0.125) * sr)])
                if p_early > 0 and p_late > 0 and abs(12 * np.log2(p_late / p_early)) > 2.0:
                    glide_steps.add(st)
                    ts = np.arange(0.005, STEP - 0.02, 0.005)
                    ps = [_f0(x[int((t0 + t) * sr):int((t0 + t + 0.025) * sr)]) for t in ts]
                    ps = [p for p in ps if p > 0]
                    if len(ps) < 10:
                        continue
                    start, target = ps[0], np.median(ps[-4:])
                    if abs(target - start) < 15:
                        continue
                    prog = [(p - start) / (target - start) for p in ps]
                    idx = [k for k, v in enumerate(prog) if v > 0.95]
                    if idx:
                        settle.append(ts[idx[0]] * 1000)
                    fit = [(t * 1000) / max(1e-6, -np.log(max(1e-6, 1 - v))) for t, v in zip(ts, prog) if 0.1 < v < 0.8]
                    if fit:
                        tau_est.append(float(np.median(fit)))
                    blocks = [np.sqrt((x[int((t0 + dt) * sr):int((t0 + dt) * sr) + 480] ** 2).mean())
                              for dt in np.arange(-0.04, 0.05, 0.01)]
                    before, after = np.median(blocks[:3]), np.median(blocks[5:])
                    if before > 0.01 and after > 0.01:
                        lvl_ratio.append(float(after / before))
                        bd_dip.append(float(min(blocks[2:5]) / min(before, after)))
        if settle:
            T["mrcard_pattern"]["slides"] = {
                "glide_steps_detected": sorted(int(g) for g in glide_steps),
                "settle_95_ms_median": round(float(np.median(settle)), 1),
                "settle_95_ms_p25_p75": [round(float(v), 1) for v in np.percentile(settle, [25, 75])],
                "tau_ms_estimate": round(float(np.median(tau_est)), 1) if tau_est else None,
                "level_after_vs_before": round(float(np.median(lvl_ratio)), 3) if lvl_ratio else None,
                "boundary_dip_ratio": round(float(np.median(bd_dip)), 3) if bd_dip else None,
                "notes": "glide starts at the previous pitch and settles at the target; level is flat across the boundary (no envelope retrigger); the target is ~0.9 of the preceding level (natural decay continues)",
                "n_events": len(settle),
            }

    # ---------- loopop held-note demos ----------
    p = os.path.join(RAW, "loopop_310_415.wav")
    if os.path.exists(p):
        x, sr = load_wav(p)
        # "resonance cranked all the way up ... envelope all the way down ... cutoff all the way up"
        rows = clean_windows(x, sr, 6.0, 9.25)
        s = summarize(rows)
        s["settings"] = "narrated: cutoff all the way up, resonance all the way up, envelope all the way down, accent down, saw"
        T["loopop_res_max_env0"] = s
        # envelope knob demo windows ("when you turn up envelope that's how far the modulation of that decay motion")
        rows2 = clean_windows(x, sr, 35.0, 38.5)
        s2 = summarize(rows2)
        s2["settings"] = "envelope knob being raised during a held note (exact positions not stated per frame)"
        T["loopop_env_demo"] = s2
        # held note pitch across all clean windows of the clip
        allrows = clean_windows(x, sr, 0.0, len(x) / sr)
        f0s = np.array([r["f0"] for r in allrows])
        T["loopop_held_note_f0"] = {"median": round(float(np.median(f0s)), 2), "min": round(float(f0s.min()), 2),
                                    "max": round(float(f0s.max()), 2), "n_windows": len(allrows)}

    out = os.path.join(HERE, "hardware_targets.json")
    json.dump(targets, open(out, "w"), indent=1)
    print(json.dumps(targets["targets"], indent=1))
    print("wrote", out)


if __name__ == "__main__":
    main()
