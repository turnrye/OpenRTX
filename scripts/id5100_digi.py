#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Drive the ID-5100's direct-carrier FSK engine over its [DATA] console.

  encode    print the table a message makes (no radio)
  status    the engine's state and both bands' values
  cal-push  send a calibration JSON (id5100_fsk_cal.py) to the radio
  tx        transmit FT8 / Q65 / JT65 on the UTC schedule, or RTTY / QRSS now
  carrier   key the calibration carrier for N seconds (drift, power checks)
  rx        receive through the radio's discriminator stream (fsk rx)
  disc-cal  calibrate that stream against a HackRF's frequency steps

The radio keeps each key-up at Low power, inside 144-148 / 420-450 MHz and
under its ceiling, whatever this sends (fsk.h). Every TX into a dummy load.

Run with: uv run --with pyserial --with numpy scripts/id5100_digi.py ...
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

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import id5100_digimodes as dm  # noqa: E402

WSJT = ("ft8", "q65", "jt65")
STREAM_RATE = 250               # fsk rx samples per second
STREAM_LINE = 25                # samples per R line


def table_from(args):
    kw = {}
    if args.ramp is not None:
        kw["ramp_ms"] = args.ramp
    if args.audio is not None:
        kw["audio_hz"] = args.audio
    m = args.mode.lower()
    if m in ("qrss", "dfcw"):
        kw.update(dit_s=args.dit, shift_hz=args.shift or 5.0)
    if m == "rtty":
        kw.update(shift_hz=args.shift or 170.0, baud=args.baud)
    return dm.make_table(args.mode, args.message, **kw)


def band_of(hz):
    return "a" if hz < 400000000 else "b"


def load_cal(path, band):
    if not path:
        return {}
    cal = json.load(open(path))
    return cal.get(band, cal)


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
    return 0


def open_radio(args):
    log = open(args.log, "a") if args.log else None
    return dm.Radio(args.port, log)


def cmd_status(args):
    radio = open_radio(args)
    radio._w("fsk\r")
    for line in radio.lines(0.5):
        print(line)
    return 0


def cmd_cal_push(args):
    radio = open_radio(args)
    cal = json.load(open(args.cal))
    for band in ("a", "b"):
        if band in cal:
            radio.set_params(band, cal[band])
            print(radio.check(f"fsk par {band}", "fsk par"))
    return 0


def cmd_tx(args):
    table = table_from(args)
    fam = next((f for f in WSJT if table.mode.startswith(f)), table.mode)
    target = args.dial + table.audio_hz
    band = band_of(target)
    radio = open_radio(args)
    cal = load_cal(args.cal, band)
    if args.k is not None:
        cal["k_mhz"] = int(round(args.k * 1000))
    if not cal.get("k_mhz"):
        raise SystemExit("no REFC calibration: run id5100_fsk_cal.py, or give --k Hz/count")
    radio.set_params(band, cal)
    centre = radio_centre(radio, band)
    carrier, offset = dm.best_offset(table, target, cal["k_mhz"], centre)
    delay_s = args.delay
    max_s = min(120, math.ceil(table.duration_s() + delay_s + 3))
    radio.check(f"fsk max {max_s}")
    radio.upload(table)
    dm.log(f"{table.mode} {table.message!r}: carrier {carrier} Hz, tone 0 at {offset:+d} Hz "
           f"(dial {args.dial} + {table.audio_hz:.0f} Hz), {table.duration_s():.2f} s, "
           f"REFC {cal['k_mhz']} mHz/count around {centre}")
    ends = []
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
        ms = radio.go(carrier, offset, delay_ms)
        dm.log(f"go at {time.strftime('%H:%M:%S', time.gmtime())} UTC + {delay_ms} ms, {ms} ms")
        # Twice the time: an emulated radio runs slower than the wall clock
        end = radio.wait_end(2 * (ms + delay_ms) / 1000 + 5)
        dm.log(end)
        ends.append(end)
        if " done " not in end + " ":
            break
        if not table.period_s and i + 1 < args.repeat:
            time.sleep(args.gap)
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

