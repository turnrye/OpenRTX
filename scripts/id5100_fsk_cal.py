#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Calibrate the ID-5100's FSK levers with a HackRF (alt-modulation-options.md
experiment E2), in short key-ups.

Three levers, each measured from the carrier's frequency as a HackRF hears
it (Hz per count is relative: the HackRF's own ppm error cancels), and each
with either sign:

- refc: the TCXO trim (SUB reg 0x1C / 0x1D). One key-up per step size d (10,
  20, 30, 40 counts): the centre, then +d and -d in Thue-Morse order
  (+ - - + - + + -), then the centre. The slope per d is (mean of +d - mean
  of -d) / 2d: the carrier's drift while keyed (it warms 100+ Hz in a
  key-up's first second, bench 2026-12-18) cancels out of it to second
  order. Also: linearity across d, monotonicity, settling, the drift itself
  (Hz/s while keyed, Hz between key-ups) as numbers to read, not to fail on;
- da: DA0 (the modulator D/A): one key-up 0, +A, -A, 0: Hz per count from
  the three edges' short-window jumps, and the coupling's time constant;
- dsp: the id5100-dsp firmware's TX DAC on the DV path (when the radio has
  it): a step table (0, +L, -L, 0) for Hz per DAC count from its three edges
  and the DV path's time constant, then a 1 kHz square wave for the in-band
  gain (which sets the gain when the coupling is under 20 ms).

Each key-up is found in the capture by its carrier, not by the console's
timing. --save-iq DIR keeps the capture and the run's timing; --reanalyse
DIR analyses it again later, with no radio and no HackRF.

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


# ---- where the carrier is ----------------------------------------------------

