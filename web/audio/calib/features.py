#!/usr/bin/env python3
"""Spectral/envelope feature extraction for TD-3 reference audio & our renders.

Shared by extract_targets.py (hardware) and compare.py (our voice).
Pure numpy + stdlib wave.
"""
import sys
import json
import wave
import numpy as np


def load_wav(path):
    w = wave.open(path)
    sr = w.getframerate()
    ch = w.getnchannels()
    x = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(np.float64) / 32768.0
    if ch > 1:
        x = x.reshape(-1, ch).mean(axis=1)
    return x, sr


def f0_harmonic(seg, sr, fmin=35.0, fmax=600.0):
    """Autocorrelation f0 + normalised peak height (harmonicity 0..1)."""
    seg = seg - seg.mean()
    if len(seg) < 64 or np.sqrt((seg ** 2).mean()) < 1e-5:
        return 0.0, 0.0
    c = np.correlate(seg, seg, "full")[len(seg) - 1:]
    c = c / (c[0] + 1e-12)
    lo, hi = int(sr / fmax), min(len(c) - 2, int(sr / fmin))
    if hi <= lo + 2:
        return 0.0, 0.0
    i = int(np.argmax(c[lo:hi]))
    lag = lo + i
    lagf = float(lag)
    if 1 <= i < (hi - lo - 1):
        a, b, d = c[lag - 1], c[lag], c[lag + 1]
        den = a - 2 * b + d
        if abs(den) > 1e-12:
            lagf = lag + 0.5 * (a - d) / den
    return sr / lagf, float(c[lag])


def spectral_features(frame, sr):
    """Centroid, spectral envelope 'cutoff' (highest f within 13 dB of peak
    of the boxcar-smoothed power spectrum), resonance prominence (peak above
    smoothed envelope, dB) and its frequency."""
    n = min(len(frame), 16384)
    fr = frame[:n]
    if len(fr) < 512:
        return {"centroid": 0, "cut20": 0, "prom_db": 0, "prom_hz": 0, "rms": 0}
    sp = np.abs(np.fft.rfft(fr * np.hanning(len(fr)))) ** 2
    f = np.fft.rfftfreq(len(fr), 1.0 / sr)
    tot = sp.sum() + 1e-20
    cen = float((f * sp).sum() / tot)
    k = max(1, int(80 / (f[1] - f[0])))
    sm = np.convolve(sp, np.ones(k) / k, mode="same")
    band = (f > 60) & (f < 8000)
    idx = np.where(band)[0]
    ratio = sp / (sm + 1e-20)
    j = idx[np.argmax(ratio[idx])]
    prom = float(10 * np.log10(ratio[j] + 1e-20))
    sdb = 10 * np.log10(sm / (sm.max() + 1e-20) + 1e-20)
    above = np.where(sdb > -13)[0]
    cut = float(f[above[-1]]) if len(above) else 0.0
    return {"centroid": round(cen, 1), "cut20": round(cut, 1),
            "prom_db": round(prom, 2), "prom_hz": round(float(f[j]), 1),
            "rms": round(float(np.sqrt((fr ** 2).mean())), 4)}


def analyze_windows(x, sr, win=0.25, hop=0.25, start=0.0, end=None, min_rms=0.004):
    """Sliding-window features; returns list of dicts."""
    end = len(x) / sr if end is None else end
    N = int(win * sr)
    step = int(hop * sr)
    rows = []
    i = int(start * sr)
    while i + N <= int(end * sr) and i + N <= len(x):
        fr = x[i:i + N]
        rms = float(np.sqrt((fr ** 2).mean()))
        if rms >= min_rms:
            f0, h = f0_harmonic(fr[:int(0.12 * sr)] if N > int(0.12 * sr) else fr, sr)
            sf = spectral_features(fr, sr)
            rows.append({"t": round(i / sr, 2), "f0": round(f0, 1), "harm": round(h, 2), **sf})
        i += step
    return rows


def summarize(rows, keys=("centroid", "cut20", "prom_db", "prom_hz", "f0", "harm", "rms")):
    out = {"n": len(rows)}
    if not rows:
        return out
    for k in keys:
        vals = np.array([r[k] for r in rows], dtype=float)
        out[k] = {"median": round(float(np.median(vals)), 3), "min": round(float(vals.min()), 3),
                  "max": round(float(vals.max()), 3)}
    return out


if __name__ == "__main__":
    path = sys.argv[1]
    win = float(sys.argv[2]) if len(sys.argv) > 2 else 0.25
    x, sr = load_wav(path)
    rows = analyze_windows(x, sr, win=win, hop=win)
    print(json.dumps(summarize(rows), indent=1))
    if len(sys.argv) > 3:
        json.dump(rows, open(sys.argv[3], "w"), indent=1)
