#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Calibrate the ID-5100's FSK levers with a HackRF (alt-modulation-options.md
experiment E2).

The radio keys a calibration carrier at Low (fsk cal), this steps REFC (the
TCXO trim, SUB reg 0x1C / 0x1D) across its range and DA0 (the modulator
D/A) around mid-scale, while a HackRF records; the carrier's frequency at
each step gives Hz per REFC count (and its linearity, range, settling and
drift) and Hz per DA0 count with that path's time constant. The result
goes to a JSON file and, with --push, to the radio (fsk par).

Setup: the radio into a dummy load; the HackRF >= 40 dB down (an attenuator,
or just near the load). Hz per count is relative, so the HackRF's own ppm
error does not matter.

Run with: uv run --with pyserial --with numpy scripts/id5100_fsk_cal.py \\
    --port /dev/cu.usbserial-XXXX --freq 144175000 --out fsk_cal.json --push
"""
import argparse
import json
import os
import re
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import id5100_digimodes as dm  # noqa: E402


def fit_refc(points):
    """REFC points [(trim, Hz)]: Hz per count, linearity, monotonicity."""
    trims = np.array([p[0] for p in points], dtype=float)
    hz = np.array([p[1] for p in points], dtype=float)
    slope, icpt = np.polyfit(trims, hz, 1)
    res = hz - (slope * trims + icpt)
    order = np.argsort(trims)
    d = np.diff(hz[order])
    uniq = np.diff(trims[order]) > 0
    mono = bool(np.all(d[uniq] > 0) or np.all(d[uniq] < 0))
    return {"hz_per_count": float(slope), "k_mhz": int(round(slope * 1000)),
            "residual_rms_hz": float(np.sqrt(np.mean(res ** 2))),
            "residual_max_hz": float(np.max(np.abs(res))), "monotonic": mono}


def fit_da(trace, rate, t_step, step_counts, window_s=1.2):
    """A DA0 step: the jump just after it (Hz per count) and the decay time
    constant of a first-order high-pass (ms), from a frequency trace."""
    a = int(t_step * rate)
    pre = np.median(trace[max(0, a - int(0.2 * rate)):a])
    seg = trace[a:a + int(window_s * rate)] - pre
    t = np.arange(len(seg)) / rate
    # The jump: the median from 5 to 25 ms (past REFMOD/VCO settling)
    j = seg[(t >= 0.005) & (t <= 0.025)]
    jump = float(np.median(j)) if len(j) else float(seg[0])
    tau = None
    sel = (t >= 0.02) & (np.abs(seg) > 0.1 * abs(jump)) & (np.sign(seg) == np.sign(jump))
    if sel.sum() > 5 and jump != 0:
        y = np.log(np.abs(seg[sel]))
        slope, _ = np.polyfit(t[sel], y, 1)
        if slope < 0:
            tau = float(-1000.0 / slope)
    return {"jump_hz": jump, "da_mhz": int(round(jump / step_counts * 1000)) if step_counts else 0,
            "tau_ms": tau}


def settle_ms(trace, rate, t_step, before, after):
    """Time after a step for the carrier to get within 10% of the change."""
    a = int(t_step * rate)
    seg = trace[a:a + int(0.2 * rate)]
    tol = 0.1 * abs(after - before)
    ok = np.abs(seg - after) <= tol
    for i in range(len(ok)):
        if ok[i:].all():
            return 1000.0 * i / rate
    return None


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True)
    ap.add_argument("--freq", type=int, required=True,
                    help="calibration carrier, on the 5 kHz grid, in 144-148 / 420-450 MHz")
    ap.add_argument("--span", type=int, default=40, help="REFC counts either side of the centre")
    ap.add_argument("--step", type=int, default=10)
    ap.add_argument("--settle", type=float, default=0.3, help="s after each step")
    ap.add_argument("--dwell", type=float, default=0.6, help="s measured at each step")
    ap.add_argument("--da", type=int, default=200, help="DA0 step, counts (0 skips DA0)")
    ap.add_argument("--dev", type=int, help="SC-1445 reg 6 while keyed (DA0's gain)")
    ap.add_argument("--max", type=int, default=45, help="key-up ceiling, s")
    ap.add_argument("--lna", type=int, default=16)
    ap.add_argument("--vga", type=int, default=20)
    ap.add_argument("--amp", action="store_true")
    ap.add_argument("--out", default="fsk_cal.json")
    ap.add_argument("--push", action="store_true", help="send the result to the radio")
    ap.add_argument("--log")
    args = ap.parse_args(argv)

    band = "a" if args.freq < 400000000 else "b"
    radio = dm.Radio(args.port, open(args.log, "a") if args.log else None)
    r = radio.check(f"fsk par {band}", "fsk par")
    centre = int(re.search(r" c (\d+)", r).group(1))
    trims = [centre] + [v for v in range(centre - args.span, centre + args.span + 1, args.step)
                        if 0 <= v <= 255] + [centre]

    stream = dm.HackrfStream(args.freq, args.lna, args.vga, args.amp)
    events = []                                    # (wall time, kind, value)
    try:
        time.sleep(1.5)                            # the HackRF's start-up
        if args.dev is not None:
            radio.check(f"fsk par {band} g {args.dev}", "fsk par")
        radio.check(f"fsk max {args.max}")
        radio.check(f"fsk cal {args.freq}")
        time.sleep(0.5)
        for v in trims:
            radio.check(f"fsk trim {v}")
            events.append((time.time(), "trim", v))
            time.sleep(args.settle + args.dwell)
        if args.da:
            radio.check(f"fsk trim {centre}")
            time.sleep(0.5)
            for d in (args.da, 0, -args.da, 0):
                radio.check(f"fsk da {d}")
                events.append((time.time(), "da", d))
                time.sleep(1.5)
        radio.check("fsk stop")
        end = radio.wait_end(3)
        dm.log(end)
        time.sleep(0.5)
        x, start = stream.samples()
    finally:
        stream.close()
        if args.dev is not None:
            radio.check(f"fsk par {band} g -1", "fsk par")

    fs = dm.STAGE1_RATE
    points = []
    for t, kind, v in events:
        if kind != "trim":
            continue
        a = int((t + args.settle - start) * fs)
        seg = x[a:a + int(args.dwell * fs)]
        f, lvl = dm.peak_freq(seg, fs, -4000, 4000)
        points.append((v, float(f)))
        dm.log(f"REFC {v:3d}: {f:+9.2f} Hz ({lvl:.0f} dB)")
    refc = fit_refc(points[1:-1])
    refc["drift_hz"] = points[-1][1] - points[0][1]
    lo, hi = min(p[1] for p in points), max(p[1] for p in points)
    k = abs(refc["hz_per_count"])
    refc["range_hz"] = [-(centre * k), (255 - centre) * k]

    # Settling and DA0, from the instantaneous frequency at 2 kHz
    rate = 2000
    trace = dm.freq_trace(x, fs, (lo + hi) / 2, bw_hz=(hi - lo) / 2 + 400, out_rate=rate)
    settles = []
    prev = None
    for (t, kind, v), p in zip([e for e in events if e[1] == "trim"], points):
        if prev is not None and prev[1] != p[1]:
            s = settle_ms(trace, rate, t - start, prev[1], p[1])
            if s is not None:
                settles.append(s)
        prev = p
    refc["settle_ms"] = float(np.median(settles)) if settles else None

    da = {}
    das = [e for e in events if e[1] == "da"]
    if das:
        fits = []
        last = 0
        for t, _, d in das:
            if d != last:
                fits.append(fit_da(trace, rate, t - start, d - last))
            last = d
        da = {"da_mhz": int(np.median([f["da_mhz"] for f in fits])),
              "tau_ms": (float(np.median([f["tau_ms"] for f in fits if f["tau_ms"]]))
                         if any(f["tau_ms"] for f in fits) else None),
              "steps": fits}
        # Too weak to help: fewer than 0.5 Hz for the whole step
        if abs(np.median([f["jump_hz"] for f in fits])) < 0.5:
            da["da_mhz"] = 0
            da["note"] = "DA0 moved the carrier less than 0.5 Hz: left off"

    result = {"freq": args.freq, "k_mhz": refc["k_mhz"], "centre": None,
              "da_mhz": da.get("da_mhz", 0), "tau_ms": int(da["tau_ms"]) if da.get("tau_ms") else 0,
              "deviation": args.dev, "refc": refc, "refc_points": points, "da": da,
              "stock_centre": centre, "date": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}
    allcal = json.load(open(args.out)) if os.path.exists(args.out) else {}
    allcal[band] = result
    json.dump(allcal, open(args.out, "w"), indent=1)

    # E2's go criteria for the FSK modes (alt-modulation-options.md 6)
    limit = 10.0 if band == "a" else 25.0
    go = (refc["monotonic"] and k <= limit and min(abs(refc["range_hz"][0]), refc["range_hz"][1]) >= 300
          and (refc["settle_ms"] is None or refc["settle_ms"] < 5))
    print(json.dumps({k2: result[k2] for k2 in ("k_mhz", "da_mhz", "tau_ms")}))
    print(f"REFC {refc['hz_per_count']:+.3f} Hz/count, residual rms {refc['residual_rms_hz']:.2f} Hz "
          f"max {refc['residual_max_hz']:.2f}, monotonic {refc['monotonic']}, range "
          f"{refc['range_hz'][0]:.0f}..{refc['range_hz'][1]:+.0f} Hz, settle {refc['settle_ms']} ms, "
          f"drift {refc['drift_hz']:+.2f} Hz")
    print("E2 GO" if go else "E2 NO-GO")
    if args.push:
        radio.set_params(band, {"k_mhz": result["k_mhz"], "da_mhz": result["da_mhz"],
                                "tau_ms": result["tau_ms"]})
        print(radio.check(f"fsk par {band}", "fsk par"))
    return 0 if go else 1


if __name__ == "__main__":
    sys.exit(main())
