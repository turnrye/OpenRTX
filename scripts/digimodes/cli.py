#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Direct-carrier digital modes on a radio: the command line.

  modes     the modes, their lever and timing (no radio)
  encode    print the table a message makes (no radio)
  status    the engine's state and both bands' values
  cal-push  send this unit's calibration (the store, or --cal) to the radio
  tx        transmit FT8 / FT4 / Q65 / JT65 / WSPR / MSK144 / FSK441 on the UTC
            schedule, or RTTY / QRSS / POCSAG / PSK31 / 9600 bd now
  carrier   key the calibration carrier for N seconds (drift, power checks)
  rx        receive through the radio's discriminator stream
  disc-cal  calibrate that stream against a HackRF's frequency steps

--radio picks the backend (digimodes/radios/: id5100). Each mode runs on the
lever it needs (--lever auto): a slow DC-coupled one (the ID-5100's REFC)
for long tones, a fast AC-coupled one (its id5100-dsp TX DAC) for fast
symbols; "any" modes take the slow one when it is calibrated.

The radio keeps each key-up at Low power, inside 144-148 / 420-450 MHz and
under its ceiling, whatever this sends (fsk.h). Every TX into a dummy load.

Run with: cd scripts && uv run --with pyserial --with numpy python3 -m digimodes ...
(or scripts/id5100_digi.py, the same with --radio id5100)
"""
import argparse
import json
import math
import os
import re
import subprocess
import sys
import time

import numpy as np

from . import core as dm
from .calstore import CalStore
from .radios import open_radio as open_backend

WSJT = ("ft8", "ft4", "q65", "jt65", "wspr", "msk144")
STREAM_RATE = 250               # fsk rx samples per second (the AN path)
STREAM_LINE = 25                # samples per R / D line


def table_from(args, **kw):
    if args.ramp is not None:
        kw["ramp_ms"] = args.ramp
    if args.audio is not None:
        kw["audio_hz"] = args.audio
    m = args.mode.lower()
    if m in ("qrss", "dfcw"):
        kw.update(dit_s=args.dit, shift_hz=args.shift or 5.0)
    if m == "rtty":
        kw.update(shift_hz=args.shift or 170.0, baud=args.baud)
    if getattr(args, "preamble", None) is not None:
        kw["preamble"] = args.preamble          # PSK31 reversals, POCSAG bits
    if getattr(args, "postamble", None) is not None:
        kw["postamble"] = args.postamble        # PSK31 carrier bits
    if args.message is None and m not in ("aprs", "afsk1200"):
        raise SystemExit(f"{args.mode} needs --message")
    if m in ("aprs", "afsk1200"):
        for name in ("source", "dest", "path", "lat", "lon", "comment", "status", "symbol"):
            v = getattr(args, name, None)
            if v is not None:
                kw[name] = v
    return dm.make_table(args.mode, args.message or "", **kw)


def band_of(hz):
    return "a" if hz < 400000000 else "b"


def unit_store(radio, args):
    """This unit's calibration: --cal, else the store under its unit id."""
    return CalStore(radio.unit_id(), getattr(args, "cal", None), model=radio.model)


def load_cal(radio, args, band):
    return unit_store(radio, args).band(band)


def refc_unfit(table, cal):
    """Why the measured REFC cannot carry this table's tones, or None.
    REFC's response (id5100_fsk_cal.py): the share of a step reached within
    a symbol, and its counts against the tone spacing."""
    if not cal.get("k_mhz"):
        return "REFC is not calibrated"
    if cal.get("refc_t90_ms") is None:
        return None                      # a calibration from before the step response
    sym_ms = min(table.units) * table.unit_s * 1000
    k = abs(cal["k_mhz"]) / 1000
    why = []
    if cal["refc_t90_ms"] > 0.1 * sym_ms:
        why.append(f"REFC needs {cal['refc_t90_ms']:.0f} ms to settle, a symbol is "
                   f"{sym_ms:.0f} ms")
    if table.spacing_mhz and k > table.spacing_mhz / 1000 and not cal.get("da_mhz"):
        why.append(f"a REFC count is {k:.1f} Hz, the tones {table.spacing_mhz / 1000:.2f} Hz apart")
    return "; ".join(why) or None


def choose_lever(table, cal, want):
    """slow (REFC) or fast (the DSP): the table's need, then what is measured:
    a slow table goes on the DSP (its coupling pre-compensated) when REFC's
    measured response cannot follow its symbols."""
    if want != "auto":
        return want
    if table.path == "fast":
        return "fast"
    why = refc_unfit(table, cal)
    if why is None:
        return "slow"
    if cal.get("dsp_mhz"):
        dm.log(f"{table.mode}: on the DSP's TX DAC ({why})")
        return "fast"
    return "slow"


def mean_on_grid(table, target_hz, grid=5000):
    """The grid point nearest the table's mean, and tone 0's offset from it
    that puts the mean exactly there: REFC then stays at its centre (its
    slow poles never excited) and the AC-coupled lever carries no DC."""
    offs = table.offsets_mhz()
    sym = table.expanded().tones
    mean = sum(offs[t] for t in sym) / len(sym) / 1000.0
    g = int(round((target_hz + mean) / grid)) * grid
    return g, -mean


def cmd_dial(args):
    """The dial that puts a table's mean on a grid point, at the audio
    frequency asked: what the DSP path keys with REFC left at its centre."""
    table = table_from(args)
    offs = table.offsets_mhz()
    sym = table.expanded().tones
    mean = sum(offs[t] for t in sym) / len(sym) / 1000.0
    dial = args.grid - table.audio_hz - mean
    print(f"{table.mode}: tone 0 at {table.audio_hz:.0f} Hz, mean {mean:+.1f} Hz above it: "
          f"--dial {int(round(dial))} puts the mean on {args.grid} Hz (REFC 0 counts)")
    return 0


def radio_centre(radio, band):
    r = radio.check(f"fsk par {band}", "fsk par")
    m = re.search(r" c (\d+)", r)
    return int(m.group(1))


def cmd_encode(args):
    t = table_from(args)
    print(f"{t.mode} {t.message!r}: {len(t.tones)} symbols, unit {t.unit_us} us, "
          f"spacing {t.spacing_mhz} mHz, {t.duration_s():.3f} s, ramp {t.ramp_ms} ms, "
          f"crc {t.crc():04X}")
    print("tones", " ".join(str(x) for x in t.tones))
    print("units", " ".join(str(x) for x in t.units))
    if t.levels_mhz is not None:
        print("levels_mhz", " ".join(str(x) for x in t.levels_mhz))
    print(f"path {t.path}, unit {t.unit_s * 1e6:.3f} us, repeat {t.repeat}, "
          f"period {t.period_s} s start {t.start_s} s")
    return 0


def cmd_modes(args):
    from . import modes
    names = ["ft8", "q65-30a", "jt65b", "rtty", "qrss", "dfcw", *modes.MODES]
    sample = {"wspr": "K1ABC FN42 37", "g3ruh": "K1ABC>APRS:test", "pocsag": "1234567:A:TEST"}
    for m in names:
        msg = next((v for k, v in sample.items() if m.startswith(k)), "CQ K1ABC FN42")
        try:
            t = dm.make_table(m, msg)
        except Exception as e:  # noqa: BLE001 - a missing WSJT-X tool, say so
            print(f"{m:12s} ({e})")
            continue
        print(f"{m:12s} lever {t.path:4s} {1 / t.unit_s:9.2f} units/s  "
              f"{t.duration_s():7.2f} s  period {t.period_s:5.1f} s  repeat {t.repeat}")
    return 0


def open_radio(args):
    log = open(args.log, "a") if args.log else None
    return open_backend(getattr(args, "radio", "id5100"), args.port, log)


def cmd_status(args):
    radio = open_radio(args)
    radio._w("fsk\r")
    for line in radio.lines(0.5):
        print(line)
    return 0


def cmd_cal_push(args):
    radio = open_radio(args)
    store = unit_store(radio, args)
    print(f"unit {store.data.get('unit')}, {store.path}")
    for band in ("a", "b"):
        cal = store.band(band)
        if cal:
            radio.apply_cal(cal, band)
            print(radio.check(f"fsk par {band}", "fsk par"))
    return 0


DEVIATION_MODES = ("pocsag", "g3ruh", "aprs", "afsk1200")


def cmd_tx(args):
    table = table_from(args)
    if args.repeat_table:
        table.repeat = args.repeat_table
    fam = next((f for f in WSJT if table.mode.startswith(f)), table.mode)
    target = args.dial + table.audio_hz
    band = band_of(target)
    radio = open_radio(args)
    cal = load_cal(radio, args, band)
    if args.k is not None:
        cal["k_mhz"] = int(round(args.k * 1000))
    if args.dsp_tau_ms is not None:
        cal["dsp_tau_ms"] = int(args.dsp_tau_ms)
    lever = choose_lever(table, cal, args.lever)
    if lever == "slow" and not cal.get("k_mhz"):
        raise SystemExit("no REFC calibration for this unit: run id5100_fsk_cal.py, or --k")
    if lever == "fast" and not cal.get("dsp_mhz"):
        raise SystemExit("no DSP TX DAC calibration for this unit: run id5100_fsk_cal.py "
                         "(--levers dsp)")
    if lever == "fast" and cal.get("dsp_tau_ms") and table.mode.startswith(("psk31", "rtty")):
        # The DV path settles from its key-up over a few of its time
        # constants (a 40-65 Hz offset fading over 0.5 s on 2 m, bench
        # 2026-12-18): send the mode's own idle meanwhile, so a receiver
        # locks on to it and the data comes after (PSK31's preamble of 12
        # was lost to it, RTTY's first character too)
        lead_s = 3 * cal["dsp_tau_ms"] / 1000.0
        if table.mode.startswith("psk31"):
            pre = max(args.preamble or 32, math.ceil(lead_s / 0.032))
            if pre != (args.preamble or 32):
                dm.log(f"psk31: {pre} preamble reversals ({lead_s:.1f} s, 3 x the DV path's tau)")
            args.preamble = pre
            table = table_from(args)
        else:
            table = table_from(args, idle_s=max(0.3, lead_s))
    if lever == "fast" and table.mode.startswith(DEVIATION_MODES):
        # The DAC's reach at this unit's gain (and the DV reg 6 it was
        # measured at) bounds the deviation: POCSAG's 4.5 kHz may not fit
        reach = 0.9 * 32767 * abs(cal["dsp_mhz"]) / 1000.0
        want = args.deviation or (4500.0 if table.mode.startswith("pocsag") else 3000.0)
        # APRS's 3 kHz may not fit either: v (the DV path's reg 6) raises
        # the DAC's reach; recalibrate the DSP lever after changing it
        dev = min(want, reach)
        if dev < want:
            dm.log(f"{table.mode}: deviation {dev:.0f} Hz, the DAC's reach at "
                   f"{cal['dsp_mhz']} mHz/count (asked {want:.0f})")
        table = table_from(args, deviation_hz=dev)
    if lever == "fast" and table.duration_s() > 65.0 and radio.dsp_feature() < 2:
        # The DSP's own ceiling, FSK_MAX_MS, is 16 bits of ms (id5100-dsp
        # digimodes 7bb1c85): a longer play is cut at 65.5 s
        raise SystemExit(f"{table.mode}: {table.duration_s():.1f} s on the DSP lever, past a "
                         "feature-1 DSP's 65.5 s ceiling (FSK_MAX_MS is 16 bits of ms): flash "
                         "the id5100-dsp with FSK feature 2 (and its main)")
    if args.max_key and table.duration_s() > args.max_key:
        raise SystemExit(f"{table.mode}: {table.duration_s():.2f} s on air, over --max-key "
                         f"{args.max_key} s (shorter message, or --repeat-table)")
    radio.apply_cal(cal, band)
    delay_s = args.delay
    if delay_s is None:
        # Before a DSP play the carrier sits at the table's mean: between
        # RTTY's mark and space, which a receiver reads as noise (bench
        # 2026-12-18: "VRYRY"); keep that short where nothing waits on a
        # period start
        delay_s = 0.1 if (lever == "fast" and not table.period_s) else 0.5
    max_s = min(120, math.ceil(table.duration_s() + delay_s + 3))
    radio.check(f"fsk max {max_s}")
    if lever == "slow":
        centre = radio.centre(band)
        carrier, offset = dm.best_offset(table, target, cal["k_mhz"], centre)
        radio.upload(table)
        how = f"REFC {cal['k_mhz']} mHz/count around {centre}"
    else:
        # The mean on the grid point: REFC stays at its centre
        carrier, offset = mean_on_grid(table, target)
        shift = carrier + offset - target
        if abs(shift) >= 1:
            dm.log(f"{table.mode}: tone 0 {shift:+.0f} Hz from dial + audio, at "
                   f"{table.audio_hz + shift:.0f} Hz audio (the mean on {carrier} Hz); "
                   f"`dial --mode {table.mode} --grid {carrier}` gives the dial for "
                   f"{table.audio_hz:.0f} Hz")
        radio.dsp_upload(table, cal.get("dsp_tau_ms") or 0)
        refc, levels = radio.dsp_plan(table, offset, cal.get("k_mhz") or 0, cal["dsp_mhz"])
        how = (f"DSP {cal['dsp_mhz']} mHz/count, REFC {refc:+d} counts, levels "
               f"{min(levels) / 1000:+.1f}..{max(levels) / 1000:+.1f} Hz")
    dm.log(f"{table.mode} {table.message!r}: carrier {carrier} Hz, tone 0 at {offset:+.1f} Hz "
           f"(dial {args.dial} + {table.audio_hz:.0f} Hz), {table.duration_s():.2f} s, "
           f"{lever} lever: {how}")
    ends = []
    try:
        for i in range(args.repeat):
            if table.period_s:
                t0 = dm.utc_next_start(table.period_s, table.start_s, delay_s + 0.5)
                # Skip periods for the duty cycle (every 2nd: TX half the time)
                if i and args.every > 1:
                    t0 += table.period_s * (args.every - 1)
                while time.time() < t0 - delay_s - 0.05:
                    time.sleep(0.01)
                delay_ms = max(200, int(round((t0 - time.time()) * 1000)))
            else:
                delay_ms = int(delay_s * 1000)
            if lever == "slow":
                ms = radio.go(carrier, offset, delay_ms)
            else:
                try:
                    ms = radio.dsp_go(carrier, refc, levels, delay_ms, max(1, table.repeat))
                except RuntimeError as e:
                    if "incomplete" not in str(e):
                        raise
                    # A mode change or a DSP restart since the load emptied
                    # the DSP's table (next-v2: it shares RAM with the PHYs):
                    # load it again, once
                    dm.log(f"{e}: the DSP's table was emptied; loading it again")
                    radio.dsp_upload(table, cal.get("dsp_tau_ms") or 0)
                    ms = radio.dsp_go(carrier, refc, levels, delay_ms, max(1, table.repeat))
            dm.log(f"go at {time.strftime('%H:%M:%S', time.gmtime())} UTC + {delay_ms} ms, "
                   f"{ms} ms")
            # Twice the time: an emulated radio runs slower than the wall clock
            end = radio.wait_end(2 * (ms + delay_ms) / 1000 + 5)
            dm.log(end)
            ends.append(end)
            if " done " not in end + " ":
                break
            if not table.period_s and i + 1 < args.repeat:
                time.sleep(args.gap)
    finally:
        if lever == "fast":
            radio.dsp_release()
    ok = all(" done " in e + " " for e in ends) and len(ends) == args.repeat
    print("tx ok" if ok else "tx FAILED", fam, len(ends))
    return 0 if ok else 1


def cmd_carrier(args):
    """A steady calibration carrier for `seconds` (the drift measurement):
    fsk cal, then fsk stop; the radio's ceiling still applies."""
    radio = open_radio(args)
    radio.check(f"fsk max {min(120, int(math.ceil(args.seconds)) + 2)}")
    radio.check(f"fsk cal {args.freq}")
    dm.log(f"carrier on {args.freq} Hz at Low for {args.seconds} s")
    end = None
    try:
        for line in radio.lines(args.seconds):
            if line.startswith("FSK END"):
                end = line
                break
    finally:
        if end is None:
            radio.check("fsk stop")
            end = radio.wait_end(3)
    print(end)
    return 0 if ("stop" in end or "timeout" in end) else 1


# ---- the discriminator stream ------------------------------------------------

def read_stream(radio, band, seconds, until=None, path="an", decim=48):
    """The discriminator for `seconds`: (samples, wall time of the first,
    rate). Lines are numbered: a gap shows as NaNs. path "an" is fsk rx
    (AN12 / AN1, 250 S/s), "dsp" fsk drx (the DSP's capture, 24000 / decim)."""
    t_start = time.time()
    rate, x = radio.rx_stream(band, seconds, path=path, decim=decim, until=until)
    if not len(x):
        return np.zeros(0), None, rate
    return x, t_start, rate


def disc_edges(x, rate, steps):
    """The stream's jumps at the HackRF's frequency steps: units per Hz from
    the jumps (which an AC-coupled stream keeps, unlike its plateaus) and
    the coupling's time constant from the decay after each. None when the
    jumps do not line up with the steps."""
    x = np.asarray(x, dtype=float)
    w, g = max(2, int(0.01 * rate)), max(1, int(0.004 * rate))
    c = np.cumsum(np.concatenate([[0.0], x]))
    idx = np.arange(w + g, len(x) - w - g)
    after = (c[idx + g + w] - c[idx + g]) / w
    before = (c[idx - g] - c[idx - g - w]) / w
    d = after - before
    want = np.diff(steps)
    # Local maxima of |d|, strongest first, at least a third of a step apart
    order = np.argsort(-np.abs(d))
    picks = []
    sep = int(0.3 * rate)
    floor = 0.5 * np.min(np.abs(want[want != 0])) / np.max(np.abs(want)) * np.abs(d).max()
    for i in order:
        if abs(d[i]) < floor:
            break
        if all(abs(i - p) > sep for p in picks):
            picks.append(int(i))
        if len(picks) >= 3 * len(want) + 2:
            break
    picks.sort()
    best = None
    for a in range(len(picks) - len(want) + 1):
        sel = picks[a:a + len(want)]
        j = d[sel]
        slope = float(np.dot(j, want) / np.dot(want, want))
        res = float(np.sqrt(np.mean((j - slope * want) ** 2)))
        if slope and (best is None or res < best[1]):
            best = (slope, res, sel)
    if best is None or best[1] > 0.25 * abs(best[0]) * np.mean(np.abs(want)):
        return None
    slope, res, sel = best
    taus, amps = [], []
    for e, dv in zip(sel, want):
        i0 = idx[e] + g
        seg = x[i0:i0 + int(0.5 * rate)]
        if len(seg) < 10:
            continue
        rest = float(np.median(seg[-max(2, len(seg) // 5):]))
        y = (seg - rest) / (slope * dv)
        ok = np.nonzero((y > 0.15) & (y < 1.2))[0]
        if len(ok) > 4 and ok[-1] - ok[0] > 4:
            t = ok / rate
            k, b0 = np.polyfit(t, np.log(y[ok]), 1)
            if k < 0:
                taus.append(-1.0 / k)
                # The jump itself, the decay extrapolated back to the edge
                amps.append(math.exp(b0 - k * g / rate))
    if taus and len(taus) >= len(want) // 2:
        slope *= float(np.median(amps))
    return {"units_per_hz": slope, "edge_rms_units": res,
            "hp_tau_s": float(np.median(taus)) if taus else None}


def undo_highpass(x, rate, tau_s, leak_hz=0.005):
    """The inverse of a first-order high-pass (the PCM3008's, about 3 Hz):
    x + (1 / tau) * its integral, the integral leaking below `leak_hz` so
    noise cannot walk it away."""
    out = np.empty(len(x))
    acc = 0.0
    a = 1.0 - 2 * math.pi * leak_hz / rate
    k = 1.0 / (tau_s * rate)
    for i, v in enumerate(np.nan_to_num(x)):
        acc = acc * a + v
        out[i] = v + k * acc
    return out


def disc_to_hz(x, disc):
    """Stream units to Hz from the channel centre."""
    return (x - disc["zero"]) / disc["units_per_hz"]


def resynth(trace_hz, rate, audio_hz=1500.0, span=None):
    """A frequency trace as 12 kHz audio for jt9: a tone following it, muted
    where it is noise."""
    tr = np.nan_to_num(trace_hz - np.nanmedian(trace_hz))
    k = max(1, int(0.1 * rate))
    loc = np.convolve(tr, np.ones(k) / k, mode="same")
    dev = np.sqrt(np.convolve((tr - loc) ** 2, np.ones(k) / k, mode="same"))
    lim = (span or 100.0)
    amp = ((np.abs(tr) < 2 * lim) & (dev < lim / 2)).astype(float)
    f = dm.upsample_trace(tr + audio_hz, rate, dm.AUDIO_RATE)
    a = dm.upsample_trace(amp, rate, dm.AUDIO_RATE)
    return a * np.sin(2 * np.pi * np.cumsum(f) / dm.AUDIO_RATE)


def cmd_rx(args):
    os.makedirs(args.out, exist_ok=True)
    radio = open_radio(args)
    disc = json.load(open(args.disc)) if args.disc else None
    if disc is None and args.units_per_hz:
        disc = {"zero": None, "units_per_hz": args.units_per_hz}
    m = args.mode.lower()
    fam = next((f for f in WSJT if m.startswith(f)), m)
    if fam in WSJT:
        table = dm.make_table(args.mode, "CQ K1ABC FN42")
        t0 = dm.utc_next_start(table.period_s, 0.0, 1.0)
        dur = table.period_s * args.periods
        while time.time() < t0 - 0.8:
            time.sleep(0.05)
        x, start, rate = read_stream(radio, args.band, 0, until=t0 + dur + 0.5,
                                     path=args.path, decim=args.decim)
    else:
        x, start, rate = read_stream(radio, args.band, args.seconds, path=args.path,
                                     decim=args.decim)
    np.savetxt(os.path.join(args.out, "stream.csv"), x, fmt="%.0f")
    good = x[~np.isnan(x)]
    if not len(good):
        print("stream: no samples")
        return 1
    print(f"stream: {len(x)} samples at {rate} S/s, {np.isnan(x).sum()} lost, mean "
          f"{np.mean(good):.1f} sd {np.std(good):.2f} ("
          f"{'the DSP capture units' if args.path == 'dsp' else 'units of 16 A/D readings'})")
    if disc is None:
        print("no stream calibration (--disc / --units-per-hz): raw only")
        return 0
    if disc.get("zero") is None:
        disc["zero"] = float(np.median(good))
    if disc.get("hp_tau_s") and args.path == "dsp":
        # The DSP's capture is AC-coupled (the PCM3008's high-pass): undo it,
        # or FT8's 160 ms tones droop into one another
        x = undo_highpass(x - disc["zero"], rate, disc["hp_tau_s"]) + disc["zero"]
    hz = disc_to_hz(x, disc)
    res = decode_disc(hz, args.mode, args.out, baud=args.baud, dit=args.dit,
                      t0=(t0 - start) if fam in WSJT else 0.0, periods=args.periods,
                      rate=rate)
    for r in res:
        print(r)
    return 0 if any(res) else 1


def decode_disc(hz, mode, out, baud=45.45, dit=3.0, t0=0.0, periods=1, rate=STREAM_RATE):
    """Decode a discriminator trace (Hz from the channel, rate):
    RTTY and QRSS here, the WSJT modes through jt9 on a tone that follows
    it. `t0` is the first period's start in the trace, s."""
    m = mode.lower()
    fam = next((f for f in WSJT if m.startswith(f)), m)
    hz = np.nan_to_num(hz, nan=float(np.nanmedian(hz)))
    if fam == "rtty":
        return [dm.rtty_decode(hz, rate, baud=baud)]
    if fam in ("qrss", "dfcw"):
        return [dm.morse_decode(hz, rate, dit, dual=(fam == "dfcw"))]
    table = dm.make_table(mode, "CQ K1ABC FN42")
    span = max(table.tones) * table.spacing_mhz / 1000
    sub = (m[4:] or "b").upper() if fam == "jt65" else ((m[-1] if m[-1] in "abcde" else "a").upper())
    res = []
    for p in range(periods):
        a = int(round((t0 + p * table.period_s) * rate))
        seg = hz[max(0, a):a + int(table.period_s * rate)]
        wav = os.path.join(out, f"rx{p}.wav")
        dm.write_wav(wav, resynth(seg, rate, 1500.0, span))
        res.append(dm.jt9_decode(wav, fam, rx_hz=1500, tol_hz=int(span) + 100, submode=sub,
                                 period=None if fam == "ft8" else table.period_s))
    return res


def cmd_disc_cal(args):
    """The HackRF steps a carrier around the radio's channel; the stream's
    plateaus against the known steps give units per Hz and the zero."""
    steps = [float(s) for s in args.steps.split(",")]
    radio = open_radio(args)
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    tx = subprocess.Popen([sys.executable, os.path.join(here, "id5100_hackrf.py"), "tx",
                           "--mode", "steps", "--freq", str(args.freq), "--steps", args.steps,
                           "--step-s", str(args.step_s), "--txvga", str(args.txvga)])
    try:
        x, _, rate = read_stream(radio, args.band, len(steps) * args.step_s + 4,
                                 path=args.path, decim=args.decim)
    finally:
        tx.wait(timeout=60)
    x = x[~np.isnan(x)]
    # Plateaus: runs where a 0.5 s median moves less than a tenth of the
    # largest step's change
    k = int(0.5 * rate)
    med = np.array([np.median(x[i:i + k]) for i in range(0, len(x) - k, k)])
    jumps = np.abs(np.diff(med))
    thr = 0.25 * np.percentile(jumps, 95) if len(jumps) else 0
    plateaus, droops, cur = [], [], [med[0]]

    def close(seg):
        # The level, and how far it moved across the plateau: a DC-coupled
        # tap holds it, an AC-coupled one decays towards the zero
        if len(seg) >= 2:
            plateaus.append(float(np.median(seg)))
            droops.append(float(seg[-1] - seg[0]))
    for v, j in zip(med[1:], jumps):
        if j > thr:
            close(cur)
            cur = [v]
        else:
            cur.append(v)
    close(cur)
    # The steps in order; the first plateau may be the carrier-less channel
    best = None
    for s0 in range(max(1, len(plateaus) - len(steps) + 1)):
        seq = plateaus[s0:s0 + len(steps)]
        if len(seq) != len(steps):
            continue
        slope, zero = np.polyfit(steps, seq, 1)
        res = np.array(seq) - (slope * np.array(steps) + zero)
        rms = float(np.sqrt(np.mean(res ** 2)))
        if best is None or rms < best[2]:
            best = (float(slope), float(zero), rms)
    edges = disc_edges(x, rate, steps) or {}
    if edges and (best is None or args.path == "dsp"):
        # AC-coupled: the plateaus decay, the jumps hold the gain
        best = (edges["units_per_hz"], float(np.median(x)), edges["edge_rms_units"])
    if best is None:
        raise SystemExit(f"plateaus {plateaus} do not match the steps {steps}")
    out = {"band": args.band, "freq": args.freq, "path": args.path, "rate": rate,
           "hp_tau_s": edges.get("hp_tau_s"), "edges": edges,
           "units_per_hz": best[0], "zero": best[1],
           "fit_rms_units": best[2], "plateaus": plateaus, "droops": droops, "steps_hz": steps,
           "noise_units": float(np.std(np.diff(x)) / math.sqrt(2)),
           "hz_per_unit": 1 / best[0] if best[0] else None}
    json.dump(out, open(args.out, "w"), indent=1)
    print(json.dumps(out))
    return 0


def main(argv=None, default_radio="id5100"):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    def common(p):
        p.add_argument("--port", required=True,
                       help="the radio's [DATA] serial port, or sim (a simulated radio)")
        p.add_argument("--radio", default=default_radio, help="backend (id5100)")
        p.add_argument("--log", help="append the console traffic here")

    def mode(p, message=True):
        p.add_argument("--mode", required=True,
                       help="ft8, ft4, q65[-15|30|60|120|300][a-e], jt65[a|b|c], wspr, msk144, "
                            "fsk441, rtty, rtty75, rtty100, qrss, dfcw, pocsag[512|1200|2400], "
                            "psk31, g3ruh (see: modes)")
        if message:
            p.add_argument("--message", default=None,
                           help="the message (APRS: may be left out with --status or a position)")
        p.add_argument("--audio", type=float, help="tone 0's audio frequency above the dial")
        p.add_argument("--ramp", type=float, help="transition ms (default per mode)")
        p.add_argument("--dit", type=float, default=3.0, help="QRSS dit, s")
        p.add_argument("--shift", type=float, help="RTTY 170 / QRSS 5 Hz")
        p.add_argument("--baud", type=float, default=45.45)
        p.add_argument("--preamble", type=int, help="PSK31 reversals / POCSAG bits")
        p.add_argument("--source", help="APRS: the source callsign (the message is the info field)")
        p.add_argument("--dest", help="APRS: the destination (APRS)")
        p.add_argument("--via", dest="path", help="APRS: the digipeater path (WIDE1-1; '' for none)")
        p.add_argument("--lat", type=float, help="APRS: a position report's latitude, degrees")
        p.add_argument("--lon", type=float, help="APRS: its longitude, degrees (west < 0)")
        p.add_argument("--comment", help="APRS: the position's comment")
        p.add_argument("--status", help="APRS: a status report (>text)")
        p.add_argument("--symbol", help="APRS: table and symbol characters (/>: a car)")
        p.add_argument("--postamble", type=int, help="PSK31 carrier bits")

    p = sub.add_parser("modes")
    p.set_defaults(func=cmd_modes)

    p = sub.add_parser("encode")
    mode(p)
    p.set_defaults(func=cmd_encode)

    p = sub.add_parser("dial", help="the dial that puts a mode's mean on a grid point")
    mode(p)
    p.add_argument("--grid", type=int, default=144175000)
    p.set_defaults(func=cmd_dial)

    p = sub.add_parser("status")
    common(p)
    p.set_defaults(func=cmd_status)

    p = sub.add_parser("cal-push")
    common(p)
    p.add_argument("--cal", help="calibration file (default: this unit's in the store)")
    p.set_defaults(func=cmd_cal_push)

    p = sub.add_parser("tx")
    common(p)
    mode(p)
    p.add_argument("--dial", type=int, required=True, help="USB dial frequency, Hz")
    p.add_argument("--cal", help="calibration file (default: this unit's in the store)")
    p.add_argument("--k", type=float, help="REFC Hz per count, overrides the store")
    p.add_argument("--lever", default="auto", choices=("auto", "slow", "fast"),
                   help="slow: REFC; fast: the DSP's TX DAC; auto: what the mode needs")
    p.add_argument("--repeat-table", type=int,
                   help="plays of the table per key-up (MSK144 / FSK441 fill their period)")
    p.add_argument("--deviation", type=float, help="POCSAG / 9600 bd deviation, Hz")
    p.add_argument("--dsp-tau-ms", type=float,
                   help="the DV path's coupling for the DSP's pre-compensation, ms "
                        "(overrides the store's dsp_tau_ms)")
    p.add_argument("--max-key", type=float,
                   help="refuse a key-up longer than this, s (the bench's limit)")
    p.add_argument("--repeat", type=int, default=1)
    p.add_argument("--every", type=int, default=2, help="WSJT: transmit every Nth period")
    p.add_argument("--delay", type=float,
                   help="key-up lead, s (0.5; 0.1 for a DSP play off the UTC schedule)")
    p.add_argument("--gap", type=float, default=5.0, help="RTTY/QRSS: s between repeats")
    p.set_defaults(func=cmd_tx)

    p = sub.add_parser("carrier")
    common(p)
    p.add_argument("--freq", type=int, required=True, help="on the 5 kHz grid")
    p.add_argument("--seconds", type=float, default=60.0, help="at most 118")
    p.set_defaults(func=cmd_carrier)

    p = sub.add_parser("rx")
    common(p)
    mode(p, message=False)
    p.add_argument("--band", default="a", choices=("a", "b"))
    p.add_argument("--seconds", type=float, default=30.0)
    p.add_argument("--periods", type=int, default=2)
    p.add_argument("--disc", help="stream calibration JSON from disc-cal")
    p.add_argument("--units-per-hz", type=float, help="instead of --disc")
    p.add_argument("--path", default="dsp", choices=("dsp", "an"),
                   help="dsp: fsk drx (the DSP's capture); an: fsk rx (AN12 / AN1, 250 S/s)")
    p.add_argument("--decim", type=int, default=48, help="dsp: decimation from 24 kHz (>= 32)")
    p.add_argument("--out", default="digi_rx")
    p.set_defaults(func=cmd_rx)

    p = sub.add_parser("disc-cal")
    common(p)
    p.add_argument("--band", default="a", choices=("a", "b"))
    p.add_argument("--freq", type=int, required=True, help="the radio's receive channel, Hz")
    p.add_argument("--steps", default="0,1000,-1000,2000,-2000,0")
    p.add_argument("--step-s", type=float, default=3.0)
    p.add_argument("--txvga", type=int, default=0)
    p.add_argument("--path", default="dsp", choices=("dsp", "an"))
    p.add_argument("--decim", type=int, default=48)
    p.add_argument("--out", default="disc_cal.json")
    p.set_defaults(func=cmd_disc_cal)

    args = ap.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