def read_stream(radio, band, seconds, until=None):
    """fsk rx for `seconds`: (samples, wall time of the first). Lines are
    numbered: a gap shows as NaNs."""
    radio.check(f"fsk rx {band}", "fsk rx")
    lines = {}
    t_first = []
    end = until or (time.time() + seconds)
    for l in radio.lines(1.0):
        m = re.fullmatch(r"R ([0-9A-F]{4}) ([0-9A-F]{100})", l)
        if m:
            n = int(m.group(1), 16)
            lines[n] = [int(m.group(2)[i:i + 4], 16) for i in range(0, 100, 4)]
            t_first.append(time.time() - (n + 1) * STREAM_LINE / STREAM_RATE)
        if time.time() > end:
            break
    radio.stop()
    radio.wait_end(3)
    if not lines:
        return np.zeros(0), None
    # Line numbers wrap at 0x10000 (1.8 h): not an issue here
    last = max(lines)
    x = np.full((last + 1) * STREAM_LINE, np.nan)
    for n, v in lines.items():
        x[n * STREAM_LINE:(n + 1) * STREAM_LINE] = v
    return x, float(np.median(t_first))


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
        x, start = read_stream(radio, args.band, 0, until=t0 + dur + 0.5)
    else:
        x, start = read_stream(radio, args.band, args.seconds)
    np.savetxt(os.path.join(args.out, "stream.csv"), x, fmt="%.0f")
    good = x[~np.isnan(x)]
    print(f"stream: {len(x)} samples, {np.isnan(x).sum()} lost, mean {np.mean(good):.1f} "
          f"sd {np.std(good):.2f} (units of 16 A/D readings)")
    if disc is None:
        print("no stream calibration (--disc / --units-per-hz): raw only")
        return 0
    if disc.get("zero") is None:
        disc["zero"] = float(np.median(good))
    hz = disc_to_hz(x, disc)
    res = decode_disc(hz, args.mode, args.out, baud=args.baud, dit=args.dit,
                      t0=(t0 - start) if fam in WSJT else 0.0, periods=args.periods)
    for r in res:
        print(r)
    return 0 if any(res) else 1


def decode_disc(hz, mode, out, baud=45.45, dit=3.0, t0=0.0, periods=1):
    """Decode a discriminator trace (Hz from the channel, STREAM_RATE):
    RTTY and QRSS here, the WSJT modes through jt9 on a tone that follows
    it. `t0` is the first period's start in the trace, s."""
    m = mode.lower()
    fam = next((f for f in WSJT if m.startswith(f)), m)
    hz = np.nan_to_num(hz, nan=float(np.nanmedian(hz)))
    if fam == "rtty":
        return [dm.rtty_decode(hz, STREAM_RATE, baud=baud)]
    if fam in ("qrss", "dfcw"):
        return [dm.morse_decode(hz, STREAM_RATE, dit, dual=(fam == "dfcw"))]
    table = dm.make_table(mode, "CQ K1ABC FN42")
    span = max(table.tones) * table.spacing_mhz / 1000
    sub = (m[4:] or "b").upper() if fam == "jt65" else ((m[-1] if m[-1] in "abcde" else "a").upper())
    res = []
    for p in range(periods):
        a = int(round((t0 + p * table.period_s) * STREAM_RATE))
        seg = hz[max(0, a):a + int(table.period_s * STREAM_RATE)]
        wav = os.path.join(out, f"rx{p}.wav")
        dm.write_wav(wav, resynth(seg, STREAM_RATE, 1500.0, span))
        res.append(dm.jt9_decode(wav, fam, rx_hz=1500, tol_hz=int(span) + 100, submode=sub,
                                 period=None if fam == "ft8" else table.period_s))
    return res


