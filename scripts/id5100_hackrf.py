#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""HackRF side of the ID-5100 direct-carrier FSK bench.

  rx       capture around a dial frequency, USB-demodulate to 12 kHz audio,
           decode (jt9 for FT8 / Q65 / JT65, here for RTTY / QRSS) and
           report the carrier's offset, drift and tone error
  carrier  measure a steady carrier (offset, drift) for N seconds
  tx       transmit FT8 / Q65 / JT65 / RTTY / QRSS (or frequency steps) as
           single-tone FSK, for the radio's receive tests
  sim      the rx chain without hardware: the radio's REFC-quantized carrier
           synthesized as HackRF IQ (noise, DC spike, a frequency error),
           then demodulated and decoded by the same code

Run with: uv run --with numpy scripts/id5100_hackrf.py <command> ...
Every TX into a dummy load; the HackRF >= 40 dB down from the radio.
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import id5100_digimodes as dm  # noqa: E402
from digimodes import decoders  # noqa: E402

WSJT = ("ft8", "q65", "jt65")
# The modes digimodes/modes.py added, decoded by analyze_fast(): periodic
# ones on the UTC schedule, the others in a --seconds window
FAST_PERIODIC = ("ft4", "msk144", "fsk441", "wspr")
FAST_NOW = ("pocsag", "g3ruh", "psk31", "bpsk31", "aprs", "afsk1200")
MAX_LNA, MAX_VGA = 16, 20     # while the radio keys into the pad


def family(mode):
    m = mode.lower()
    for f in FAST_PERIODIC + FAST_NOW:
        if m.startswith(f):
            return f
    if m.startswith("rtty") and m != "rtty":
        return "rtty"
    for f in WSJT + ("rtty", "qrss", "dfcw"):
        if m.startswith(f):
            return f
    raise SystemExit(f"unknown mode {mode}")


def table_for(args, message=None):
    msg = message or args.message
    kw = {}
    if getattr(args, "ramp", None) is not None:
        kw["ramp_ms"] = args.ramp
    if getattr(args, "audio", None) is not None:
        kw["audio_hz"] = args.audio
    f = family(args.mode)
    if f in ("qrss", "dfcw"):
        kw.update(dit_s=args.dit, shift_hz=args.shift)
    if f in ("aprs", "afsk1200") and ">" not in msg.split(":", 1)[0]:
        # rx needs the mode's timing only; tx a whole "SRC>APRS,PATH:info"
        msg = "N0CALL>APRS:" + msg
    t = dm.make_table(args.mode, msg, **kw)
    if getattr(args, "repeat_table", None):
        t.repeat = args.repeat_table
    return t


def submode(mode):
    m = mode.lower()
    if m.startswith("jt65"):
        return (m[4:] or "b").upper()
    if m.startswith("q65"):
        return (m[-1] if m[-1] in "abcde" else "a").upper()
    return "A"


# ---- analysis of a captured window -------------------------------------------

def find_signal(bb, fs, lo=-6000.0, hi=9000.0):
    """The strongest narrow line between lo and hi (Hz) of the window."""
    seg = bb[: min(len(bb), int(fs * 8))]
    return dm.peak_freq(seg, fs, lo, hi, pad=2)[0]


def tone_residuals(bb, fs, table, t0_s, f0_hz):
    """Per-symbol carrier frequency minus the table's tone (Hz): the drift and
    the tone error. `t0_s` is the first symbol's start in the window, `f0_hz`
    tone 0's frequency in the baseband."""
    span = max(table.tones) * table.spacing_mhz / 1000.0
    rate = 1000
    tr = dm.freq_trace(bb, fs, f0_hz + span / 2, bw_hz=span / 2 + 60, out_rate=rate)
    res, t = [], t0_s
    for tone, u in zip(table.tones, table.units):
        d = u * table.unit_us / 1e6
        a, b = int((t + 0.2 * d) * rate), int((t + 0.8 * d) * rate)
        if 0 <= a < b <= len(tr):
            res.append((t + d / 2, float(np.median(tr[a:b])) - f0_hz
                        - tone * table.spacing_mhz / 1000.0))
        t += d
    if len(res) < 3:
        return None
    ts, r = np.array(res).T
    slope, icpt = np.polyfit(ts, r, 1)
    fit = slope * ts + icpt
    return {"offset_hz": float(np.mean(r)), "drift_hz": float(slope * (ts[-1] - ts[0])),
            "tone_rms_hz": float(np.sqrt(np.mean((r - fit) ** 2))),
            "tone_max_hz": float(np.max(np.abs(r - fit)))}


