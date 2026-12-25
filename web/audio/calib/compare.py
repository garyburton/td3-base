#!/usr/bin/env python3
"""Compare our TD3Voice renders against the hardware targets extracted from the
reference videos (hardware_targets.json).

Run from this directory:  python3 compare.py
Renders are produced by `node render.mjs --out out` (compare.py runs it).
Exit code 0 if every CHECK passes, 1 otherwise. `[info]` rows are informational.

What can and cannot be checked tightly:
 - The loopop resonance segment is a *dynamic* resonance/cutoff sweep (harmonic
   peak moves ~1-2.5 kHz, centroid 539-1516 Hz), not a fixed setting, so it is
   only used as a ballpark range (the cutoff 0.7 render is compared against it,
   since its resonant peak ~2 kHz matches that window).
 - Mr Card's pattern has 16 different notes and hands on the knobs; its bar
   centroid swing is directional only.
 - Pitch, intra-step decay ratio, resonance peak tracking, residual envelope at
   high resonance and ultrasonic junk are checked concretely.
"""
import json
import os
import subprocess
import sys
import numpy as np
from features import load_wav, analyze_windows, summarize, f0_harmonic, spectral_features

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")
TARGETS = json.load(open(os.path.join(HERE, "hardware_targets.json")))["targets"]
STEP = 0.1339
BAR = 16 * STEP
FAILED = []


def check(name, ok, detail=""):
    print(f"  [{'PASS' if ok else 'FAIL'}] {name} {detail}")
    if not ok:
        FAILED.append(name)


def info(name, detail):
    print(f"  [info] {name}: {detail}")


def held_summary(name, t0=0.75, t1=None, min_rms=1e-4):
    x, sr = load_wav(os.path.join(OUT, name + ".wav"))
    t1 = t1 if t1 is not None else (len(x) / sr - 0.25)
    rows = analyze_windows(x, sr, win=0.25, hop=0.25, start=t0, end=t1, min_rms=min_rms)
    return summarize(rows), x, sr


def band_share(x, sr, t0, t1, lo, hi):
    fr = x[int(t0 * sr):int(t1 * sr)]
    sp = np.abs(np.fft.rfft(fr * np.hanning(len(fr)))) ** 2
    f = np.fft.rfftfreq(len(fr), 1.0 / sr)
    return float(sp[(f >= lo) & (f < hi)].sum() / (sp.sum() + 1e-20))


def resonant_peak_near(x, sr, t0, t1, base_hz):
    """Peak of (power / smoothed power) in a +/-45 % window around base_hz."""
    fr = x[int(t0 * sr):int(t1 * sr)]
    sp = np.abs(np.fft.rfft(fr * np.hanning(len(fr)))) ** 2
    f = np.fft.rfftfreq(len(fr), 1.0 / sr)
    k = max(1, int(80 / (f[1] - f[0])))
    sm = np.convolve(sp, np.ones(k) / k, mode="same")
    m = (f > 0.55 * base_hz) & (f < 1.45 * base_hz) & (f < 16000)
    idx = np.where(m)[0]
    if not len(idx):
        return 0.0, 0.0
    j = idx[np.argmax(sp[idx])]
    prom = 10 * np.log10(sp[j] / (sm[j] + 1e-20) + 1e-20)
    return float(f[j]), float(prom)


def bar_centroids(x, sr):
    nb = int((len(x) / sr) / BAR)
    out = []
    for bi in range(nb):
        seg = x[int(bi * BAR * sr):int((bi + 1) * BAR * sr)]
        if len(seg) < BAR * sr * 0.9:
            break
        out.append(spectral_features(seg[:16384], sr)["centroid"])
    return np.array(out)


def step_decay_ratio(x, sr):
    ratios = []
    nb = int((len(x) / sr) / BAR)
    for bi in range(nb):
        for s in range(16):
            a = int((bi * BAR + s * STEP) * sr)
            seg = x[a:a + int(STEP * sr)]
            if len(seg) < int(STEP * sr * 0.9):
                continue
            r1 = np.sqrt((seg[int(0.015 * sr):int(0.045 * sr)] ** 2).mean())
            r2 = np.sqrt((seg[int(0.080 * sr):int(0.120 * sr)] ** 2).mean())
            if r1 > 0.001:
                ratios.append(r2 / r1)
    return float(np.median(ratios)) if ratios else 0.0


