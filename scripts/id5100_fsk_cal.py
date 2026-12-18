#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Calibrate the ID-5100's FSK levers with a HackRF (alt-modulation-options.md
experiment E2), in short key-ups.

Three levers, each measured from the carrier's frequency as a HackRF hears
it (Hz per count is relative: the HackRF's own ppm error cancels):

- refc: the TCXO trim (SUB reg 0x1C / 0x1D). Each key-up holds the centre,
  then centre + d, then centre - d (d = 10, 20, 30, 40 counts): Hz per count,
  linearity, monotonicity, settling, drift between key-ups;
- da: DA0 (the modulator D/A): one key-up stepping it +A then -A: Hz per
  count and the coupling's time constant;
- dsp: the id5100-dsp firmware's TX DAC on the DV path (when the radio has
  it): a step table (0, +L, -L, 0) for Hz per DAC count and the DV path's
  time constant, then a 1 kHz square wave for its gain there.

Every key-up is at Low and lasts at most --max-key seconds (2 s; the radio's
own ceiling is set to the next whole second as a backstop). The HackRF never
gets its RF amp, and its gains stay low (--lna <= 16, --vga <= 20): the
bench is radio -> 50 dB / 50 W pad -> HackRF, about -13 dBm at the HackRF at
Low. A capture with more than 0.1 % of its samples clipped is a NO-GO.