def spur_dbc(bb, fs, f0, span, guard=200.0, reach=10000.0):
    """The strongest component more than `guard` Hz outside the signal's
    span (tone 0 at f0), within +-reach, against the signal's peak; the
    floor is the HackRF's own dynamic range."""
    n = 1 << int(np.log2(fs))                  # ~1 s FFTs, averaged
    segs = [bb[i:i + n] for i in range(0, len(bb) - n, n)]
    if not segs:
        return None
    win = np.hanning(n)
    p = np.mean([np.abs(np.fft.fft(s * win)) ** 2 for s in segs], axis=0)
    f = np.fft.fftfreq(n, 1 / fs)
    inside = (f >= f0 - guard / 4) & (f <= f0 + span + guard / 4)
    outside = ((f < f0 - guard) | (f > f0 + span + guard)) & (np.abs(f - f0) < reach)
    if not inside.any() or not outside.any():
        return None
    return round(float(10 * np.log10(p[outside].max() / p[inside].max())), 1)


def band_low_edge(bb, fs, span, lo=-6000.0, hi=9000.0):
    """The lower edge of the strongest band about `span` Hz wide: where the
    spectrum (1 Hz bins, smoothed over 3 Hz) first rises over a tenth of the
    way from its median to the band's peak. None when nothing stands out."""
    n = len(bb)
    if n < fs:
        return None
    spec = np.abs(np.fft.fftshift(np.fft.fft(bb[:int(n // fs * fs)].astype(np.complex64))))
    f = np.fft.fftshift(np.fft.fftfreq(len(spec), 1 / fs))
    sel = (f >= lo) & (f <= hi)
    f, p = f[sel], spec[sel] ** 2
    step = max(1, int(round(1.0 / (f[1] - f[0]))))
    p = p[:len(p) // step * step].reshape(-1, step).sum(axis=1)
    f = f[:len(f) // step * step].reshape(-1, step).mean(axis=1)
    p = np.convolve(p, np.ones(3) / 3, mode="same")
    med = np.median(p)
    pk = int(np.argmax(p))
    if p[pk] < 10 * med:
        return None
    thr = med + 0.1 * (p[pk] - med)
    # From the peak down to where the band ends (a gap over 2 tones' worth)
    i = pk
    gap = 0
    lowest = pk
    while i > 0 and f[pk] - f[i] < span + 20:
        i -= 1
        if p[i] > thr:
            lowest, gap = i, 0
        else:
            gap += 1
            if gap > 12:
                break
    return float(f[lowest])


def analyze_wsjt(bb, fs, args, out_dir, tag, expect=None):
    """A WSJT period window (dial at 0 Hz, window starting at the period's
    boundary): auto-centre, USB audio, jt9, residuals."""
    f = family(args.mode)
    table0 = table_for(args, expect or "CQ K1ABC FN42")
    span = max(table0.tones) * table0.spacing_mhz / 1000.0
    shift = 0.0
    tol = getattr(args, "tol", None) or 100
    if args.auto_center:
        # Tone 0, the band's lower edge (Q65's and JT65's sync tone, in
        # FT8's Costas arrays), onto the audio frequency asked. Centring the
        # strongest line on the span put sync-heavy modes half a span high
        # (bench 2026-12-18: Q65 at 1610 Hz for 1500, JT65 +172 Hz)
        lo_edge = band_low_edge(bb, fs, span)
        shift = (lo_edge - table0.audio_hz) if lo_edge is not None else (
            find_signal(bb, fs) - (table0.audio_hz + span / 2))
        tol = 50
    t = np.arange(len(bb)) / fs
    bbs = (bb * np.exp(-2j * np.pi * shift * t)).astype(np.complex64)
    audio = dm.usb_audio(bbs, fs)
    wav = os.path.join(out_dir, f"{tag}.wav")
    dm.write_wav(wav, audio)
    # JT65's search band around the signal only: from 200 to 4000 Hz jt9
    # reported an alias of the message (-19 dB, 870 Hz) and dropped the real
    # one (-1 dB, 1439 Hz) as its duplicate
    dec = dm.jt9_decode(wav, f, rx_hz=table0.audio_hz, tol_hz=tol, submode=submode(args.mode),
                        period=None if f == "ft8" else table0.period_s,
                        band=(table0.audio_hz - tol, table0.audio_hz + span + tol))
    rep = {"tag": tag, "shift_hz": round(shift, 1), "decodes": dec, "wav": wav,
           "spur_dbc": spur_dbc(bbs, fs, table0.audio_hz, span)}
    if dec:
        snr, dt, freq, msg = dec[0]
        rep["carrier_offset_hz"] = round(freq + shift - table0.audio_hz, 1)
        try:
            table = table_for(args, expect or msg)
            rep["residuals"] = tone_residuals(bbs, fs, table, table.start_s + dt, freq)
        except (ValueError, FileNotFoundError) as e:
            rep["residuals"] = f"n/a ({e})"
    return rep


def analyze_slow(bb, fs, args, out_dir, tag):
    """RTTY / QRSS / DFCW: the carrier's frequency trace, decoded here."""
    f = family(args.mode)
    peak = find_signal(bb, fs)
    if f == "rtty":
        shift = args.shift if args.shift else 170.0
        rate = 1000
        tr, mag = dm.freq_trace(bb, fs, peak, bw_hz=shift + 150, out_rate=rate, magnitude=True)
        on = dm.present(mag, rate)
        idx = np.nonzero(on)[0]
        if len(idx):
            tr = tr[idx[0]:idx[-1] + 1]
        text = dm.rtty_decode(tr, rate, baud=args.baud)
    else:
        rate = 50
        tr, mag = dm.freq_trace(bb, fs, peak, bw_hz=max(30.0, 4 * args.shift), out_rate=rate,
                                magnitude=True)
        # Smooth over a tenth of a dit
        k = max(1, int(args.dit * rate / 10))
        tr = np.convolve(tr, np.ones(k) / k, mode="same")
        text = dm.morse_decode(tr, rate, args.dit, dual=(f == "dfcw"), on=dm.present(mag, rate))
        png = os.path.join(out_dir, f"{tag}_waterfall.png")
        slow = dm.Decimator(fs, peak - 20, 120).feed(bb.astype(np.complex64))  # 1 kHz
        dm.spectrogram_png(png, slow, fs / 120, 4096, 250, -20, 60)
    np.savetxt(os.path.join(out_dir, f"{tag}_trace.csv"),
               np.column_stack([np.arange(len(tr)) / rate, tr]), fmt="%.4f", delimiter=",")
    return {"tag": tag, "carrier_hz": round(peak, 1), "text": text}


def analyze_fast(bb, fs, args, out_dir, tag, table):
    """The modes of digimodes/modes.py, the dial at 0 Hz: an SSB receiver's
    audio for FT4 / MSK144 / FSK441 / WSPR / PSK31, an FM discriminator's for
    POCSAG and 9600 bd, then the decoders (digimodes/decoders.py)."""
    f = family(args.mode)
    rep = {"tag": tag, "mode": args.mode}
    if f in ("pocsag", "g3ruh", "aprs", "afsk1200"):
        # The channel centre sits on the dial (the table's mean)
        dev = 4500.0 if f == "pocsag" else 3000.0
        afsk = f in ("aprs", "afsk1200")
        baud = 1200.0 if afsk else 1.0 / table.unit_s
        rate = decoders.MULTIMON_RATE if f == "pocsag" else 48000
        # Carson: AFSK's 2200 Hz tone on top of the deviation
        tr, mag = dm.freq_trace(bb, fs, 0.0, bw_hz=min(rate / 2 - 100,
                                                       dev + (2500 if afsk else 1.5 * baud)),
                                out_rate=rate, magnitude=True)
        on = np.nonzero(dm.present(mag, rate))[0]
        # The burst alone, by its envelope (a median over what present()
        # also let in of the noise read -5074 Hz for a POCSAG page on the
        # bench): FSK's mean is its channel centre
        sm = np.convolve(mag, np.ones(rate // 100) / (rate // 100), mode="same")
        burst = sm > 0.3 * sm.max() if len(sm) else sm.astype(bool)
        rep["carrier_hz"] = float(np.mean(tr[burst])) if burst.any() else None
        rep["burst_s"] = round(float(burst.sum()) / rate, 3)
        if len(on):
            tr = tr[max(0, on[0] - rate // 20):on[-1] + rate // 20]
            tr = tr - np.median(tr)
        disc = tr / (2 * dev)
        if f == "pocsag":
            rep["decodes"] = [list(p) for p in
                              decoders.pocsag_decode(disc, rate, baud=int(round(baud)))]
        elif afsk:
            # Bell 202 AFSK: the discriminator's audio is the modem's tones
            rep["decodes"] = (decoders.ax25_decode(disc, rate, baud=1200)
                              or decoders.afsk1200_multimon(disc, rate))
        else:
            rep["decodes"] = decoders.ax25_decode(disc, rate) or decoders.g3ruh_decode(disc, rate)
        np.save(os.path.join(out_dir, f"{tag}_disc.npy"), tr.astype(np.float32))
        return rep
    # Centre the burst where the table puts it: the HackRF's and the radio's
    # frequency errors (a few hundred Hz on 2 m) would take PSK31 out of its
    # decoder's +-40 Hz and shift every report
    from digimodes.modes import mean_offset_hz
    want = table.audio_hz + mean_offset_hz(table)
    span = (max(table.offsets_mhz()) - min(table.offsets_mhz())) / 1000.0
    tr, mag = dm.freq_trace(bb, fs, want, bw_hz=min(1900.0, span / 2 + 300), out_rate=4000,
                            magnitude=True)
    on = np.nonzero(dm.present(mag, 4000))[0]
    if len(on) > 400:
        delta = float(np.mean(tr[on]) - want)
        rep["carrier_offset_hz"] = round(delta, 1)
        if not args.no_centre:
            bb = bb * np.exp(-2j * np.pi * delta * np.arange(len(bb)) / fs).astype(np.complex64)
    audio = dm.usb_audio(bb, fs)
    wav = os.path.join(out_dir, f"{tag}.wav")
    dm.write_wav(wav, audio)
    rep["wav"] = wav
    if f == "ft4":
        rep["decodes"] = decoders.ft4_decode(audio)
    elif f == "msk144":
        rep["decodes"] = decoders.msk144_decode(audio)
    elif f == "wspr":
        rep["decodes"] = decoders.wspr_decode(audio, dial_mhz=args.dial / 1e6)
    elif f == "fsk441":
        rep["text"] = decoders.fsk441_decode(audio, audio_hz=table.audio_hz)
    else:
        rep["text"] = decoders.psk31_decode(audio, audio_hz=table.audio_hz)
    return rep


def wait_burst(stream, max_s, block_s=0.01, rise_db=10.0, hang_s=0.3, pad_s=0.3):
    """Arm on a carrier: the noise floor from the first 0.5 s, then a burst
    from the first 10 ms block `rise_db` over it to the first `hang_s` back
    under; (start, end) wall times padded by `pad_s`, or (None, None) when
    nothing comes within `max_s`."""
    t_arm = time.time()
    time.sleep(0.6)
    floor = None
    last = t_arm
    start = end = None
    quiet_since = None
    while time.time() < t_arm + max_s:
        now = time.time() - 0.05
        x = stream.window(last, now)
        n = int(block_s * dm.STAGE1_RATE)
        if len(x) >= n:
            k = len(x) // n
            p = np.mean(np.abs(x[:k * n].reshape(k, n)) ** 2, axis=1)
            for i, pi in enumerate(p):
                t = last + (i + 0.5) * block_s
                if floor is None:
                    continue
                if start is None:
                    if pi > floor * 10 ** (rise_db / 10):
                        start = t
                        dm.log(f"carrier at {time.strftime('%H:%M:%S', time.gmtime(t))} UTC")
                elif pi < floor * 10 ** (rise_db / 20):
                    quiet_since = quiet_since or t
                    if t - quiet_since >= hang_s:
                        end = quiet_since
                        break
                else:
                    quiet_since = None
            if floor is None:
                floor = float(np.median(p)) + 1e-12
            last = last + k * block_s
        if end is not None:
            break
        time.sleep(0.2)
    if start is None:
        return None, None
    if end is None:
        end = time.time()
    return start - pad_s, end + pad_s


# ---- commands ----------------------------------------------------------------

def cmd_rx(args):
    f = family(args.mode)
    args.message = args.expect or "CQ K1ABC FN42"
    os.makedirs(args.out, exist_ok=True)
    if args.lna > MAX_LNA or args.vga > MAX_VGA:
        raise SystemExit(f"with the radio keying into the pad: --lna <= {MAX_LNA}, "
                         f"--vga <= {MAX_VGA}, never the RF amp")
    # Receiving the radio: never the HackRF's RF amp
    stream = dm.HackrfStream(args.dial, args.lna, args.vga, False, args.ppm)
    reports = []
    try:
        if f in FAST_PERIODIC + FAST_NOW:
            table = table_for(args, args.expect or args.message)
            n = args.periods if (f in FAST_PERIODIC and table.period_s) else 1
            first = (dm.utc_next_start(table.period_s, 0.0, 0.5)
                     if (f in FAST_PERIODIC and table.period_s) else None)
            for i in range(n):
                if first is not None:
                    # Consecutive periods: the stream keeps every sample, so a
                    # window is cut after its period whatever the analysis of
                    # the last one took (the first version waited for the
                    # next period start after it, so it heard every other one)
                    t0 = first + i * table.period_s
                    t1 = t0 + table.period_s
                elif args.arm:
                    # Wait for the burst: a DSP play starts only after its
                    # upload, many seconds after the command (bench
                    # 2026-12-18: ~9 s for an APRS packet), and a fixed
                    # window from now missed it
                    t0, t1 = wait_burst(stream, args.seconds)
                    if t0 is None:
                        dm.log(f"no carrier heard in {args.seconds:.0f} s")
                        reports.append({"mode": args.mode, "error": "no carrier"})
                        continue
                else:
                    t0 = time.time() + 0.5
                    t1 = t0 + args.seconds
                dm.log(f"capturing {time.strftime('%H:%M:%S', time.gmtime(t0))} UTC "
                       f"+ {t1 - t0:.1f} s")
                while time.time() < t1 + 0.3:
                    time.sleep(0.1)
                bb = stream.window(t0, t1)
                rep = analyze_fast(bb, dm.STAGE1_RATE, args, args.out,
                                   time.strftime("%H%M%S", time.gmtime(t0)), table)
                rep["clip_fraction"] = stream.clip_fraction()
                dm.log(json.dumps(rep, default=str))
                reports.append(rep)
                if args.save_iq:
                    np.save(os.path.join(args.out, rep["tag"] + ".npy"), bb)
        elif f in WSJT:
            table = table_for(args, args.expect or "CQ K1ABC FN42")
            first = dm.utc_next_start(table.period_s, 0.0, 0.5)
            for i in range(args.periods):
                # Consecutive periods (see the fast modes above)
                t0 = first + i * table.period_s
                if i == 0:
                    dm.log(f"capturing from {time.strftime('%H:%M:%S', time.gmtime(t0))} UTC")
                while time.time() < t0 + table.period_s + 0.3:
                    time.sleep(0.1)
                bb = stream.window(t0, t0 + table.period_s)
                if len(bb) < table.period_s * dm.STAGE1_RATE * 0.9:
                    dm.log(f"period {i}: short capture ({len(bb)} samples)")
                rep = analyze_wsjt(bb, dm.STAGE1_RATE, args, args.out,
                                   time.strftime("%H%M%S", time.gmtime(t0)), args.expect)
                dm.log(json.dumps(rep))
                reports.append(rep)
                if args.save_iq:
                    np.save(os.path.join(args.out, rep["tag"] + ".npy"), bb)
        else:
            if f == "rtty" and args.mode.lower() != "rtty":
                # rtty75 / rtty100 / -850: the table knows its rate and shift
                t = table_for(args, "RY")
                args.baud = 1.0 / (2 * t.unit_s)
                args.shift = t.spacing_mhz / 1000.0
            t0 = time.time() + 0.5
            time.sleep(args.seconds + 0.8)
            bb = stream.window(t0, t0 + args.seconds)
            rep = analyze_slow(bb, dm.STAGE1_RATE, args, args.out, time.strftime("%H%M%S"))
            dm.log(json.dumps(rep))
            reports.append(rep)
    finally:
        stream.close()
    json.dump(reports, open(os.path.join(args.out, "rx_report.json"), "w"), indent=1,
              default=str)
    ok = [r for r in reports if r.get("decodes") or r.get("text")]
    clip = max((r.get("clip_fraction", 0.0) for r in reports), default=stream.clip_fraction())
    if clip > 0.001:
        print(f"HackRF overload: {100 * clip:.2f} % of samples clipped (more attenuation, "
              "lower --lna/--vga)")
    print(f"{len(ok)}/{len(reports)} with a decode")
    return 0 if ok else 1


def cmd_carrier(args):
    """A steady carrier near `freq`: mean offset and drift over the time."""
    os.makedirs(args.out, exist_ok=True)
    # The radio keys into the pad: never the RF amp
    stream = dm.HackrfStream(args.freq, args.lna, args.vga, False, args.ppm)
    try:
        t0 = time.time() + 0.5
        time.sleep(args.seconds + 0.8)
        bb = stream.window(t0, t0 + args.seconds)
    finally:
        stream.close()
    fs = dm.STAGE1_RATE
    peak = find_signal(bb, fs, -args.span, args.span)
    tr = dm.freq_trace(bb, fs, peak, bw_hz=50, out_rate=100)
    ts = np.arange(len(tr)) / 100
    slope, icpt = np.polyfit(ts, tr, 1)
    rep = {"freq": args.freq, "offset_hz": float(np.median(tr)), "drift_hz_per_min": float(slope * 60),
           "p2p_hz": float(np.percentile(tr, 99) - np.percentile(tr, 1)), "seconds": args.seconds}
    np.savetxt(os.path.join(args.out, "carrier_trace.csv"), np.column_stack([ts, tr]),
               fmt="%.4f", delimiter=",")
    print(json.dumps(rep))
    return 0


def tx_waveform(args):
    """The IQ (at 2.4 MS/s, +IF_OFFSET) and its period, for tx."""
    rate = dm.HACKRF_RATE
    if args.mode == "steps":
        steps = [float(s) for s in args.steps.split(",")]
        tr = np.concatenate([np.full(int(args.step_s * 1000), s) for s in steps])
        trace, period = dm.upsample_trace(tr, 1000, rate), 0.0
    else:
        table = table_for(args)
        f = family(args.mode)
        if f == "ft8":
            sps = 1920                          # 12 kHz FT8 samples per symbol
            tr12 = dm.gfsk_trace(table.tones, sps, table.spacing_mhz / 1000.0)
            trace = dm.upsample_trace(tr12, dm.AUDIO_RATE, rate)
        else:
            # Fast modes need the trace at a rate that holds their symbols
            tr_rate = 1000 if table.unit_s >= 0.01 else 96000
            trace = dm.upsample_trace(table.freq_trace(tr_rate), tr_rate, rate)
        period = table.period_s
        if period:
            # One whole period: silence, the start offset, the signal
            lead = np.zeros(int(table.start_s * rate))
            tail = np.zeros(max(0, int(period * rate) - len(lead) - len(trace)))
            amp = np.concatenate([np.zeros(len(lead)), np.ones(len(trace)), np.zeros(len(tail))])
            trace = np.concatenate([lead, trace, tail])
            x = dm.fsk_iq(trace + dm.IF_OFFSET, rate) * amp
            return x.astype(np.complex64), period
    return dm.fsk_iq(trace + dm.IF_OFFSET, rate), period


def cmd_tx(args):
    x, period = tx_waveform(args)
    fc = int(args.freq - dm.IF_OFFSET)
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "tx.iq")
        dm.hackrf_iq_file(path, x)
        cmd = ["hackrf_transfer", "-t", path, "-f", str(fc), "-s", str(dm.HACKRF_RATE),
               "-x", str(args.txvga), "-a", "1" if args.amp else "0"]
        if period and args.periods > 1:
            cmd.append("-R")
        if period:
            t0 = dm.utc_next_start(period, 0.0, 2.0)
            dm.log(f"tx at {time.strftime('%H:%M:%S', time.gmtime(t0))} UTC, {args.periods} period(s)")
            while time.time() < t0 - args.latency:
                time.sleep(0.01)
        p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            if period and args.periods > 1:
                time.sleep(period * args.periods + args.latency)
                p.terminate()
            p.wait()
        finally:
            if p.poll() is None:
                p.kill()
    return 0


def cmd_sim(args):
    """The chain end to end with no hardware: the radio's REFC-quantized
    carrier (k Hz per count) as HackRF IQ, then rx's analysis."""
    os.makedirs(args.out, exist_ok=True)
    f = family(args.mode)
    table = table_for(args)
    rate = dm.HACKRF_RATE
    # What the radio sends: tone 0 at `audio` Hz above the dial, every tone
    # rounded to a REFC count, transitions walked count by count
    tr = dm.radio_freq_trace(table, 0, int(args.k * 1000), 1000)
    period = table.period_s or (table.duration_s() + 2.0)
    lead = table.start_s if table.period_s else 1.0
    n = int(period * 1000)
    full = np.zeros(n)
    a = int(lead * 1000)
    full[a:a + len(tr)] = tr[: n - a]
    on = np.zeros(n)
    on[a:a + len(tr)] = 1
    # The radio at dial + audio + its error; the HackRF tunes IF_OFFSET below
    # the dial and has its own error, both in `error`
    off = dm.IF_OFFSET + table.audio_hz + args.error
    trace = dm.upsample_trace(full + off, 1000, rate)
    amp = dm.upsample_trace(on, 1000, rate) > 0.5
    x = dm.fsk_iq(trace, rate) * amp
    # Noise for the SNR in 2.5 kHz, the HackRF's DC spike, 8-bit IQ
    sig = 0.3
    noise = sig / np.sqrt(10 ** (args.snr / 10)) * np.sqrt(rate / 2500 / 2)
    rng = np.random.default_rng(1)
    x = sig * x + noise * (rng.standard_normal(len(x)) + 1j * rng.standard_normal(len(x))) + 0.05
    raw = dm.to_int8_iq(x.astype(np.complex64), scale=100.0).tobytes()
    if args.iq:
        open(os.path.join(args.out, "sim.iq"), "wb").write(raw)
    # rx's path: mix, decimate to 120 kHz, analyse
    dec = dm.Decimator(rate, dm.IF_OFFSET, dm.STAGE1)
    bb = np.concatenate([dec.feed(dm.from_int8_iq(raw[i:i + 2 * rate // 10]))
                         for i in range(0, len(raw), 2 * rate // 10)])
    if f in WSJT:
        rep = analyze_wsjt(bb, dm.STAGE1_RATE, args, args.out, "sim", args.message)
        ok = any(m == args.message for _, _, _, m in rep["decodes"])
    else:
        rep = analyze_slow(bb, dm.STAGE1_RATE, args, args.out, "sim")
        ok = args.message.upper().replace("\n", " ").strip() in rep["text"].replace("  ", " ")
    rep["ok"] = ok
    print(json.dumps(rep, default=str))
    return 0 if ok else 1


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    def mode_args(p, message=True):
        p.add_argument("--mode", required=True,
                       help="ft8, ft4, q65[-15|30|60|120|300][a-e], jt65[a|b|c], wspr, msk144, "
                            "fsk441, rtty, rtty75, rtty100, qrss, dfcw, "
                            "pocsag[512|1200|2400], psk31, g3ruh")
        if message:
            p.add_argument("--message", default="CQ K1ABC FN42")
        p.add_argument("--audio", type=float, help="tone 0's audio frequency, Hz")
        p.add_argument("--ramp", type=float, help="transition ms")
        p.add_argument("--repeat-table", type=int, help="table plays (MSK144 / FSK441)")
        p.add_argument("--dit", type=float, default=3.0, help="QRSS dit, s")
        p.add_argument("--shift", type=float, default=0.0,
                       help="RTTY shift (170) / QRSS shift (5) Hz")
        p.add_argument("--baud", type=float, default=45.45)
        p.add_argument("--out", default="hackrf_out")

    def hw(p):
        # Low by default: the radio at Low through a 50 dB pad is about -13 dBm
        p.add_argument("--lna", type=int, default=0, help=f"LNA dB, <= {MAX_LNA} for rx")
        p.add_argument("--vga", type=int, default=4, help=f"VGA dB, <= {MAX_VGA} for rx")
        p.add_argument("--amp", action="store_true", help="sim/carrier only; rx never")
        p.add_argument("--ppm", type=float, default=0.0, help="the HackRF's error, if known")

    p = sub.add_parser("rx")
    mode_args(p, message=False)
    hw(p)
    p.add_argument("--dial", type=int, required=True, help="USB dial frequency, Hz")
    p.add_argument("--periods", type=int, default=4)
    p.add_argument("--seconds", type=float, default=30.0,
                   help="RTTY / QRSS capture; the fast modes' wait for a burst")
    p.add_argument("--no-arm", dest="arm", action="store_false",
                   help="POCSAG / 9600 / PSK31 / APRS: a fixed window from now, not armed "
                        "on the carrier")
    p.add_argument("--expect", "--message", dest="expect",
                   help="the message sent (for the table: POCSAG address, AX.25 call, ...; "
                        "and the tone residuals)")
    p.add_argument("--auto-center", action="store_true",
                   help="move the strongest line to the expected audio (HackRF ppm)")
    p.add_argument("--tol", type=int, help="jt9 -F")
    p.add_argument("--save-iq", action="store_true")
    p.add_argument("--no-centre", action="store_true",
                   help="fast modes: do not move the burst to where its table puts it")
    p.set_defaults(func=cmd_rx)

    p = sub.add_parser("carrier")
    hw(p)
    p.add_argument("--freq", type=int, required=True)
    p.add_argument("--seconds", type=float, default=10.0)
    p.add_argument("--span", type=float, default=5000.0)
    p.add_argument("--out", default="hackrf_out")
    p.set_defaults(func=cmd_carrier)

    p = sub.add_parser("tx")
    p.add_argument("--mode", required=True, help="a mode as for rx, or steps")
    p.add_argument("--message", default="CQ K1ABC FN42")
    p.add_argument("--freq", type=int, required=True, help="tone 0's RF frequency, Hz")
    p.add_argument("--periods", type=int, default=1)
    p.add_argument("--txvga", type=int, default=0, help="0-47 dB; keep low")
    p.add_argument("--amp", action="store_true")
    p.add_argument("--latency", type=float, default=0.3, help="hackrf_transfer start-up, s")
    p.add_argument("--steps", default="0,500,-500,1000,-1000,0", help="steps mode: Hz list")
    p.add_argument("--step-s", type=float, default=2.0)
    p.add_argument("--audio", type=float, default=0.0)
    p.add_argument("--ramp", type=float)
    p.add_argument("--repeat-table", type=int)
    p.add_argument("--dit", type=float, default=3.0)
    p.add_argument("--shift", type=float, default=5.0)
    p.set_defaults(func=cmd_tx)

    p = sub.add_parser("sim")
    mode_args(p)
    p.add_argument("--k", type=float, default=5.0, help="REFC Hz per count to emulate")
    p.add_argument("--snr", type=float, default=0.0, help="dB in 2.5 kHz")
    p.add_argument("--error", type=float, default=0.0, help="radio + HackRF error, Hz")
    p.add_argument("--auto-center", action="store_true")
    p.add_argument("--tol", type=int)
    p.add_argument("--iq", action="store_true", help="keep the IQ file")
    p.set_defaults(func=cmd_sim)

    args = ap.parse_args(argv)
    if getattr(args, "mode", None) and args.mode != "steps" and not getattr(args, "shift", 1):
        args.shift = 170.0 if family(args.mode) == "rtty" else 5.0
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