def main():
    print("rendering our scenarios ...")
    subprocess.run(["node", "render.mjs", "--out", OUT], check=True, stdout=subprocess.DEVNULL)

    # ---- 1. held-note pitch ------------------------------------------------
    print("\n1. Held-note pitch")
    hw_f0 = TARGETS["loopop_held_note_f0"]["median"]
    x, sr = load_wav(os.path.join(OUT, "held_c1_r0_e0.wav"))
    f0, h = f0_harmonic(x[int(0.5 * sr):int(0.5 * sr) + int(0.12 * sr)], sr)
    check("held f0 matches hardware note", abs(f0 - hw_f0) / hw_f0 < 0.03,
          f"(ours {f0:.2f} Hz, hw {hw_f0} Hz, harm {h:.2f})")

    # ---- 2. resonant peak tracks the cutoff across the knob range -----------
    print("\n2. Resonance peak tracks cutoff (res=1, env=0, held note)")
    for name, cut in [("held_c07_r1_e0", 0.7), ("held_c085_r1_e0", 0.85)]:
        base = 30 * 400 ** cut
        xx, ss = load_wav(os.path.join(OUT, name + ".wav"))
        pk, prom = resonant_peak_near(xx, ss, 1.0, 1.4, base)
        # ZDF ladder self-oscillation/peak lands slightly above cutoff; accept 0.7-1.5x
        ok = (0.7 * base <= pk <= 1.5 * base) and prom >= 2.0
        check(f"cutoff {cut} ({base:.0f} Hz): resonant peak near cutoff", ok,
              f"(peak {pk:.0f} Hz, prominence {prom:.1f} dB)")

    # ---- 3. resonance-demo brightness ballpark (dynamic hw sweep) -----------
    print("\n3. Resonance brightness ballpark (loopop dynamic resonance sweep)")
    tgt = TARGETS["loopop_res_max_env0"]
    ours, _, _ = held_summary("held_c07_r1_e0")
    c = ours["centroid"]
    lo, hi = 0.5 * tgt["centroid"]["min"], 2.0 * tgt["centroid"]["max"]
    info("hardware resonance sweep", f"centroid median={tgt['centroid']['median']:.0f} range {tgt['centroid']['min']:.0f}-{tgt['centroid']['max']:.0f} (harmonic peak ~1-2.5 kHz)")
    info("ours (cutoff 0.7, res 1, env 0)", f"centroid median={c['median']:.0f} range {c['min']:.0f}-{c['max']:.0f}")
    check("resonance brightness within hardware ballpark", lo <= c["median"] <= hi,
          f"(accept {lo:.0f}-{hi:.0f} Hz)")

    # ---- 4. residual cutoff envelope at high resonance ----------------------
    print("\n4. Residual cutoff envelope at high resonance (env knob = 0)")
    hw_swing = tgt["centroid"]["max"] / max(tgt["centroid"]["min"], 1)
    hi_sw = c["max"] / max(c["min"], 1)
    lo_sum, _, _ = held_summary("held_c1_r05_e0")
    lo_sw = lo_sum["centroid"]["max"] / max(lo_sum["centroid"]["min"], 1)
    info("hardware resonance sweep swing", f"{hw_swing:.2f}x (dynamic; resonance knob moved)")
    check("high resonance has cutoff motion without env knob", 1.15 <= hi_sw <= 3.5,
          f"(ours res=1 swing {hi_sw:.2f}x)")
    check("low resonance stays steady without env knob", lo_sw < 1.15,
          f"(ours res=0.5 swing {lo_sw:.2f}x)")

    # ---- 4b. envelope knob depth (loopop envelope demo) ---------------------
    print("\n4b. Envelope knob depth (cutoff 0.35, res 0.5, decay 0.3; attack 4-56 ms)")
    tgt_env = TARGETS.get("loopop_env_demo")
    a0, x0, s0 = held_summary("held_c035_r05_e0_d03")
    a1, x1, _ = held_summary("held_c035_r05_e1_d03")
    xa, _ = load_wav(os.path.join(OUT, "held_c035_r05_e1_d03_acc.wav"))

    def attack_centroid(xx, ss, t_gate):
        fr = xx[int((t_gate + 0.004) * ss):int((t_gate + 0.056) * ss)]
        sp = np.abs(np.fft.rfft(fr * np.hanning(len(fr)))) ** 2
        ff = np.fft.rfftfreq(len(fr), 1.0 / ss)
        return float((ff * sp).sum() / (sp.sum() + 1e-20))

    # gate is on from t=0 in these held scenarios
    c0 = attack_centroid(x0, s0, 0.0)
    c1 = attack_centroid(x1, s0, 0.0)
    c1a = attack_centroid(xa, s0, 0.0)
    if tgt_env:
        hw_lo, hw_hi = tgt_env["centroid"]["min"], tgt_env["centroid"]["max"]
        info("hardware envelope demo (loopop, held note, env knob raised)", f"centroid {hw_lo:.0f} -> {hw_hi:.0f} Hz (ratio {hw_hi / hw_lo:.2f}x)")
    ratio = c1 / max(c0, 1)
    check("envelope knob sweeps a wide brightness range", 2.2 <= ratio <= 4.5,
          f"(ours env0 attack {c0:.0f} Hz -> env1 {c1:.0f} Hz, ratio {ratio:.2f}x; accept 2.2-4.5x)")
    check("accent opens the envelope further", c1a > c1 * 1.03,
          f"(accented attack {c1a:.0f} Hz vs {c1:.0f} Hz)")

    # ---- 4c. slide glide (Mr Card hardware slides) --------------------------
    print("\n4c. Slide glide (D3 -> C4 legato at t=0.4 s)")
    tgt_slide = (TARGETS.get("mrcard_pattern") or {}).get("slides")
    xs, ss = load_wav(os.path.join(OUT, "slide_glide.wav"))
    ts = np.arange(0.30, 0.70, 0.005)
    ps = []
    for tt in ts:
        f0v, hh = f0_harmonic(xs[int(tt * ss):int((tt + 0.025) * ss)], ss)
        ps.append(f0v if (f0v > 0 and hh > 0.5) else 0.0)
    ps = np.array(ps)
    okmask = ps > 0
    start_p = float(np.median(ps[(ts >= 0.30) & (ts < 0.39) & okmask])) if np.any((ts >= 0.30) & (ts < 0.39) & okmask) else 0.0
    tgt_p = float(np.median(ps[(ts >= 0.60) & okmask])) if np.any((ts >= 0.60) & okmask) else 0.0
    settle_ms = None
    if start_p and tgt_p and abs(tgt_p - start_p) > 20:
        prog = (ps - start_p) / (tgt_p - start_p)
        hits = [tt for tt, v, ok in zip(ts, prog, okmask) if ok and tt >= 0.4 and v > 0.95]
        if hits:
            settle_ms = (hits[0] - 0.4) * 1000.0
    blocks = []
    for dt in np.arange(-0.04, 0.05, 0.01):
        seg = xs[int((0.4 + dt) * ss):int((0.4 + dt) * ss) + int(0.01 * ss)]
        blocks.append(float(np.sqrt((seg ** 2).mean())))
    before = float(np.median(blocks[:3])) if blocks else 0.0
    after = float(np.median(blocks[5:])) if blocks else 0.0
    dip = (min(blocks[2:5]) / min(before, after)) if before > 0 and after > 0 else 0.0
    lvl = after / before if before > 0 else 0.0
    if tgt_slide:
        info("hardware slides (Mr Card)", f"settle 95% {tgt_slide['settle_95_ms_median']} ms (p25-p75 {tgt_slide['settle_95_ms_p25_p75']}), boundary dip {tgt_slide['boundary_dip_ratio']}, level after/before {tgt_slide['level_after_vs_before']}")
    info("ours", f"settle 95% {settle_ms:.0f} ms, boundary dip {dip:.2f}, level after/before {lvl:.2f}")
    check("slide settles in the hardware time range", settle_ms is not None and 50 <= settle_ms <= 110,
          f"(ours {settle_ms:.0f} ms; accept 50-110 ms, hardware 75 ms)")
    check("slide boundary has no level dip and no retrigger boost", 0.7 <= dip <= 1.05 and 0.8 <= lvl <= 1.1,
          f"(dip {dip:.2f}, after/before {lvl:.2f})")

    # ---- 5. no ultrasonic junk ---------------------------------------------
    print("\n5. Ultrasonic junk at max cutoff / max resonance")
    x1, sr = load_wav(os.path.join(OUT, "held_c1_r1_e0.wav"))
    sh = band_share(x1, sr, 1.0, 1.4, 18000, 24000)
    check("energy above 18 kHz < 2 %", sh < 0.02, f"(ours {sh * 100:.2f} %)")

    # ---- 6. intra-step envelope decay (Mr Card) -----------------------------
    print("\n6. Intra-step envelope decay (gate ~95 % of a 16th note)")
    tgt6 = TARGETS["mrcard_pattern"]
    x6, sr = load_wav(os.path.join(OUT, "pulse_16_d3_mid.wav"))
    ours_decay = step_decay_ratio(x6, sr)
    hw_decay = tgt6.get("intra_step_decay_ratio")
    check("intra-step decay ratio close to hardware", hw_decay is not None and abs(ours_decay - hw_decay) <= 0.1,
          f"(ours {ours_decay:.3f}, hw {hw_decay:.3f})")

    # ---- 7. pattern brightness swing (informational) ------------------------
    print("\n7. Pattern brightness swing (Mr Card; directional)")
    lo_x, sr = load_wav(os.path.join(OUT, "pulse_16_d3_low.wav"))
    hi_x, _ = load_wav(os.path.join(OUT, "pulse_16_d3_high.wav"))
    lo_c = float(np.median(bar_centroids(lo_x, sr)))
    hi_c = float(np.median(bar_centroids(hi_x, sr)))
    info("hardware bar centroid swing", f"low={tgt6['bar_centroid_low_median']:.0f} high={tgt6['bar_centroid_high_median']:.0f} ratio={tgt6['centroid_swing_ratio']:.1f}x")
    info("ours D3-pulse swing", f"low={lo_c:.0f} high={hi_c:.0f} ratio={hi_c / max(lo_c, 1):.1f}x")
    info("note", "hardware bar has 16 different notes (fundamentals ~110-246 Hz); ours repeats D3, so this stays informational")

    print("\nDone." + ("" if not FAILED else f" {len(FAILED)} check(s) failed: {', '.join(FAILED)}"))
    sys.exit(0 if not FAILED else 1)


if __name__ == "__main__":
    main()