def carrier_spans(x, fs, start, rate=1000, min_s=0.05):
    """The key-ups as the HackRF heard them: (on, off) wall times where the
    envelope is over 30 % of its peak. The console's times lag or lead the
    carrier by the PLL lock and the link; these are the truth."""
    k = fs // rate
    if len(x) < k:
        return []
    m = np.abs(x[:len(x) // k * k]).reshape(-1, k).mean(axis=1)
    on = m > 0.3 * np.percentile(m, 99.5)
    d = np.diff(np.concatenate([[0], on.astype(np.int8), [0]]))
    a, b = np.nonzero(d == 1)[0], np.nonzero(d == -1)[0]
    spans = []
    for s0, s1 in zip(a, b):
        if spans and (s0 - spans[-1][1]) < 0.02 * rate:   # a dropout, not a key-up
            spans[-1][1] = s1
        else:
            spans.append([s0, s1])
    return [(start + s0 / rate, start + s1 / rate) for s0, s1 in spans
            if (s1 - s0) >= min_s * rate]


def span_of(spans, t0, t1):
    """The carrier span overlapping [t0, t1] most, or None."""
    best, olap = None, 0.0
    for on, off in spans:
        o = min(off, t1) - max(on, t0)
        if o > olap:
            best, olap = (on, off), o
    return best


def wide_trace(x, fs, start, t0, t1, centre_hz, bw_hz, rate):
    """The instantaneous frequency between two times, wide enough for the
    biggest step (a too-narrow filter flattens a step's top: DA0's +619 Hz
    against 600 Hz did, 2026-12-18), a 50 ms guard each side against the
    FFT filter's wrap."""
    g = 0.05
    a = max(0, int(round((t0 - g - start) * fs)))
    b = max(a, int(round((t1 + g - start) * fs)))
    z = x[a:b]
    if len(z) < fs * 0.1:
        return np.zeros(0), np.zeros(0)
    bw = min(bw_hz, 0.45 * rate)
    tr, mag = dm.freq_trace(z, fs, centre_hz, bw_hz=bw, out_rate=rate, magnitude=True)
    t = start + a / fs + np.arange(len(tr)) / rate
    keep = (t >= t0) & (t < t1)
    return t[keep], tr[keep]


def decay_fit(seg, rate, n_tau=48):
    """seg(t) = rest + A exp(-t / tau) [+ b t, the carrier's warm-up drift,
    when the segment is long enough to tell it from the decay]: the best tau
    on a log grid (1 ms to 20 s), the rest by least squares for each. None
    when the best tau is over three times the segment (no decay to speak
    of: DC-coupled)."""
    seg = np.asarray(seg, dtype=float)
    if len(seg) < 12:
        return None
    t = np.arange(len(seg)) / rate

    def best_for(grid, drift):
        best = None
        for tau in grid:
            cols = [np.ones(len(t)), np.exp(-t / tau)] + ([t] if drift else [])
            B = np.column_stack(cols)
            sol, *_ = np.linalg.lstsq(B, seg, rcond=None)
            r = float(np.sum((seg - B @ sol) ** 2))
            if best is None or r < best[0]:
                best = (r, float(sol[0]), float(sol[1]), float(tau))
        return best

    grid = np.logspace(-3, math.log10(20.0), n_tau)
    best = best_for(grid, False)
    best = min(best, best_for(np.linspace(best[3] / 1.3, best[3] * 1.3, 25), False))
    if best[3] < 0.5 * t[-1]:
        # Room for the drift term: the decay is over well inside the segment
        bd = best_for(grid[grid < 0.5 * t[-1]], True)
        bd = min(bd, best_for(np.linspace(bd[3] / 1.3, bd[3] * 1.3, 25), True))
        best = bd
    _, rest, a, tau = best
    if tau > 3 * t[-1]:
        return None
    return rest, a, tau


def step_edges(t, tr, rate, deltas, approx=None, w_s=0.004, g_s=0.001, search_s=0.12):
    """Edges of a step pattern in a trace: each edge's jump (after - before,
    short windows either side), then, if the level decays after it (an
    AC-coupled lever), the jump extrapolated back to the edge and the decay's
    time constant (decay_fit()). `deltas` are the steps in lever units,
    `approx` their rough times (else the strongest jumps, in order). Returns the gain (Hz
    per unit, any sign), each edge's, the time constants and the residual."""
    tr = np.asarray(tr, dtype=float)
    w, g = max(2, int(w_s * rate)), max(1, int(g_s * rate))
    c = np.cumsum(np.concatenate([[0.0], tr]))
    idx = np.arange(w + g, len(tr) - w - g)
    if not len(idx):
        return None
    d = (c[idx + g + w] - c[idx + g]) / w - (c[idx - g] - c[idx - g - w]) / w
    deltas = np.asarray(deltas, dtype=float)
    if approx is not None:
        picks = []
        for ta, dv in zip(approx, deltas):
            sel = np.nonzero(np.abs(t[idx] - ta) <= search_s)[0]
            if not len(sel):
                return None
            picks.append(int(sel[np.argmax(np.abs(d[sel]))]))
    else:
        order = np.argsort(-np.abs(d))
        sep = int(0.05 * rate)
        picks = []
        for i in order:
            if all(abs(i - p) > sep for p in picks):
                picks.append(int(i))
            if len(picks) == len(deltas):
                break
        picks.sort()
    if len(picks) != len(deltas):
        return None
    jumps = d[picks]
    gains, taus = [], []
    bounds = [idx[p] for p in picks] + [len(tr)]
    for k, (p, dv) in enumerate(zip(picks, deltas)):
        i0 = idx[p] + g
        seg = tr[i0:bounds[k + 1] - g]
        amp = jumps[k]
        fit = decay_fit(seg, rate)
        if fit is not None:
            rest, a_, tau = fit
            taus.append(tau)
            # The jump itself: the short windows' jump, less what the level
            # decayed by their middle (a fitted amplitude over a plateau of
            # a few tau, with drift, is the worse estimate)
            amp = jumps[k] * math.exp((g + w / 2) / rate / tau)
        gains.append(amp / dv)
    gains = np.array(gains)
    gain = float(np.median(gains))
    spread = float(np.max(np.abs(gains - gain)) / abs(gain)) if gain else float("inf")
    return {"hz_per_unit": gain, "edge_gains": [float(v) for v in gains],
            "edge_jumps_hz": [float(v) for v in jumps], "spread": spread,
            "tau_s": float(np.median(taus)) if taus else None,
            "edge_times": [float(t[idx[p]]) for p in picks]}


# ---- REFC ----------------------------------------------------------------------

# Centre, then +d and -d in Thue-Morse order (+ - - + - + + -), then the
# centre: the slope from (sum of + - sum of -) has no constant, linear or
# quadratic drift in it, as the carrier warms while keyed (the first bench
# run: +60 to +145 Hz of bias with centre, +d, -d)
REFC_SEQ = ("c", "p", "m", "m", "p", "m", "p", "p", "m", "c")


def console_rtt(radio, band, n=3):
    """The console's round trip for a short command, s (median of n)."""
    ts = []
    for _ in range(n):
        t0 = time.time()
        radio.check(f"fsk par {band}", "fsk par")
        ts.append(time.time() - t0)
    return float(np.median(ts))


def cal_set_safe(r, coarse=None, fine=None):
    """Move a lever; None, or why the key-up is gone (the radio's ceiling,
    PTT, a byte): the caller ends the key-up cleanly and reports it."""
    try:
        r.cal_set(coarse=coarse, fine=fine)
        return None
    except RuntimeError as e:
        return str(e)


def cal_unkey_safe(r):
    """End a calibration carrier whatever state it is in."""
    try:
        return str(r.cal_unkey())
    except (RuntimeError, TimeoutError) as e:
        return f"unkey: {e}"


def run_refc(bench, centre, steps, dwell, step_d=None, step_hold=1.3):
    """One short key-up per step size d: REFC_SEQ (the drift cancels out of
    a plain slope), then one step-response key-up: the centre 0.2 s, then
    centre + step_d and centre - step_d, each held `step_hold` / 2 s (the
    time constant; balanced, so a slow pole is left uncharged). Each move is
    stamped when sent and when answered: (t_send, name, value, t_reply).
    A key-up that ends under it (the ceiling) ends the run cleanly, with
    its cause in the result."""
    r, ck = bench.radio, bench.clock
    keys, aborted = [], None
    plan = [(d, REFC_SEQ, dwell) for d in steps]
    if step_d:
        # +d then -d for the same time: a slow pole's charge (band B's runs
        # for tens of seconds) ends near zero, not under the next key-ups or
        # the first transmission after the calibration (bench 2026-12-18:
        # FT8 at 70 cm 12 s after a +40 hold drifted 10 Hz and failed)
        plan.append((step_d, ("c", "p", "m", "c"), None))
    for d, seq, dw in plan:
        if centre + d > 255 or centre - d < 0:
            continue
        r.cal_key(bench.freq)
        t_key = ck.now()
        bench.mark("key", d)
        marks = []
        for i, name in enumerate(seq):
            v = {"c": centre, "p": centre + d, "m": centre - d}[name]
            t_send = ck.now()
            if marks and v != marks[-1][2]:
                err = cal_set_safe(r, coarse=v)
                if err:
                    aborted = (f"key-up d={d} ended {ck.now() - t_key:.2f} s in, before "
                               f"value {i + 1} of {len(seq)}: {err}")
                    break
            marks.append((t_send, name, v, ck.now()))
            if dw is None:
                ck.sleep((0.2 if i == 0 else 0.1) if name == "c" else step_hold / 2)
            else:
                ck.sleep(dw)
        end = cal_unkey_safe(r)
        bench.mark("unkey", end)
        if bench.keyed(t_key) > bench.max_key + 0.3:
            dm.log(f"key-up lasted {bench.keyed(t_key):.2f} s (> {bench.max_key})")
        if len(marks) >= 2:
            keys.append((d, marks, ck.now()))
        if aborted:
            dm.log("REFC: " + aborted)
            break
        ck.sleep(0.6)
    return {"keys": keys, "aborted": aborted}


def _mark(m):
    """(write-time reference, name, value): the send time when stamped (v3
    runs), else the reply time (v2 runs)."""
    return (m[0], m[1], m[2])


def lp_response(t, switches, tau):
    """A first-order low-pass's output at times t for a piecewise-constant
    input stepping by d at each (time, d) of `switches`, from rest."""
    y = np.zeros(len(t))
    for ts, dv in switches:
        dt = t - ts
        on = dt > 0
        y[on] += dv * (1.0 - np.exp(-dt[on] / tau)) if tau > 0 else dv
    return y


def step_input(t, switches):
    y = np.zeros(len(t))
    for ts, dv in switches:
        y[t > ts] += dv
    return y


def refc_samples(x, start, keys, centre, spans, rate=16000, avg_s=0.01):
    """The carrier's frequency in 10 ms means across each key-up (wide:
    band B's REFC moves 45 Hz a count), with each key-up's carrier-on time.
    Returns t, f, key index arrays and the ons."""
    fs = dm.STAGE1_RATE
    T, F, K, ons = [], [], [], []
    for ki, (d, marks, t_end) in enumerate(keys):
        sp = span_of(spans, marks[0][0] - 0.3, t_end + 0.3)
        if sp is None:
            ons.append(None)
            continue
        on, off = sp
        ons.append(on)
        f0, _ = seg_freq(x, fs, start, on + 0.06, on + 0.16)
        if math.isnan(f0):
            continue
        # Past the key-up's own settling (about 100 ms on 70 cm, bench
        # 2026-12-18: -420 Hz coming back)
        t, tr = wide_trace(x, fs, start, on + 0.12, off - 0.02, f0, 7000, rate)
        k = max(1, int(avg_s * rate))
        n = len(tr) // k
        if n < 10:
            continue
        T.append(t[:n * k].reshape(-1, k).mean(axis=1))
        F.append(tr[:n * k].reshape(-1, k).mean(axis=1))
        K.append(np.full(n, ki))
    if not T:
        return None
    return np.concatenate(T), np.concatenate(F), np.concatenate(K), ons


def refc_design(t, kk, keys, centre, ons, delta, tau, per_d=False, tau2=None):
    """Columns: the fast part (u) and the slow part (LP_tau(u)) of REFC's
    input (one pair, or one per step size with per_d), then a quadratic
    drift per key-up. u steps at each stamped move + delta."""
    sw_by_d = {}
    for d, marks, _ in keys:
        prev = centre
        for m in marks:
            tm, _, v = _mark(m)
            if v != prev:
                sw_by_d.setdefault(d if per_d else 0, []).append((tm + delta, v - prev))
                prev = v
        if prev != centre:
            # The unkey puts the stock trim (the centre) back
            sw_by_d.setdefault(d if per_d else 0, []).append((keys_end(keys, d, marks) + delta,
                                                              centre - prev))
    cols, names = [], []
    for key_d in sorted(sw_by_d):
        sw = sw_by_d[key_d]
        cols.append(step_input(t, sw))
        cols.append(lp_response(t, sw, tau))
        names += [("fast", key_d), ("slow", key_d)]
        if tau2:
            cols.append(lp_response(t, sw, tau2))
            names.append(("tail", key_d))
    kis = sorted(set(int(v) for v in kk))
    for ki in kis:
        sel = (kk == ki).astype(float)
        dt = t - (ons[ki] or 0.0)
        cols += [sel, sel * dt, sel * dt * dt]
        names += [("c0", ki), ("c1", ki), ("c2", ki)]
    # Bins within 15 ms of a write: a fast REFC's jump lands in one bin,
    # and a few ms of write jitter would then outweigh every plateau
    keep = np.ones(len(t), dtype=bool)
    for sw in sw_by_d.values():
        for ts, _ in sw:
            keep &= np.abs(t - ts) > 0.015
    A = np.column_stack(cols)
    return A * keep[:, None], names, keep


def keys_end(keys, d, marks):
    for d_, m_, t_end in keys:
        if m_ is marks:
            return t_end
    return marks[-1][0]


def analyse_refc(x, start, keys, centre, settle_s=0.0, **_):
    """REFC's step response from every REFC key-up at once: the carrier =
    k [alpha u + (1 - alpha) LP_tau(u)] + a quadratic drift per key-up, u
    the REFC counts from the centre stepping at each move's write time
    (its stamp + delta). tau and delta on a grid, the rest by least squares;
    then k per step size with tau and delta fixed (linearity). Band A's
    TCXO control node hangs on C1002 || C1006 (2 uF, through R780 10k to
    REFMOD), so its REFC is slow; band B's has 12 pF (C1018) and is fast."""
    if isinstance(keys, dict):
        keys = keys["keys"]
    fs = dm.STAGE1_RATE
    spans = carrier_spans(x, fs, start)
    smp = refc_samples(x, start, keys, centre, spans)
    if smp is None:
        return None
    t, f, kk, ons = smp
    v3 = len(keys[0][1][0]) == 4
    deltas = np.arange(0.0, 0.151, 0.005) if v3 else np.arange(-0.25, 0.051, 0.005)
    taus = np.logspace(math.log10(0.0005), math.log10(8.0), 44)
    best = None
    for tau in taus:
        for dl in deltas:
            A, names, kp = refc_design(t, kk, keys, centre, ons, dl, tau)
            sol, *_ = np.linalg.lstsq(A, f * kp, rcond=None)
            r = float(np.sum((f * kp - A @ sol) ** 2))
            if best is None or r < best[0]:
                best = (r, tau, dl, sol, names)
    # Refine tau and delta around the best
    r0, tau0, dl0, _, _ = best
    for tau in tau0 * np.linspace(0.8, 1.25, 19):
        for dl in dl0 + np.arange(-0.006, 0.0061, 0.001):
            if v3 and dl < 0:
                continue                 # a write cannot precede its command
            A, names, kp = refc_design(t, kk, keys, centre, ons, dl, tau)
            sol, *_ = np.linalg.lstsq(A, f * kp, rcond=None)
            r = float(np.sum((f * kp - A @ sol) ** 2))
            if r < best[0]:
                best = (r, tau, dl, sol, names)
    r, tau, dl, sol, names = best
    # A second, slower pole (band B's R859 560k path, say): kept when it
    # takes a fifth of the residual away
    tau2, best2 = None, None
    for t2 in np.logspace(math.log10(max(3 * tau, 0.05)), math.log10(30.0), 24):
        A, nm, kp = refc_design(t, kk, keys, centre, ons, dl, tau, tau2=t2)
        sl, *_ = np.linalg.lstsq(A, f * kp, rcond=None)
        r2 = float(np.sum((f * kp - A @ sl) ** 2))
        if r2 < 0.8 * r and (best2 is None or r2 < best2[0]):
            tau2, best2 = t2, (r2, sl, nm)
    if tau2:
        r, sol, names = best2
    c = dict(zip(names, sol))
    fast, slow = c[("fast", 0)], c[("slow", 0)]
    tail = c.get(("tail", 0), 0.0)
    k = fast + slow + tail
    alpha = fast / k if k else 0.0
    if tau < 0.002:   # the slow part is as fast as the fast one: one step
        alpha = 1.0
    A, _, kp = refc_design(t, kk, keys, centre, ons, dl, tau, tau2=tau2)
    res = (f - A @ sol)[kp]
    kk_res = kk[kp]
    # k per step size, tau and delta held
    A2, names2, kp2 = refc_design(t, kk, keys, centre, ons, dl, tau, per_d=True, tau2=tau2)
    sol2, *_ = np.linalg.lstsq(A2, f * kp2, rcond=None)
    c2 = dict(zip(names2, sol2))
    per_d = sorted({nd[1] for nd in names2 if nd[0] == "fast"})
    k_per = [(int(d), float(c2[("fast", d)] + c2[("slow", d)] + c2.get(("tail", d), 0.0)))
             for d in per_d]
    ks = [v for _, v in k_per]
    spread = float((max(ks) - min(ks)) / abs(k)) if ks and k else None
    mono = bool(ks) and all(np.sign(v) == np.sign(k) for v in ks)
    # Settling: when the response r(t) = (fast + slow (1 - e^-t/tau) +
    # tail (1 - e^-t/tau2)) / k reaches 90 %
    tt = np.linspace(0, 10.0, 20001)
    resp = (fast + slow * (1 - np.exp(-tt / tau))
            + (tail * (1 - np.exp(-tt / tau2)) if tau2 else 0.0)) / k if k else tt * 0
    hit = np.nonzero(resp >= 0.9)[0]
    t90 = float(tt[hit[0]]) if len(hit) else float("inf")
    r_sym = {ms: float(np.interp(ms / 1000, tt, resp)) for ms in (48, 160, 683)}
    res_by_key = {int(ki): float(np.sqrt(np.mean(res[kk_res == ki] ** 2)))
                  for ki in sorted(set(int(v) for v in kk))}
    # The drift each key-up's quadratic makes over it, and between key-ups
    drifts = []
    for ki in sorted(set(int(v) for v in kk)):
        sel = kk == ki
        dt = t[sel] - (ons[ki] or 0.0)
        dr = c[("c1", ki)] * dt + c[("c2", ki)] * dt * dt
        drifts.append(float(dr[-1] - dr[0]))
    c0s = [c[("c0", ki)] for ki in sorted(set(int(v) for v in kk))]
    ak = abs(k)
    out = {"hz_per_count": float(k), "k_mhz": int(round(k * 1000)),
           "fast_fraction": float(alpha), "tau_ms": round(tau * 1000, 1),
           "tail_fraction": float(tail / k) if k else 0.0,
           "tail_tau_ms": round(tau2 * 1000, 1) if tau2 else None,
           "reached_after_ms": r_sym,
           "t90_ms": round(t90 * 1000, 1), "settle_ms": round(t90 * 1000, 1),
           "write_delay_ms": round(dl * 1000, 1),
           "delay_from": "send" if v3 else "reply",
           "k_per_step": k_per, "k_spread": spread, "monotonic": mono,
           "residual_rms_hz": float(np.sqrt(np.mean(res ** 2))),
           "residual_max_hz": float(np.max(np.abs(res))),
           "residual_by_keyup_hz": res_by_key,
           "drift_over_keyup_hz": drifts,
           "drift_between_keyups_hz": float(c0s[-1] - c0s[0]) if c0s else None,
           "centre": centre, "range_hz": [-(centre * ak), (255 - centre) * ak],
           "samples": int(len(t))}
    return out


# ---- DA0 -----------------------------------------------------------------------

def run_da(bench, amp, dwell):
    """0, +A, -A, 0: three edges (A, -2A, A)."""
    r, ck = bench.radio, bench.clock
    r.cal_key(bench.freq)
    marks = [(ck.now(), 0)]
    ck.sleep(0.35)
    for v in (amp, -amp, 0):
        err = cal_set_safe(r, fine=v)
        if err:
            dm.log(f"DA0: the key-up ended under it: {err}")
            break
        marks.append((ck.now(), v))
        ck.sleep(dwell)
    end = cal_unkey_safe(r)
    bench.mark("unkey", str(end))
    ck.sleep(0.5)
    return marks


def analyse_da(x, start, marks, centre_hz, reach_hz=3000.0):
    fs = dm.STAGE1_RATE
    t0, t1 = marks[0][0], marks[-1][0] + 0.4
    t, tr = wide_trace(x, fs, start, t0, t1, centre_hz, reach_hz, 8000)
    vals = [m[1] for m in marks]
    deltas = np.diff(vals)
    e = step_edges(t, tr, 8000, deltas, approx=[m[0] for m in marks[1:]],
                   w_s=0.004, g_s=0.003, search_s=0.15)
    if e is None:
        return {"da_mhz": 0, "note": "no DA0 edges found"}
    out = {"da_mhz": int(round(e["hz_per_unit"] * 1000)),
           "tau_ms": round(e["tau_s"] * 1000) if e["tau_s"] else None,
           "edges": e}
    if abs(e["hz_per_unit"] * vals[1]) < 0.5:
        out["da_mhz"] = 0
        out["note"] = "DA0 moved the carrier less than 0.5 Hz: left off"
    elif e["spread"] > 0.3:
        out["note"] = (f"edges disagree by {100 * e['spread']:.0f} % "
                       f"({', '.join(f'{v:.3f}' for v in e['edge_gains'])} Hz/count)")
    return out


# ---- the DSP's TX DAC -------------------------------------------------------------

DSP_PLACEHOLDER_MHZ = 1000    # 1 Hz per DAC count while calibrating: the
                              # levels below are DAC counts x 1000
DSP_STEP_S = 0.7              # each plateau: long enough for a 0.8 s coupling
DSP_LEAD_S = 0.2              # the table's 0 before +L


def run_dsp(bench, level, step_s=DSP_STEP_S):
    """Two DSP key-ups: the step table (0, +L, -L, 0), then a 1 kHz square
    wave. Either sign of gain, any coupling."""
    r, ck = bench.radio, bench.clock
    try:
        r.check("fsk dsp", "fsk dsp")
    except RuntimeError as e:
        return {"skipped": f"no DSP FSK feature ({e})"}
    r.check(f"fsk par {bench.band} h {DSP_PLACEHOLDER_MHZ}", "fsk par")
    lv = [0, level * 1000, -level * 1000]
    n = int(round(step_s / 0.1))
    lead = int(round(DSP_LEAD_S / 0.1))
    steps = Table("dcal", [0] * lead + [1] * n + [2] * n + [0] * 2,
                  [1] * (lead + 2 + 2 * n), 100000, 0,
                  levels_mhz=lv, unit_ns=100_000_000, path="fast")
    out = {"level": level, "step_s": step_s, "lead_s": DSP_LEAD_S}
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


def two_pole_fit(t, tr, rate, edges):
    """rest + A1 exp(-t/tau1) + A2 exp(-t/tau2) on the plateau after the
    middle edge: the two time constants and the slow one's share, or None.
    A single-pole pre-compensation leaves the slow pole's share of every
    held tone drooping (or overshooting) at its own rate."""
    if len(edges) < 3:
        return None
    a = np.searchsorted(t, edges[1]) + int(0.003 * rate)
    b = np.searchsorted(t, edges[2]) - int(0.003 * rate)
    seg = np.asarray(tr[a:b], dtype=float)
    k = max(1, int(0.002 * rate))
    seg = seg[:len(seg) // k * k].reshape(-1, k).mean(axis=1)
    tt = np.arange(len(seg)) * k / rate
    if len(seg) < 40:
        return None
    best = None
    grid = np.logspace(-2.5, 1.3, 30)
    for i, t1 in enumerate(grid):
        for t2 in grid[i + 2:]:
            B = np.column_stack([np.ones(len(tt)), np.exp(-tt / t1), np.exp(-tt / t2)])
            sol, *_ = np.linalg.lstsq(B, seg, rcond=None)
            r = float(np.sum((seg - B @ sol) ** 2))
            if best is None or r < best[0]:
                best = (r, t1, t2, sol)
    one = decay_fit(seg, rate / k)
    r1 = None
    if one is not None:
        rest, a1, tau = one
        r1 = float(np.sum((seg - rest - a1 * np.exp(-tt / tau)) ** 2))
    r, t1, t2, sol = best
    share = abs(sol[2]) / (abs(sol[1]) + abs(sol[2])) if (sol[1] or sol[2]) else 0.0
    return {"tau1_ms": round(t1 * 1000, 1), "tau2_ms": round(t2 * 1000, 1),
            "slow_share": round(float(share), 3),
            "better_than_one_pole": (r1 / r) if (r1 and r) else None}


def analyse_dsp(x, start, run, level, centre_hz):
    """The step's three edges (L, -2L, L) wherever the carrier was, the
    gain from them (extrapolated back to each edge if the DV path's
    coupling decays the level) and the coupling's time constant; the 1 kHz
    square's fundamental for the in-band gain."""
    fs = dm.STAGE1_RATE
    if "step" not in run:
        return run
    out = {}
    spans = carrier_spans(x, fs, start)
    st = run["step"]
    sp = span_of(spans, st["t_go"], st["t_go"] + st["ms"] / 1000 + 0.5)
    if sp is None:
        out.update(note="no carrier heard during the DSP step", dsp_mhz=0)
    else:
        on, off = sp
        # A wide trace: the DV path may carry +-L x gain of several kHz
        t, tr = wide_trace(x, fs, start, on + 0.05, off - 0.01, centre_hz, 9000, 24000)
        e = step_edges(t, tr, 24000, [level, -2 * level, level], approx=None,
                       w_s=0.002, g_s=0.0005)
        if e is None or not e["hz_per_unit"]:
            out.update(note="no DSP step edges found", dsp_mhz=0)
        else:
            out.update(dsp_mhz=int(round(e["hz_per_unit"] * 1000)),
                       hz_per_count=e["hz_per_unit"],
                       tau_ms=round(e["tau_s"] * 1000, 1) if e["tau_s"] else None,
                       edges=e)
            if e["spread"] > 0.3:
                out["note"] = (f"edges disagree by {100 * e['spread']:.0f} % "
                               f"({', '.join(f'{v * 1000:.0f}' for v in e['edge_gains'])} "
                               "mHz/count)")
            # Two poles? (the DV path drives the VCO through ~0.2 s and the
            # reference through a slower node: on 70 cm X201's, the same that
            # makes REFC slow.) The plateau after the -2L edge, the longest
            out["two_pole"] = two_pole_fit(t, tr, 24000, e["edge_times"])
    sq = run.get("square")
    if sq:
        sp = span_of(spans, sq["t_go"], sq["t_go"] + sq["ms"] / 1000 + 0.5)
        if sp is not None:
            on, off = sp
            t, tr = wide_trace(x, fs, start, on + 0.15, off - 0.05, centre_hz, 9000, 24000)
            if len(tr) > 2400:
                sel = tr - np.mean(tr)
                win = np.hanning(len(sel))
                spec = np.abs(np.fft.rfft(sel * win))
                f = np.fft.rfftfreq(len(sel), 1 / 24000)
                i = int(np.argmin(np.abs(f - sq["hz"])))
                amp = 2 * spec[i - 2:i + 3].max() / np.sum(win)
                g1k = amp * math.pi / 4 / level
                ref = out.get("hz_per_count")
                out["square_1k"] = {
                    "hz_per_count": float(g1k),
                    "ratio_db": (20 * math.log10(g1k / abs(ref)) if ref else None)}
                if ref and out.get("tau_ms") and out["tau_ms"] < 20:
                    # A coupling this fast decays inside the edge windows:
                    # the square's in-band gain, the edges' sign
                    out["dsp_mhz_edges"] = out["dsp_mhz"]
                    out["dsp_mhz"] = int(round(math.copysign(g1k, ref) * 1000))
                    out["square_1k"]["ratio_db"] = 0.0
                    out["note"] = (out.get("note", "") + "; gain from the 1 kHz square "
                                   "(coupling under 20 ms), sign from the edges").lstrip("; ")
                if not out.get("dsp_mhz"):
                    # No step edges: the in-band gain, sign unknown (+)
                    out["dsp_mhz"] = int(round(g1k * 1000))
                    out["note"] = (out.get("note", "") + "; gain from the 1 kHz square, "
                                   "sign assumed +").lstrip("; ")
    return out


# ---- a run: measure, keep, analyse ------------------------------------------------

def save_session(path, x, start, runs, meta):
    """The capture and what was done when: --reanalyse reads it back."""
    os.makedirs(path, exist_ok=True)
    np.save(os.path.join(path, "iq.npy"), x.astype(np.complex64))
    with open(os.path.join(path, "session.json"), "w") as f:
        json.dump({"start": start, "runs": runs, "meta": meta, "fs": dm.STAGE1_RATE},
                  f, indent=1, default=str)


def load_session(path):
    with open(os.path.join(path, "session.json")) as f:
        s = json.load(f)
    x = np.load(os.path.join(path, "iq.npy"))
    runs = s["runs"]
    if "refc" in runs:
        r = runs["refc"]
        keys = r["keys"] if isinstance(r, dict) else r
        keys = [(d, [tuple(m) for m in marks], t_end) for d, marks, t_end in keys]
        runs["refc"] = ({"keys": keys, "aborted": r.get("aborted")} if isinstance(r, dict)
                        else {"keys": keys, "aborted": None})
    if "da" in runs:
        runs["da"] = [tuple(m) for m in runs["da"]]
    return x, s["start"], runs, s["meta"]


def modes_use_refc(refc):
    """True when REFC can carry tones (fast and fine enough)."""
    return refc["t90_ms"] <= 5 and abs(refc["hz_per_count"]) <= 7


def modes_advice(refc, band):
    """What REFC's measured response means for the modes: which lever
    carries their tones (digimodes/cli.py's --lever auto does the same)."""
    t90 = refc["t90_ms"]
    k = abs(refc["hz_per_count"])
    k_now = k * refc["fast_fraction"]
    if t90 <= 5 and k <= 7:
        return ("REFC follows within 5 ms at <= 7 Hz/count: FT8 / FT4 / JT65 / Q65 tones on REFC "
                "(DA0 or the DSP for the fine part)")
    why = []
    if t90 > 5:
        why.append(f"REFC reaches {100 * refc['reached_after_ms'][160]:.0f} % of a step in "
                   f"160 ms (FT8's symbol), 90 % only after "
                   f"{t90:.0f} ms" if math.isfinite(t90) else
                   f"REFC reaches {100 * refc['reached_after_ms'][160]:.0f} % of a step in "
                   "160 ms (FT8's symbol), 90 % not within 10 s")
    if max(k, k_now) > 7:
        why.append(f"{max(k, k_now):.1f} Hz a count is coarser than FT8's 6.25 Hz tones")
    return ("; ".join(why) + ": REFC stays at its centre (the table's mean on the 5 kHz grid "
            "point, so it never moves and its slow pole is never excited); every tone goes on "
            "the DSP's TX DAC with the DV path's coupling pre-compensated (dsp_tau_ms). "
            "digimodes picks that lever and that placement on its own")


def analyse(x, start, runs, meta, args):
    """Every lever's numbers and verdict from a capture."""
    band, centre, clip = meta["band"], meta["centre"], meta.get("clip", 0.0)
    result, verdicts, store_vals = {"freq": meta["freq"], "clip_fraction": clip}, {}, {}
    if clip > CLIP_LIMIT:
        verdicts["hackrf"] = (False, f"{100 * clip:.2f} % of the HackRF's samples clipped: "
                                     "more attenuation, or lower --lna/--vga")
    centre_hz = None
    if "refc" in runs:
        rr = runs["refc"] if isinstance(runs["refc"], dict) else {"keys": runs["refc"]}
        refc = analyse_refc(x, start, rr["keys"], centre)
        result["refc"] = refc
        if rr.get("aborted"):
            verdicts["refc-run"] = (False, rr["aborted"] + " (the console's round trip in "
                                    "the key-up budget, or a shorter --dwell)")
        if refc:
            k = abs(refc["hz_per_count"])
            spread = refc["k_spread"] if refc["k_spread"] is not None else 1.0
            dmax = max(dd for dd, _ in refc["k_per_step"]) if refc["k_per_step"] else 40
            slow_tau = max(refc["tau_ms"], refc.get("tail_tau_ms") or 0) / 1000
            # The calibration holds: a static gain of either sign, the same
            # for every step size, the model fitting the carrier. How fast
            # REFC follows is reported (t90) and decides the lever for
            # each mode (the modes line), not this verdict
            ok = (refc["monotonic"] and k >= 0.2
                  and min(abs(refc["range_hz"][0]), refc["range_hz"][1]) >= 300
                  and spread < 0.15
                  and refc["residual_rms_hz"] < max(10.0, 0.03 * k * dmax))
            verdicts["refc"] = (ok, f"static {refc['hz_per_count']:+.3f} Hz/count (either sign; "
                                    f"per step {', '.join(f'{v:+.2f}' for _, v in refc['k_per_step'])}"
                                    f", spread {100 * spread:.0f} %), response: "
                                    f"{100 * refc['fast_fraction']:.0f} % at once, the rest with "
                                    f"tau {refc['tau_ms']} ms, t90 "
                                    f"{refc['t90_ms'] if math.isfinite(refc['t90_ms']) else '> 10000'}"
                                    f" ms; write "
                                    f"{refc['write_delay_ms']} ms after the {refc['delay_from']}; "
                                    f"model residual {refc['residual_rms_hz']:.1f} Hz rms; drift "
                                    f"over each key-up {', '.join(f'{v:+.0f}' for v in refc['drift_over_keyup_hz'])}"
                                    f" Hz, between key-ups {refc['drift_between_keyups_hz']:+.1f} Hz; "
                                    f"reach {refc['range_hz'][0]:.0f}..{refc['range_hz'][1]:+.0f} Hz"
                                    + (f"; the slow pole ({slow_tau:.1f} s) outlasts a key-up: the "
                                       "static gain is extrapolated" if slow_tau > 1.5 else ""))
            store_vals.update(k_mhz=refc["k_mhz"], centre=None,
                              refc_tau_ms=refc["tau_ms"],
                              refc_fast=round(refc["fast_fraction"], 3),
                              refc_t90_ms=refc["t90_ms"] if math.isfinite(refc["t90_ms"]) else 1e6,
                              refc_160ms=round(refc["reached_after_ms"][160], 3))
            result["modes"] = modes_advice(refc, band)
            verdicts["modes"] = ("info", result["modes"])
            if not modes_use_refc(refc) and "dsp" in runs and "skipped" not in runs["dsp"]:
                # The modes keep REFC at its centre: its slow pole and an
                # extrapolated static gain don't block them
                verdicts["refc"] = ("info" if not ok else True, verdicts["refc"][1]
                                    + ("" if ok else " (INFO: the modes keep REFC at its "
                                       "centre and use the DSP lever)"))
        else:
            verdicts["refc"] = (False, "no REFC plateaus measured (no carrier heard?)")
    if len(x):
        spans = carrier_spans(x, dm.STAGE1_RATE, start)
        if spans:
            on, off = spans[0]
            centre_hz, _ = seg_freq(x, dm.STAGE1_RATE, start, on + 0.15, min(off, on + 0.4))
    centre_hz = centre_hz if centre_hz is not None and not math.isnan(centre_hz) else 0.0
    if "da" in runs:
        da = analyse_da(x, start, runs["da"], centre_hz)
        result["da"] = da
        verdicts["da"] = (True, f"{da['da_mhz']} mHz/count, tau {da.get('tau_ms')} ms"
                          + (f" ({da['note']})" if "note" in da else ""))
        store_vals.update(da_mhz=da["da_mhz"], tau_ms=int(da["tau_ms"] or 0),
                          deviation=meta.get("dev"))
    if "dsp" in runs:
        run = runs["dsp"]
        if "skipped" in run:
            result["dsp"] = run
            verdicts["dsp"] = (None, run["skipped"])
        else:
            dsp = analyse_dsp(x, start, run, run.get("level", args.dsp_level), centre_hz)
            result["dsp"] = dsp
            ok = bool(dsp.get("dsp_mhz")) and run["step"]["ok"]
            sq = dsp.get("square_1k") or {}
            if sq.get("ratio_db") is not None and abs(sq["ratio_db"]) > 3:
                ok = False
            verdicts["dsp"] = (ok, f"{dsp.get('dsp_mhz')} mHz/count, coupling tau "
                                   f"{dsp.get('tau_ms')} ms, 1 kHz vs step "
                                   f"{sq.get('ratio_db') if sq.get('ratio_db') is None else round(sq['ratio_db'], 2)} dB"
                                   + (f" ({dsp['note']})" if "note" in dsp else ""))
            if dsp.get("dsp_mhz"):
                store_vals.update(dsp_mhz=dsp["dsp_mhz"],
                                  dsp_tau_ms=int(round(dsp.get("tau_ms") or 0)))
    return result, verdicts, store_vals


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="the radio's [DATA] port (not with --dry-run)")
    ap.add_argument("--freq", type=int, help="calibration carrier, on the 5 kHz grid, in "
                                             "144-148 / 420-450 MHz")
    ap.add_argument("--levers", default="refc,da,dsp", help="any of refc,da,dsp")
    ap.add_argument("--steps", default="10,20,30,40", help="REFC counts either side, one key-up each")
    ap.add_argument("--dwell", type=float, default=0.14,
                    help="s at each REFC value, at most (10 a key-up; shortened to fit the "
                         "console's round trip)")
    ap.add_argument("--settle", type=float, default=0.06, help="s skipped after each move")
    ap.add_argument("--da", type=int, default=200, help="DA0 step, counts (0 skips DA0)")
    ap.add_argument("--dsp-level", type=int, default=4000, help="DSP step, TX DAC counts")
    ap.add_argument("--dev", type=int, help="SC-1445 reg 6 while keyed (DA0's gain)")
    ap.add_argument("--max-key", type=float, default=2.0, help="longest key-up, s (at most 2)")
    ap.add_argument("--lna", type=int, default=0, help=f"HackRF LNA dB, <= {MAX_LNA}")
    ap.add_argument("--vga", type=int, default=0, help=f"HackRF VGA dB, <= {MAX_VGA}")
    ap.add_argument("--cal", help="calibration file (default: the unit's in the store)")
    ap.add_argument("--out", help="also write this run's result here (JSON)")
    ap.add_argument("--push", action="store_true", help="send the result to the radio")
    ap.add_argument("--save-iq", metavar="DIR",
                    help="keep the capture and the run's timing here (for --reanalyse)")
    ap.add_argument("--reanalyse", metavar="DIR",
                    help="analyse a --save-iq directory again: no radio, no HackRF")
    ap.add_argument("--dry-run", action="store_true",
                    help="simulated radio and HackRF (digimodes/sim.py): no hardware")
    ap.add_argument("--log")
    args = ap.parse_args(argv)

    if args.reanalyse:
        x, start, runs, meta = load_session(args.reanalyse)
        result, verdicts, store_vals = analyse(x, start, runs, meta, args)
        if args.cal:
            store = CalStore(meta.get("unit"), args.cal, model="id5100")
            store.update(meta["band"], **store_vals, measured=result, freq=meta["freq"])
            store.save()
        return report(meta, result, verdicts, store_vals, args)

    if args.freq is None:
        ap.error("--freq")
    if args.max_key > 2.0 or args.max_key < 1.0:
        ap.error("--max-key is 1 to 2 s on this bench")
    if args.lna > MAX_LNA or args.vga > MAX_VGA:
        ap.error(f"HackRF gains stay low while the radio keys: --lna <= {MAX_LNA}, "
                 f"--vga <= {MAX_VGA}")
    if not args.dry_run and not args.port:
        ap.error("--port, or --dry-run")
    levers = set(args.levers.split(","))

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
    x, start, clip = np.zeros(0, dtype=np.complex64), clock.now(), 0.0
    try:
        if args.dev is not None:
            radio.check(f"fsk par {band} g {args.dev}", "fsk par")
        radio.check(f"fsk max {int(math.ceil(args.max_key))}")
        if "refc" in levers:
            steps = [int(s) for s in args.steps.split(",")]
            # The key-up's budget: the values, plus a console round trip
            # per move, plus the PLL's lock, under the ceiling
            rtt = console_rtt(radio, band) if not args.dry_run else 0.01
            moves = sum(1 for a_, b_ in zip(REFC_SEQ, REFC_SEQ[1:]) if a_ != b_)
            budget = args.max_key - 0.35 - moves * rtt
            dwell = min(args.dwell, budget / len(REFC_SEQ))
            dm.log(f"console round trip {1000 * rtt:.0f} ms: REFC dwell {1000 * dwell:.0f} ms")
            if dwell < 0.06:
                raise SystemExit(f"the console's {1000 * rtt:.0f} ms round trip leaves no time "
                                 "for the REFC values in a 2 s key-up")
            runs["refc"] = run_refc(bench, centre, steps, dwell, step_d=max(steps),
                                    step_hold=min(1.3, args.max_key - 0.55 - 3 * rtt))
        if "da" in levers and args.da:
            runs["da"] = run_da(bench, args.da, min(0.4, (args.max_key - 0.5) / 3))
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

    meta = {"unit": unit, "band": band, "centre": centre, "freq": args.freq, "clip": clip,
            "dev": args.dev, "dry_run": args.dry_run,
            "date": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}
    if args.save_iq:
        save_session(args.save_iq, x, start, runs, meta)
        dm.log(f"capture and timing kept in {args.save_iq} (--reanalyse {args.save_iq})")
    result, verdicts, store_vals = analyse(x, start, runs, meta, args)
    store.update(band, **store_vals, measured=result, freq=args.freq)
    path = store.save()
    meta["store"] = path
    if args.push:
        radio.apply_cal(store.band(band), band)
        print(radio.check(f"fsk par {band}", "fsk par"))
    return report(meta, result, verdicts, store_vals, args)


def report(meta, result, verdicts, store_vals, args):
    if args.out:
        with open(args.out, "w") as f:
            json.dump(result, f, indent=1, default=float)
    print(json.dumps({"unit": meta.get("unit"), "band": meta["band"], "store": meta.get("store"),
                      **store_vals}, default=float))
    all_ok = True
    for name, (ok, text) in verdicts.items():
        tag = ("INFO" if ok == "info" else "GO" if ok is True else
               "SKIP" if ok is None else "NO-GO")
        print(f"{name}: {tag}: {text}")
        all_ok &= ok is not False
    print("E2 GO" if all_ok else "E2 NO-GO")
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
