# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""The bench in simulation: the calibration's dry run recovers the made-up
levers, the calibration store keeps each unit's values apart, and every
fast mode goes the whole way the radio sends it -- the host's DSP plan
(REFC holding the mean, levels in DAC counts), the DSP's raised-cosine
player, the DV path's AC coupling, the HackRF's baseband, and the HackRF
tool's own analysis -- to a decode.

Run with:
  uv run --with numpy python3 -m unittest tests/platform/digimodes_bench_test.py
"""
import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import types
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "scripts"))
import id5100_fsk_cal as cal  # noqa: E402
import id5100_hackrf as hrf  # noqa: E402
from digimodes import cli  # noqa: E402
from digimodes import core as dm  # noqa: E402
from digimodes import decoders  # noqa: E402
from digimodes.calstore import CalStore  # noqa: E402
from digimodes.radios.id5100 import Id5100  # noqa: E402
from digimodes import sim  # noqa: E402
from digimodes.sim import SimClock, SimConsole, SimUnit  # noqa: E402


def have(tool):
    return shutil.which(tool) is not None or os.access(f"/usr/local/bin/{tool}", os.X_OK)


class DryRun(unittest.TestCase):

    def run_cal(self, freq, path, *extra, unit=None):
        out = io.StringIO()
        saved = sim.SimUnit
        if unit is not None:
            sim.SimUnit = lambda: unit
        try:
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
                rc = cal.main(["--dry-run", "--freq", str(freq), "--cal", path, *extra])
        finally:
            sim.SimUnit = saved
        return rc, out.getvalue()

    def test_dry_run_recovers_the_levers(self):
        u = SimUnit()
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "unit.json")
            for freq, band in ((144175000, "a"), (432175000, "b")):
                rc, out = self.run_cal(freq, path)
                self.assertEqual(rc, 0, out)
                self.assertIn("E2 GO", out)
                b = CalStore(f"id5100-{u.unit.lower()}", path).band(band)
                # REFC through a carrier warming 140 Hz while keyed: the
                # first bench run's bias is gone
                self.assertAlmostEqual(b["k_mhz"] / 1000, u.k_hz[band], delta=0.02 * abs(u.k_hz[band]))
                self.assertAlmostEqual(b["dsp_mhz"] / 1000, u.dsp_hz, delta=0.05 * abs(u.dsp_hz) + 0.0011)
                self.assertAlmostEqual(b["da_mhz"] / 1000, u.da_hz, delta=0.05 * u.da_hz)
                # REFC's response: what decides its use for the modes
                self.assertAlmostEqual(b["refc_tau_ms"] / 1000, u.refc_tau_s[band],
                                       delta=0.1 * u.refc_tau_s[band])
                self.assertAlmostEqual(b["refc_fast"], u.refc_fast[band], delta=0.03)
                self.assertLess(abs(b["dsp_tau_ms"] - 1000 * u.dsp_tau_s), 0.25 * 1000 * u.dsp_tau_s)
            # Both bands in the one unit's file
            with open(path) as f:
                data = json.load(f)
            self.assertEqual(set(data["bands"]), {"a", "b"})
            self.assertEqual(data["unit"], f"id5100-{u.unit.lower()}")

    def test_either_sign_any_coupling(self):
        """Negative REFC and DSP gains, a slow DV coupling, no warm-up; then a
        positive DSP gain with a 4 ms coupling (the gain from the square)."""
        cases = [sim.SimUnit(k_hz={"a": -4.87, "b": 13.0}, dsp_hz=-0.09, dsp_tau_s=0.9,
                             warmup_hz=0.0),
                 sim.SimUnit(dsp_hz=0.6, dsp_tau_s=0.004, warmup_hz=250.0, warmup_tau_s=0.8)]
        for u in cases:
            with tempfile.TemporaryDirectory() as d:
                path = os.path.join(d, "u.json")
                rc, out = self.run_cal(144175000, path, unit=u)
                self.assertEqual(rc, 0, out)
                b = CalStore(f"id5100-{u.unit.lower()}", path).band("a")
                # (5 %: the second case's 250 Hz warm-up is no quadratic)
                self.assertAlmostEqual(b["k_mhz"] / 1000, u.k_hz["a"], delta=0.05 * abs(u.k_hz["a"]))
                self.assertAlmostEqual(b["dsp_mhz"] / 1000, u.dsp_hz, delta=0.06 * abs(u.dsp_hz))

    def test_save_and_reanalyse(self):
        with tempfile.TemporaryDirectory() as d:
            path, keep = os.path.join(d, "u.json"), os.path.join(d, "run")
            rc, first = self.run_cal(144175000, path, "--save-iq", keep)
            self.assertEqual(rc, 0, first)
            self.assertTrue(os.path.exists(os.path.join(keep, "iq.npy")))
            out = io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
                rc = cal.main(["--reanalyse", keep])
            self.assertEqual(rc, 0, out.getvalue())
            # The same verdicts from the kept capture
            pick = [line for line in first.splitlines() if line.startswith(("refc:", "dsp:"))]
            again = [line for line in out.getvalue().splitlines()
                     if line.startswith(("refc:", "dsp:"))]
            self.assertEqual(pick, again)

    def test_keyups_stay_short(self):
        clock = SimClock()
        con = SimConsole(clock)
        radio = Id5100("sim", ser=con)
        stream = types.SimpleNamespace(samples=lambda: (np.zeros(0), clock.now()),
                                       clip_fraction=lambda: 0.0, close=lambda: None)
        bench = cal.Bench(radio, stream, clock, 144175000, 2.0)
        radio.check("fsk max 2")
        cal.run_refc(bench, 117, [10, 20, 30, 40], 0.16)
        cal.run_da(bench, 200, 0.4)
        cal.run_dsp(bench, 4000)
        spans, on = [], None
        for t, what, _ in con.events:
            if what == "key":
                on = t
            elif what == "unkey":
                spans.append(t - on)
        self.assertEqual(len(spans), 7)
        self.assertLessEqual(max(spans), 2.0)
        # The ceiling stays at 2 s while calibrating
        self.assertIn("fsk max 2", con.commands)

    def test_store_refuses_another_unit(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "u.json")
            s = CalStore("id5100-11111111", path)
            s.update("a", k_mhz=-5000)
            s.save()
            with self.assertRaises(ValueError):
                CalStore("id5100-22222222", path)
            self.assertEqual(CalStore("id5100-11111111", path).band("a")["k_mhz"], -5000)


class BenchFixes(unittest.TestCase):
    """What the second and third bench runs (2026-12-18) found."""

    def test_rx_captures_consecutive_periods(self):
        """A 9 s analysis per period: every 15 s period is still captured
        (it took every other one, and --every 2 transmissions fell between)."""
        import time as real_time
        now = [1000.2]
        saved = (hrf.time, hrf.dm.utc_next_start, hrf.dm.HackrfStream, hrf.analyze_wsjt)
        hrf.time = types.SimpleNamespace(
            time=lambda: now[0], sleep=lambda s: now.__setitem__(0, now[0] + s),
            gmtime=real_time.gmtime, strftime=real_time.strftime)
        hrf.dm.utc_next_start = lambda p, s, lead: (int((now[0] + lead) // p) + 1) * p + s

        class Stream:
            def __init__(self, *a):
                pass

            def window(self, a, b):
                return np.zeros(10, dtype=np.complex64)

            def clip_fraction(self):
                return 0.0

            def close(self):
                pass
        tags = []

        def slow(bb, fs, args, out, tag, *a):
            tags.append(int(tag[-2:]) + 60 * int(tag[-4:-2]))
            now[0] += 9.0
            return {"tag": tag}
        hrf.dm.HackrfStream, hrf.analyze_wsjt = Stream, slow
        try:
            with tempfile.TemporaryDirectory() as d, \
                    contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()):
                hrf.cmd_rx(types.SimpleNamespace(
                    mode="ft8", dial=144173481, periods=4, lna=0, vga=4, ppm=0.0, out=d,
                    expect="CQ K1ABC FN42", save_iq=False, ramp=None, audio=None,
                    repeat_table=None))
        finally:
            hrf.time, hrf.dm.utc_next_start, hrf.dm.HackrfStream, hrf.analyze_wsjt = saved
        self.assertEqual(np.diff(tags).tolist(), [15, 15, 15])

    def test_console_takes_a_bare_cr(self):
        """next-v2's main ends fsk dsp's reply with a bare CR: every tx
        waited for a line that never came."""
        class Port:
            def __init__(self):
                self.out = b""

            def write(self, data):
                if data.startswith(b"fsk dsp"):
                    self.out += b"fsk dsp idle f 2 rate 0 loaded 0 crc FFFF cap 16384\r"
                elif data.startswith(b"fsk id"):
                    self.out += b"fsk id 82F06804 cal factory\r\r\n"

            def read(self, n):
                d, self.out = self.out[:n], self.out[n:]
                return d

            @property
            def in_waiting(self):
                return len(self.out)
        radio = Id5100("x", ser=Port())
        self.assertEqual(radio.dsp_feature(), 2)
        self.assertEqual(radio.unit_id(), "id5100-82f06804")

    def test_rx_arms_on_the_carrier(self):
        """A burst 4 s after rx starts (an upload's worth): the window is the
        burst, not a fixed one from the start."""
        import time as real_time
        now = [5000.0]
        saved = hrf.time
        hrf.time = types.SimpleNamespace(
            time=lambda: now[0], sleep=lambda s: now.__setitem__(0, now[0] + s),
            gmtime=real_time.gmtime, strftime=real_time.strftime)
        fs = dm.STAGE1_RATE
        on, off = 5004.0, 5004.9
        rng = np.random.default_rng(1)

        class Stream:
            def window(self, a, b):
                t = np.arange(a, b, 1 / fs)
                x = 0.01 * (rng.standard_normal(len(t)) + 1j * rng.standard_normal(len(t)))
                return (x + ((t >= on) & (t < off)) * 0.5).astype(np.complex64)
        try:
            with contextlib.redirect_stderr(io.StringIO()):
                t0, t1 = hrf.wait_burst(Stream(), 30.0)
        finally:
            hrf.time = saved
        self.assertAlmostEqual(t0, on - 0.3, delta=0.03)
        self.assertAlmostEqual(t1, off + 0.3, delta=0.03)

    def test_psk31_loads_with_the_ramp_inside_a_symbol(self):
        """The main refuses ramp > period (fsk ERR inval, bench step 3)."""
        clock = SimClock()
        con = SimConsole(clock)
        radio = Id5100("sim", ser=con)
        radio.dsp_upload(dm.make_table("psk31", "TEST", preamble=12, postamble=6))
        w = next(c for c in con.commands if c.startswith("fsk dload")).split()
        self.assertLessEqual(int(w[4]), int(w[3]))

    def test_a_slow_refc_does_not_block_the_dsp_modes(self):
        """Band B's REFC with a 10 s pole: graded INFO, E2 GO on the DSP."""
        u = sim.SimUnit(k_hz={"a": 14.4, "b": 188.0}, refc_fast={"a": 0.07, "b": 0.23},
                        refc_tau_s={"a": 0.334, "b": 10.0}, dsp_tau_s=0.6)
        with tempfile.TemporaryDirectory() as d:
            rc, out = DryRun().run_cal(432175000, os.path.join(d, "u.json"), unit=u)
        self.assertEqual(rc, 0, out)
        self.assertIn("E2 GO", out)
        self.assertIn("modes: INFO", out)


class StreamCal(unittest.TestCase):
    """disc-cal on the DSP's stream: its jumps give the gain whether the
    stream is DC-coupled or AC-coupled (the PCM3008's ~3 Hz high-pass), and
    the decay gives the corner that rx then undoes."""

    def test_edges_dc_and_ac(self):
        from digimodes import cli
        rate, steps = 500, [0, 1000, -1000, 2000, -2000, 0]
        f = np.concatenate([np.zeros(600)] + [np.full(1500, v) for v in steps]
                           + [np.zeros(300)])
        noise = np.random.default_rng(1).normal(0, 3, len(f)) + 120
        e = cli.disc_edges(0.37 * f + noise, rate, steps)
        self.assertAlmostEqual(e["units_per_hz"], 0.37, delta=0.01)
        self.assertIsNone(e["hp_tau_s"])
        x = decoders.highpass(0.37 * f, rate, 3.0) + noise
        e = cli.disc_edges(x, rate, steps)
        self.assertAlmostEqual(e["units_per_hz"], 0.37, delta=0.03)
        self.assertAlmostEqual(e["hp_tau_s"], 1 / (2 * np.pi * 3.0), delta=0.01)
        y = cli.undo_highpass(x - np.median(x), rate, e["hp_tau_s"]) / e["units_per_hz"]
        # A 3 s plateau of +2000 Hz held within 15 % from start to end
        seg = y[600 + 3 * 1500 + 100:600 + 4 * 1500 - 100]
        self.assertGreater(seg.min(), 1600)
        self.assertLess(seg.max(), 2300)


def radio_baseband(table, dial, k_mhz, h_mhz, tau_s, rate=dm.STAGE1_RATE, snr_db=30.0,
                   lead_s=0.2, err_hz=137.0, pre_tau_s=0.0):
    """What the HackRF hears (dial at 0 Hz) when the ID-5100 plays `table` on
    its DSP lever: the host's plan, the DSP's waveform in DAC counts, the
    DV path's high-pass, REFC's offset, noise."""
    target = dial + table.audio_hz
    # As cli.py's tx: the mean on the grid point, REFC at its centre
    carrier, offset = cli.mean_on_grid(table, target)
    refc, levels = Id5100.dsp_plan(table, offset, k_mhz, h_mhz)
    dac = [round(v / h_mhz) for v in levels]
    t = dm.Table(**{**table.__dict__, "levels_mhz": [d * h_mhz for d in dac],
                    "ramp_shape": "cosine"})
    tr = t.freq_trace(rate) + t.levels_mhz[0] / 1000.0
    if pre_tau_s:
        # The DSP's pre-compensation (FSK_TAU_MS): y = x + (1 / tau) * integral of x
        tr = tr + np.cumsum(tr) / rate / pre_tau_s
    tr = decoders.highpass(tr, rate, 1 / (2 * np.pi * tau_s)) if tau_s else tr
    n0 = int(lead_s * rate)
    # + the radio's and the HackRF's frequency errors (the tool centres them out)
    f = (np.concatenate([np.zeros(n0), tr, np.zeros(n0)]) + (carrier - dial)
         + refc * k_mhz / 1000 + err_hz)
    amp = np.concatenate([np.zeros(n0), np.ones(len(tr)), np.zeros(n0)])
    x = amp * np.exp(2j * np.pi * np.cumsum(f) / rate)
    rng = np.random.default_rng(3)
    sig = 10 ** (-snr_db / 20) * np.sqrt(rate / 2 / 3000) / np.sqrt(2)
    return (x + sig * (rng.standard_normal(len(x)) + 1j * rng.standard_normal(len(x)))
            ).astype(np.complex64), refc, dac


class FastChain(unittest.TestCase):
    """table -> DSP plan -> radio model -> id5100_hackrf.py's analyze_fast."""

    K, H, TAU = -4870, 61, 0.9      # the dry run's unit: REFC, DSP, DV coupling
    DIAL = 144174000

    def chain(self, mode, message, **kw):
        table = dm.make_table(mode, message, **{k: v for k, v in kw.items()
                                                 if k != "repeat_table"})
        if kw.get("repeat_table"):
            table.repeat = kw["repeat_table"]
        bb, refc, dac = radio_baseband(table, self.DIAL, self.K, self.H, self.TAU)
        self.assertLessEqual(max(abs(d) for d in dac), 32767)
        args = types.SimpleNamespace(mode=mode, dial=self.DIAL, audio=None, no_centre=False)
        with tempfile.TemporaryDirectory() as d:
            return hrf.analyze_fast(bb, dm.STAGE1_RATE, args, d, "t", table)

    @unittest.skipUnless(have("multimon-ng"), "multimon-ng")
    def test_pocsag1200(self):
        # +-1.8 kHz: what the dry run's DAC gain reaches (32767 x 61 mHz = 2 kHz)
        rep = self.chain("pocsag1200", "1234567:A:HELLO OPENRTX", deviation_hz=1800)
        self.assertTrue(any("HELLO OPENRTX" in str(p) for p in rep["decodes"]), rep)

    def test_g3ruh_9600(self):
        rep = self.chain("g3ruh", "K1ABC>APRS:ID-5100 DSP TX", deviation_hz=1800)
        self.assertTrue(any("ID-5100 DSP TX" in p for p in rep["decodes"]), rep)

    def test_aprs_afsk1200(self):
        """APRS on 1200 bd AFSK, the deviation sampled at 12 kS/s on 128
        levels (8-bit symbols), at the DAC's reach (1.4 kHz at -48 mHz/count),
        through the DSP's interpolation and the DV path's coupling."""
        rep = self.chain("aprs", "!4237.14N/07120.83W>ID-5100 OpenRTX", source="K1ABC",
                         deviation_hz=1400)
        self.assertIn("K1ABC>APRS,WIDE1-1:!4237.14N/07120.83W>ID-5100 OpenRTX",
                      rep["decodes"], rep)

    def test_psk31(self):
        rep = self.chain("psk31", "CQ CQ DE K1ABC K1ABC K")
        self.assertIn("K1ABC", rep["text"])

    @unittest.skipUnless(have("jt9"), "jt9")
    def test_msk144_ping(self):
        # A 1.44 s burst (20 frames): a meteor ping's worth, under the 2 s key
        rep = self.chain("msk144", "CQ K1ABC FN42", repeat_table=20)
        self.assertIn("CQ K1ABC FN42", rep["decodes"])

    @unittest.skipUnless(have("jt9"), "jt9")
    def test_ft8_on_the_dsp_at_2m(self):
        """The bench's 2 m numbers: REFC too slow for FT8 (t90 0.75 s), so its
        tones go on the DSP (-47 mHz/count) through the DV path's 0.32 s
        coupling, pre-compensated by the DSP with the measured tau."""
        table = dm.make_table("ft8", "CQ K1ABC FN42")
        cal = {"k_mhz": 14368, "refc_t90_ms": 745.5, "dsp_mhz": -47, "dsp_tau_ms": 319}
        self.assertEqual(cli.choose_lever(table, cal, "auto"), "fast")
        bb, refc, dac = radio_baseband(table, 144173481, 14368, -47, 0.319,
                                       pre_tau_s=0.319, rate=48000)
        self.assertEqual(refc, 0)
        rep_ = self.analyse_wsjt(bb, 48000, table)
        self.assertIn("CQ K1ABC FN42", rep_)
        # Without the pre-compensation the 160 ms tones droop into each other
        bb, _, _ = radio_baseband(table, 144173481, 14368, -47, 0.319, rate=48000)
        self.assertNotIn("CQ K1ABC FN42", self.analyse_wsjt(bb, 48000, table))

    @unittest.skipUnless(have("wsprd"), "wsprd")
    def test_wspr_on_the_dsp_tau_10pct_off(self):
        """WSPR's 683 ms symbols through the 0.32 s coupling with the DSP's
        pre-compensation 10 % off the true tau: still decoded."""
        table = dm.make_table("wspr", "K1ABC FN42 37")
        # No frequency error here: WSPR's window is 200 Hz (the HackRF tool
        # centres the burst on the bench)
        bb, refc, _ = radio_baseband(table, 144488498, 14368, -47, 0.319, pre_tau_s=0.29,
                                     rate=12000, lead_s=1.0, err_hz=0.0)
        self.assertEqual(refc, 0)
        audio = dm.usb_audio(bb, 12000)
        audio = np.concatenate([audio, np.zeros(max(0, 120 * dm.AUDIO_RATE - len(audio)))])
        dec = decoders.wspr_decode(audio, dial_mhz=144.488498)
        self.assertTrue(any("K1ABC" in str(d) for d in dec), dec)

    def analyse_wsjt(self, bb, rate, table):
        """FT8 from the HackRF's baseband (the dial at 0 Hz) through jt9."""
        audio = dm.usb_audio(bb, rate)
        with tempfile.TemporaryDirectory() as d:
            wav = os.path.join(d, "ft8.wav")
            # One whole 15 s period, the signal 0.5 s in
            a = np.zeros(int(15 * dm.AUDIO_RATE))
            n0 = int(0.3 * dm.AUDIO_RATE)
            a[n0:n0 + len(audio)] = audio[:len(a) - n0]
            dm.write_wav(wav, a)
            return [r[3] for r in dm.jt9_decode(wav, "ft8")]

    @unittest.skipUnless(have("jt9"), "jt9")
    def test_q65_on_the_dsp_65_levels(self):
        """Q65-30A's 65 tones: 8-bit symbols and 65 levels (the DSP's FSK
        feature 2), through the 0.32 s coupling, pre-compensated."""
        table = dm.make_table("q65-30a", "CQ K1ABC FN42")
        self.assertGreater(max(table.tones), 15)
        clock = SimClock()
        con = SimConsole(clock)
        radio = Id5100("sim", ser=con)
        radio.check("fsk par a h -47", "fsk par")
        radio.dsp_upload(table, 319)
        radio.dsp_go(144175000, 0, [100 * i for i in range(65)], 100)
        dload = next(c for c in con.commands if c.startswith("fsk dload"))
        self.assertTrue(dload.endswith(" 8"), dload)
        self.assertEqual(sum(1 for c in con.commands if c.startswith("fsk dlev @")), 4)
        self.assertEqual(con.dsp["levels"], [100 * i for i in range(65)])
        bb, refc, _ = radio_baseband(table, 144173481, 14368, -47, 0.319, pre_tau_s=0.319,
                                     rate=12000, err_hz=0.0)
        self.assertEqual(refc, 0)
        audio = dm.usb_audio(bb, 12000)
        a = np.zeros(int(30 * dm.AUDIO_RATE))
        n0 = int(0.3 * dm.AUDIO_RATE)
        a[n0:n0 + len(audio)] = audio[:len(a) - n0]
        with tempfile.TemporaryDirectory() as d:
            wav = os.path.join(d, "q65.wav")
            dm.write_wav(wav, a)
            dec = [r[3] for r in dm.jt9_decode(wav, "q65", submode="A", period=30)]
        self.assertIn("CQ K1ABC FN42", dec)

    @unittest.skipUnless(have("jt9"), "jt9")
    def test_rx_centres_sync_heavy_modes_on_tone_0(self):
        """id5100_hackrf.py rx --auto-center: JT65B and Q65-30A land with tone
        0 on --audio and decode there (it put them half a span high, and
        jt9's 200-4000 Hz JT65 search reported an alias)."""
        for mode, audio, period in (("jt65b", 1270.0, 60), ("q65-30a", 1500.0, 30)):
            table = dm.make_table(mode, "CQ K1ABC FN42")
            bb, _, _ = radio_baseband(table, 144173481, 14368, -47, 0.319, pre_tau_s=0.319,
                                      rate=12000, err_hz=-57.0, lead_s=table.start_s)
            n = int(period * 12000)
            bb = np.concatenate([bb, np.zeros(max(0, n - len(bb)), dtype=bb.dtype)])[:n]
            args = types.SimpleNamespace(mode=mode, auto_center=True, tol=None, audio=audio,
                                         ramp=None, message="CQ K1ABC FN42",
                                         repeat_table=None)
            with tempfile.TemporaryDirectory() as d, \
                    contextlib.redirect_stderr(io.StringIO()):
                rep = hrf.analyze_wsjt(bb, 12000, args, d, "t", "CQ K1ABC FN42")
            msgs = [r[3] for r in rep["decodes"]]
            self.assertEqual(msgs[:1], ["CQ K1ABC FN42"], (mode, rep["decodes"]))
            self.assertLess(abs(rep["decodes"][0][2] - audio), 15, (mode, rep["decodes"]))

    def test_a_feature1_dsp_refuses_65_levels(self):
        clock = SimClock()
        u = SimUnit(dsp_feature=1)
        radio = Id5100("sim", ser=SimConsole(clock, u))
        with self.assertRaises(ValueError):
            radio.dsp_upload(dm.make_table("q65-30a", "CQ K1ABC FN42"))

    @unittest.skipUnless(have("jt9"), "jt9")
    def test_ft4_on_the_dsp(self):
        rep = self.chain("ft4", "CQ K1ABC FN42")
        self.assertIn("CQ K1ABC FN42", rep["decodes"])


if __name__ == "__main__":
    unittest.main()