The result is this unit's: it goes to the calibration store under the unit
id the radio reports (fsk id: its factory calibration block's CRC), by
default ~/.config/openrtx-digimodes/id5100-<crc>.json, or --cal <path>.
Nothing is ever assumed for a lever that was not measured. --push sends the
values to the radio (fsk par; not persistent: the tools send them again
from the store before each run).

--dry-run runs the whole procedure against a simulated radio and HackRF
(digimodes/sim.py, made-up values) in a few seconds: no serial port, no
HackRF.

Run with: uv run --with pyserial --with numpy scripts/id5100_fsk_cal.py \\
    --port /dev/cu.usbserial-XXXX --freq 144175000 --push
"""
import argparse
import json
import math
import os
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import id5100_digimodes as dm  # noqa: E402
from digimodes.calstore import CalStore  # noqa: E402
from digimodes.core import Table  # noqa: E402
from digimodes.radios.id5100 import Id5100, band_of  # noqa: E402

MAX_LNA = 16
MAX_VGA = 20
CLIP_LIMIT = 0.001


class RealClock:
    @staticmethod
    def now():
        return time.time()

    @staticmethod
    def sleep(s):
        time.sleep(max(0.0, s))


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


def seg_freq(x, fs, start, t0, t1):
    """The carrier's mean frequency (Hz) between two times: the strongest
    line, then the slope of its unwrapped phase."""
    a, b = int(round((t0 - start) * fs)), int(round((t1 - start) * fs))
    z = x[max(0, a):max(0, b)]
    if len(z) < fs * 0.05:
        return float("nan"), -200.0
    f0, lvl = dm.peak_freq(z, fs, -40000, 40000)
    y = z * np.exp(-2j * np.pi * f0 * np.arange(len(z)) / fs)
    k = 60                                   # 2 kHz
    y = y[:len(y) // k * k].reshape(-1, k).mean(axis=1)
    ph = np.unwrap(np.angle(y))
    slope = np.polyfit(np.arange(len(ph)) / (fs / k), ph, 1)[0]
    return float(f0 + slope / (2 * np.pi)), float(lvl)


class Bench:
    """The radio, the HackRF, the clock and the event log of one run."""

    def __init__(self, radio, stream, clock, freq, max_key):
        self.radio, self.stream, self.clock = radio, stream, clock
        self.freq, self.max_key = freq, max_key
        self.band = band_of(freq)
        self.events = []                         # (time, kind, value)

    def mark(self, kind, value=None):
        self.events.append((self.clock.now(), kind, value))

    def keyed(self, t_key):
        """Seconds keyed so far."""
        return self.clock.now() - t_key


def run_refc(bench, centre, steps, dwell):
    """One short key-up per step size: centre, +d, -d."""
    r, ck = bench.radio, bench.clock
    keys = []
    for d in steps:
        if centre + d > 255 or centre - d < 0:
            continue
        r.cal_key(bench.freq)
        t_key = ck.now()
        bench.mark("key", d)
        seq = [("c", centre), ("p", centre + d), ("m", centre - d)]
        marks = []
        for name, v in seq:
            if name != "c":
                r.cal_set(coarse=v)
            marks.append((ck.now(), name, v))
            ck.sleep(dwell)
        end = r.cal_unkey()
        bench.mark("unkey", str(end))
        if bench.keyed(t_key) > bench.max_key + 0.3:
            dm.log(f"key-up lasted {bench.keyed(t_key):.2f} s (> {bench.max_key})")
        keys.append((d, marks, ck.now()))
        ck.sleep(0.5)
    return keys


def analyse_refc(bench, keys, x, start, centre, settle_s):
    fs = dm.STAGE1_RATE
    points, centres, settles = [], [], []
    for d, marks, t_end in keys:
        times = [m[0] for m in marks] + [t_end]
        f = {}
        for (t, name, v), t_next in zip(marks, times[1:]):
            f[name], _ = seg_freq(x, fs, start, t + settle_s, t_next - 0.03)
        if any(math.isnan(v) for v in f.values()):
            continue
        centres.append(f["c"])
        points += [(0, 0.0), (d, f["p"] - f["c"]), (-d, f["m"] - f["c"])]
        # Settling: the 4 kHz trace across the +d step, within a tenth of
        # the change or three times the noise, whichever is wider
        t_p = marks[1][0]
        a = int((t_p - 0.05 - start) * fs)
        z = x[max(0, a):a + int(0.25 * fs)]
        if len(z) and d == max(k[0] for k in keys):
            lo, hi = sorted((f["c"], f["p"]))
            tr = dm.freq_trace(z, fs, (lo + hi) / 2, bw_hz=(hi - lo) / 2 + 300, out_rate=4000)
            noise = float(np.std(tr[20:180]))
            seg = tr[200:len(tr) - 100]  # the FFT filter wraps at the ends
            tol = max(0.1 * abs(f["p"] - f["c"]), 3 * noise)
            ok = np.abs(seg - f["p"]) <= tol
            bad = np.nonzero(~ok)[0]
            settles.append(0.0 if len(bad) == 0 else 1000.0 * (bad[-1] + 1) / 4000
                           if bad[-1] < len(seg) - 40 else None)
    if len(points) < 6:
        return None
    res = fit_refc(points)
    k = abs(res["hz_per_count"])
    res.update(points=points, drift_hz=centres[-1] - centres[0], centre=centre,
               range_hz=[-(centre * k), (255 - centre) * k],
               settle_ms=settles[0] if settles else None)
    return res


def run_da(bench, amp, dwell):
    r, ck = bench.radio, bench.clock
    r.cal_key(bench.freq)
    marks = [(ck.now(), 0)]
    ck.sleep(0.4)
    for v in (amp, -amp):
        r.cal_set(fine=v)
        marks.append((ck.now(), v))
        ck.sleep(dwell)
    end = r.cal_unkey()
    bench.mark("unkey", str(end))
    ck.sleep(0.5)
    return marks


def analyse_da(x, start, marks, centre_hz):
    fs = dm.STAGE1_RATE
    t0 = marks[0][0]
    a = int((t0 - start) * fs)
    z = x[max(0, a):a + int((marks[-1][0] - t0 + 0.6) * fs)]
    rate = 2000
    tr = dm.freq_trace(z, fs, centre_hz, bw_hz=600, out_rate=rate)
    fits, last = [], 0
    for t, v in marks[1:]:
        fits.append(fit_da(tr, rate, t - t0, v - last, window_s=0.55))
        last = v
    out = {"da_mhz": int(np.median([f["da_mhz"] for f in fits])),
           "tau_ms": (float(np.median([f["tau_ms"] for f in fits if f["tau_ms"]]))
                      if any(f["tau_ms"] for f in fits) else None),
           "steps": fits}
    if abs(np.median([f["jump_hz"] for f in fits])) < 0.5:
        out["da_mhz"] = 0
        out["note"] = "DA0 moved the carrier less than 0.5 Hz: left off"
    return out


DSP_PLACEHOLDER_MHZ = 1000    # 1 Hz per DAC count while calibrating: the
                              # levels below are DAC counts x 1000


def run_dsp(bench, level, step_s=0.5):
    """Two DSP key-ups: the step table, then a 1 kHz square wave."""
    r, ck = bench.radio, bench.clock
    try:
        r.check("fsk dsp", "fsk dsp")
    except RuntimeError as e:
        return {"skipped": f"no DSP FSK feature ({e})"}
    r.check(f"fsk par {bench.band} h {DSP_PLACEHOLDER_MHZ}", "fsk par")
    lv = [0, level * 1000, -level * 1000]
    n = int(round(step_s / 0.1))
    steps = Table("dcal", [0] * 3 + [1] * n + [2] * n + [0] * 3, [1] * (6 + 2 * n), 100000, 0,
                  levels_mhz=lv, unit_ns=100_000_000, path="fast")
    out = {}
    try:
        r.dsp_upload(steps)
        t_go = ck.now()
        ms = r.dsp_go(bench.freq, 0, lv, 100)
        end = r.wait_end(2 * ms / 1000 + 5)
        out["step"] = {"t_go": t_go, "ms": ms, "end": str(end), "ok": end.ok}
        ck.sleep(0.5)
        # 1 kHz: half-periods of 0.5 ms, 0.6 s
        sq = Table("dsq", [1, 2] * 600, [1] * 1200, 500, 0, levels_mhz=lv,
                   unit_ns=500_000, path="fast")
        r.dsp_upload(sq)
        t_go = ck.now()
        ms = r.dsp_go(bench.freq, 0, lv, 100)
        end = r.wait_end(2 * ms / 1000 + 5)
        out["square"] = {"t_go": t_go, "ms": ms, "end": str(end), "ok": end.ok, "hz": 1000}
    finally:
        r.check(f"fsk par {bench.band} h 0", "fsk par")
        r.dsp_release()
    ck.sleep(0.5)
    return out


def analyse_dsp(x, start, run, level, centre_hz):
    fs = dm.STAGE1_RATE
    if "step" not in run:
        return run
    out = {}
    st = run["step"]
    a = int((st["t_go"] - start) * fs)
    z = x[max(0, a):a + int((st["ms"] / 1000 + 0.4) * fs)]
    rate = 12000
    tr, mag = dm.freq_trace(z, fs, centre_hz, bw_hz=4000, out_rate=rate, magnitude=True)
    # Only where the carrier is: the noise around a key-up reads as any
    # frequency at all
    on = np.nonzero(mag > 0.3 * np.percentile(mag, 90))[0]
    if len(on) < rate // 2:
        out["note"] = "no carrier heard during the DSP step"
        out["dsp_mhz"] = 0
        return out
    tr = tr[on[0]:on[-1]]
    base = np.median(tr[int(0.03 * rate):int(0.25 * rate)])
    d = tr - base
    big = np.percentile(np.abs(d), 99)
    plus = np.nonzero(d > 0.5 * big)[0]
    minus = np.nonzero(d < -0.5 * big)[0]
    if len(plus) < 20 or len(minus) < 20 or big < 2:
        out["note"] = f"the DSP's step moved the carrier {big:.1f} Hz at most: no gain measured"
        out["dsp_mhz"] = 0
        return out
    # Each plateau's start (past a 10 ms settle) and its decay
    def plateau(idx):
        i0 = idx[0] + int(0.01 * rate)
        seg = d[i0:idx[-1]]
        first = float(np.median(seg[: int(0.03 * rate)]))
        last = float(np.median(seg[-int(0.03 * rate):]))
        return first, last, len(seg) / rate
    p0, p1, pl = plateau(plus)
    m0, m1, ml = plateau(minus)

    # The gain from the edges, each the change across it (the coupling
    # droops every plateau towards zero, so the levels alone would not do):
    # 0 -> +L (L), +L -> -L (2L), -L -> 0 (L)
    def around(i, before):
        w = int(0.01 * rate)
        g = int(0.004 * rate)
        seg = d[max(0, i - g - w):i - g] if before else d[i + g:i + g + w]
        return float(np.median(seg)) if len(seg) else 0.0
    e1 = around(plus[0], False) - around(plus[0], True)
    e2 = around(minus[0], True) - around(minus[0], False)
    e3 = around(minus[-1] + 1, False) - around(minus[-1] + 1, True)
    gain = (e1 + e2 + e3) / 4
    hz_per_count = gain / level
    out["edges_hz"] = [e1, e2, e3]
    tau = None
    if p1 != 0 and p0 != 0 and abs(p1) < abs(p0) and np.sign(p1) == np.sign(p0):
        tau = pl / math.log(p0 / p1)
    out.update(dsp_mhz=int(round(hz_per_count * 1000)), hz_per_count=hz_per_count,
               plus_hz=[p0, p1], minus_hz=[m0, m1],
               tau_ms=round(tau * 1000) if tau else None,
               symmetry_hz=p0 + m0)
    sq = run.get("square")
    if sq:
        a = int((sq["t_go"] - start) * fs)
        z = x[max(0, a):a + int((sq["ms"] / 1000 + 0.3) * fs)]
        tr, mag = dm.freq_trace(z, fs, centre_hz, bw_hz=8000, out_rate=24000,
                                magnitude=True)
        on = np.nonzero(mag > 0.3 * np.percentile(mag, 90))[0]
        sel = tr[on[0] + int(0.15 * 24000):on[-1] - int(0.05 * 24000)] if len(on) else tr[:0]
        if len(sel) > 2400:
            sel = sel - np.mean(sel)
            spec = np.abs(np.fft.rfft(sel * np.hanning(len(sel))))
            f = np.fft.rfftfreq(len(sel), 1 / 24000)
            i = np.argmin(np.abs(f - sq["hz"]))
            amp = 2 * spec[i - 2:i + 3].max() / (np.sum(np.hanning(len(sel))))
            g1k = amp * math.pi / 4 / level
            out["square_1k"] = {"hz_per_count": g1k,
                                "ratio_db": 20 * math.log10(abs(g1k / hz_per_count))
                                if hz_per_count else None}
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="the radio's [DATA] port (not with --dry-run)")
    ap.add_argument("--freq", type=int, required=True,
                    help="calibration carrier, on the 5 kHz grid, in 144-148 / 420-450 MHz")
    ap.add_argument("--levers", default="refc,da,dsp", help="any of refc,da,dsp")
    ap.add_argument("--steps", default="10,20,30,40", help="REFC counts either side, one key-up each")
    ap.add_argument("--dwell", type=float, default=0.45, help="s at each REFC value")
    ap.add_argument("--settle", type=float, default=0.08, help="s skipped after each move")
    ap.add_argument("--da", type=int, default=200, help="DA0 step, counts (0 skips DA0)")
    ap.add_argument("--dsp-level", type=int, default=4000, help="DSP step, TX DAC counts")
    ap.add_argument("--dev", type=int, help="SC-1445 reg 6 while keyed (DA0's gain)")
    ap.add_argument("--max-key", type=float, default=2.0, help="longest key-up, s (at most 2)")
    ap.add_argument("--lna", type=int, default=0, help=f"HackRF LNA dB, <= {MAX_LNA}")
    ap.add_argument("--vga", type=int, default=0, help=f"HackRF VGA dB, <= {MAX_VGA}")
    ap.add_argument("--cal", help="calibration file (default: the unit's in the store)")
    ap.add_argument("--out", help="also write this run's result here (JSON)")
    ap.add_argument("--push", action="store_true", help="send the result to the radio")
    ap.add_argument("--dry-run", action="store_true",
                    help="simulated radio and HackRF (digimodes/sim.py): no hardware")
    ap.add_argument("--log")
    args = ap.parse_args(argv)

    if args.max_key > 2.0 or args.max_key < 1.0:
        ap.error("--max-key is 1 to 2 s on this bench")
    if args.lna > MAX_LNA or args.vga > MAX_VGA:
        ap.error(f"HackRF gains stay low while the radio keys: --lna <= {MAX_LNA}, "
                 f"--vga <= {MAX_VGA}")
    if not args.dry_run and not args.port:
        ap.error("--port, or --dry-run")
    levers = set(args.levers.split(","))
    dwell = min(args.dwell, (args.max_key - 0.25) / 3)

    log = open(args.log, "a") if args.log else None
    if args.dry_run:
        from digimodes.sim import SimClock, SimConsole, SimHackrf
        clock = SimClock()
        console = SimConsole(clock)
        radio = Id5100("sim", log, ser=console)
        stream = SimHackrf(console, args.freq)
        cal_path = args.cal or os.path.join(os.environ.get("TMPDIR", "/tmp"),
                                            "digimodes-dry-run.json")
        if os.path.exists(cal_path) and not args.cal:
            os.remove(cal_path)
    else:
        clock = RealClock()
        radio = Id5100(args.port, log)
        stream = None
        cal_path = args.cal

    unit = radio.unit_id()
    store = CalStore(unit, cal_path, model="id5100")
    band = band_of(args.freq)
    centre = radio.centre(band)
    dm.log(f"unit {unit}, band {band}, REFC centre {centre}, store {store.path}"
           + (" (DRY RUN: simulated radio and HackRF)" if args.dry_run else ""))

    if stream is None:
        # amp=False always: never the RF amp with a transmitter on the bench
        stream = dm.HackrfStream(args.freq, args.lna, args.vga, amp=False)
        clock.sleep(1.5)                       # the HackRF's start-up
    bench = Bench(radio, stream, clock, args.freq, args.max_key)
    runs = {}
    try:
        if args.dev is not None:
            radio.check(f"fsk par {band} g {args.dev}", "fsk par")
        radio.check(f"fsk max {int(math.ceil(args.max_key))}")
        if "refc" in levers:
            runs["refc"] = run_refc(bench, centre, [int(s) for s in args.steps.split(",")], dwell)
        if "da" in levers and args.da:
            runs["da"] = run_da(bench, args.da, min(0.6, (args.max_key - 0.55) / 2))
        if "dsp" in levers:
            runs["dsp"] = run_dsp(bench, args.dsp_level)
        clock.sleep(0.3)
        x, start = stream.samples()
        clip = stream.clip_fraction()
    finally:
        stream.close()
        try:
            radio.check("fsk max 30")
            if args.dev is not None:
                radio.check(f"fsk par {band} g -1", "fsk par")
        except Exception as e:  # noqa: BLE001 - report, the run's result matters more
            dm.log(f"restoring the radio's values: {e}")

    result, verdicts = {"freq": args.freq, "clip_fraction": clip}, {}
    if clip > CLIP_LIMIT:
        verdicts["hackrf"] = (False, f"{100 * clip:.2f} % of the HackRF's samples clipped: "
                                     "more attenuation, or lower --lna/--vga")
    centre_hz = 0.0
    if "refc" in runs:
        refc = analyse_refc(bench, runs["refc"], x, start, centre, args.settle)
        result["refc"] = refc
        if refc:
            k = abs(refc["hz_per_count"])
            limit = 10.0 if band == "a" else 25.0
            ok = (refc["monotonic"] and k <= limit
                  and min(abs(refc["range_hz"][0]), refc["range_hz"][1]) >= 300
                  and (refc["settle_ms"] is None or refc["settle_ms"] < 5)
                  and abs(refc["drift_hz"]) < 2.0)
            verdicts["refc"] = (ok, f"{refc['hz_per_count']:+.3f} Hz/count, residual rms "
                                    f"{refc['residual_rms_hz']:.2f} Hz, monotonic "
                                    f"{refc['monotonic']}, range {refc['range_hz'][0]:.0f}.."
                                    f"{refc['range_hz'][1]:+.0f} Hz, settle {refc['settle_ms']} "
                                    f"ms, drift {refc['drift_hz']:+.2f} Hz")
            store.update(band, k_mhz=refc["k_mhz"], centre=None)
            centre_hz = float(np.median([f for f in
                                         [seg_freq(x, dm.STAGE1_RATE, start, m[0][0] + 0.1,
                                                   m[1][0] - 0.03)[0]
                                          for _, m, _ in runs["refc"]]]))
        else:
            verdicts["refc"] = (False, "no REFC plateaus measured (no carrier heard?)")
    if not centre_hz:
        centre_hz, _ = dm.peak_freq(x[-int(2 * dm.STAGE1_RATE):] if len(x) else x,
                                    dm.STAGE1_RATE, -40000, 40000) if len(x) else (0.0, 0)
    if "da" in runs:
        da = analyse_da(x, start, runs["da"], centre_hz)
        result["da"] = da
        verdicts["da"] = (True, f"{da['da_mhz']} mHz/count, tau {da['tau_ms']} ms"
                          + (f" ({da['note']})" if "note" in da else ""))
        store.update(band, da_mhz=da["da_mhz"],
                     tau_ms=int(da["tau_ms"]) if da.get("tau_ms") else 0,
                     deviation=args.dev)
    if "dsp" in runs:
        run = runs["dsp"]
        if "skipped" in run:
            result["dsp"] = run
            verdicts["dsp"] = (None, run["skipped"])
        else:
            dsp = analyse_dsp(x, start, run, args.dsp_level, centre_hz)
            result["dsp"] = dsp
            ok = bool(dsp.get("dsp_mhz")) and run["step"]["ok"]
            sq = dsp.get("square_1k") or {}
            if sq.get("ratio_db") is not None and abs(sq["ratio_db"]) > 3:
                ok = False
            verdicts["dsp"] = (ok, f"{dsp.get('dsp_mhz')} mHz/count, tau {dsp.get('tau_ms')} "
                                   f"ms, 1 kHz vs step {sq.get('ratio_db')} dB"
                                   + (f" ({dsp['note']})" if "note" in dsp else ""))
            if dsp.get("dsp_mhz"):
                store.update(band, dsp_mhz=dsp["dsp_mhz"], dsp_tau_ms=dsp.get("tau_ms") or 0)
    store.update(band, measured={k: v for k, v in result.items()}, freq=args.freq)
    path = store.save()
    if args.out:
        with open(args.out, "w") as f:
            json.dump(result, f, indent=1, default=float)

    if args.push:
        radio.apply_cal(store.band(band), band)
        print(radio.check(f"fsk par {band}", "fsk par"))

    print(json.dumps({"unit": unit, "band": band, "store": path,
                      **{k: v for k, v in store.band(band).items() if k != "measured"}}))
    all_ok = True
    for name, (ok, text) in verdicts.items():
        tag = "GO" if ok else ("SKIP" if ok is None else "NO-GO")
        print(f"{name}: {tag}: {text}")
        all_ok &= ok is not False
    print("E2 GO" if all_ok else "E2 NO-GO")
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