def cmd_disc_cal(args):
    """The HackRF steps a carrier around the radio's channel; the stream's
    plateaus against the known steps give units per Hz and the zero."""
    steps = [float(s) for s in args.steps.split(",")]
    radio = open_radio(args)
    here = os.path.dirname(os.path.abspath(__file__))
    tx = subprocess.Popen([sys.executable, os.path.join(here, "id5100_hackrf.py"), "tx",
                           "--mode", "steps", "--freq", str(args.freq), "--steps", args.steps,
                           "--step-s", str(args.step_s), "--txvga", str(args.txvga)])
    try:
        x, _ = read_stream(radio, args.band, len(steps) * args.step_s + 4)
    finally:
        tx.wait(timeout=60)
    x = x[~np.isnan(x)]
    # Plateaus: runs where a 0.5 s median moves less than a tenth of the
    # largest step's change
    k = int(0.5 * STREAM_RATE)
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
    if best is None:
        raise SystemExit(f"plateaus {plateaus} do not match the steps {steps}")
    out = {"band": args.band, "freq": args.freq, "units_per_hz": best[0], "zero": best[1],
           "fit_rms_units": best[2], "plateaus": plateaus, "droops": droops, "steps_hz": steps,
           "noise_units": float(np.std(np.diff(x)) / math.sqrt(2)),
           "hz_per_unit": 1 / best[0] if best[0] else None}
    json.dump(out, open(args.out, "w"), indent=1)
    print(json.dumps(out))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    def common(p):
        p.add_argument("--port", required=True, help="the radio's [DATA] serial port")
        p.add_argument("--log", help="append the console traffic here")

    def mode(p, message=True):
        p.add_argument("--mode", required=True,
                       help="ft8, q65[-15|30|60|120|300][a-e], jt65[a|b|c], rtty, qrss, dfcw")
        if message:
            p.add_argument("--message", required=True)
        p.add_argument("--audio", type=float, help="tone 0's audio frequency above the dial")
        p.add_argument("--ramp", type=int, help="transition ms (default per mode)")
        p.add_argument("--dit", type=float, default=3.0, help="QRSS dit, s")
        p.add_argument("--shift", type=float, help="RTTY 170 / QRSS 5 Hz")
        p.add_argument("--baud", type=float, default=45.45)

    p = sub.add_parser("encode")
    mode(p)
    p.set_defaults(func=cmd_encode)

    p = sub.add_parser("status")
    common(p)
    p.set_defaults(func=cmd_status)

    p = sub.add_parser("cal-push")
    common(p)
    p.add_argument("--cal", required=True)
    p.set_defaults(func=cmd_cal_push)

    p = sub.add_parser("tx")
    common(p)
    mode(p)
    p.add_argument("--dial", type=int, required=True, help="USB dial frequency, Hz")
    p.add_argument("--cal", help="calibration JSON from id5100_fsk_cal.py")
    p.add_argument("--k", type=float, help="REFC Hz per count, overrides the JSON")
    p.add_argument("--repeat", type=int, default=1)
    p.add_argument("--every", type=int, default=2, help="WSJT: transmit every Nth period")
    p.add_argument("--delay", type=float, default=0.5, help="key-up lead, s")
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
    p.add_argument("--out", default="digi_rx")
    p.set_defaults(func=cmd_rx)

    p = sub.add_parser("disc-cal")
    common(p)
    p.add_argument("--band", default="a", choices=("a", "b"))
    p.add_argument("--freq", type=int, required=True, help="the radio's receive channel, Hz")
    p.add_argument("--steps", default="0,1000,-1000,2000,-2000,0")
    p.add_argument("--step-s", type=float, default=3.0)
    p.add_argument("--txvga", type=int, default=0)
    p.add_argument("--out", default="disc_cal.json")
    p.set_defaults(func=cmd_disc_cal)

    args = ap.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
