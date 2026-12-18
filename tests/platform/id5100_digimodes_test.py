# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host tests of the ID-5100 FSK tooling (scripts/id5100_digimodes.py,
id5100_hackrf.py, id5100_fsk_cal.py): encoders, the firmware's REFC mapping
mirrored, the console protocol against a stand-in radio, the decoders, and
the HackRF decode chain on synthesized IQ (with WSJT-X's tools when they
are installed).

Run with:
  uv run --with numpy --with pyserial python3 -m unittest \\
      tests/platform/id5100_digimodes_test.py
"""
import os
import re
import sys
import tempfile
import types
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "scripts"))
import id5100_digi as digi  # noqa: E402
import id5100_digimodes as dm  # noqa: E402
import id5100_fsk_cal as cal  # noqa: E402
import id5100_hackrf as hrf  # noqa: E402


def have(tool):
    try:
        dm.wsjtx_tool(tool)
        return True
    except FileNotFoundError:
        return False


# The FT8 tones of "CQ K1ABC FN42" (WSJT-X ft8code)
FT8_CQ = [int(c) for c in "3140652" "00000000100547670460602153343" "3140652"
          "73601104751700733474545513354" "3140652"]


class FakeRadio:
    """The firmware's fsk console grammar, as far as upload and go."""

    def __init__(self):
        self.out = b""
        self.tab = []
        self.n = 0
        self.lines = []

    def write(self, data):
        for line in data.decode().split("\r"):
            if line:
                self.lines.append(line)
                self.out += (self.reply(line) + "\r\n").encode()

    def read(self, n):
        d, self.out = self.out[:n], self.out[n:]
        return d

    def reply(self, line):
        w = line.split()
        if w[:2] == ["fsk", "load"]:
            self.n, self.tab = int(w[5]), []
            return "fsk load ok"
        if w[:2] == ["fsk", "sym"]:
            h = w[2]
            if len(h) > 148:
                return "fsk ERR inval"
            self.tab += [int(h[i:i + 2], 16) for i in range(0, len(h), 2)]
            return f"fsk sym ok {len(self.tab) // 2}/{self.n}"
        if w[:2] == ["fsk", "sum"]:
            return f"fsk sum ok {len(self.tab) // 2}/{self.n} {dm.crc16_ccitt_false(bytes(self.tab)):04X}"
        if w[:2] == ["fsk", "par"]:
            return f"fsk par {w[2]} k 5000 c 120 (stock) d 0 t 0 g -1"
        if w[:2] == ["fsk", "go"]:
            return "fsk go ok 12640\r\nFSK END done sym 79/79 ms 13000 late 0"
        return "fsk max ok" if w[:2] == ["fsk", "max"] else "?"


def fake_serial(radio):
    mod = types.ModuleType("serial")
    mod.serial_for_url = lambda *a, **k: radio
    return mod


class Firmware(unittest.TestCase):
    """The host mirrors of the firmware's arithmetic."""

    def test_crc(self):
        self.assertEqual(dm.crc16_ccitt_false(b"123456789"), 0x29B1)

    def test_refc_mapping_matches_id5100_fsk_cpp(self):
        # The same cases as tests/unit/id5100_fsk.cpp
        self.assertEqual(dm.refc_for(0, 5000), 0)
        self.assertEqual(dm.refc_for(6250, 5000), 1)
        self.assertEqual(dm.refc_for(12500, 5000), 3)
        self.assertEqual(dm.refc_for(-12500, 5000), -3)
        self.assertEqual(dm.refc_for(43750, 5000), 9)
        self.assertEqual(dm.refc_for(48000, -4800), -10)

    def test_range_check(self):
        t = dm.Table("ft8", FT8_CQ, [1] * 79, 160000, 6250)
        self.assertTrue(dm.refc_range_ok(t, 640, 5000, 117))
        self.assertFalse(dm.refc_range_ok(t, 650, 5000, 117))
        self.assertTrue(dm.refc_range_ok(t, -585, 5000, 117))
        self.assertFalse(dm.refc_range_ok(t, -590, 5000, 117))

    def test_best_offset(self):
        t = dm.Table("ft8", FT8_CQ, [1] * 79, 160000, 6250)
        self.assertEqual(dm.best_offset(t, 144175500, 5000, 120), (144175000, 500))
        self.assertEqual(dm.best_offset(t, 144174700, 5000, 120), (144175000, -300))
        with self.assertRaises(ValueError):                    # -900 Hz: 180 counts
            dm.best_offset(t, 144174100, 5000, 120)
        with self.assertRaises(ValueError):
            dm.best_offset(t, 144177500, 1000, 120)      # 2.5 kHz at 1 Hz/count

    def test_radio_trace_quantizes_to_counts(self):
        t = dm.Table("ft8", FT8_CQ, [1] * 79, 160000, 6250, ramp_ms=0)
        tr = dm.radio_freq_trace(t, 0, 5000, 1000)
        self.assertEqual(len(tr), 12640)
        self.assertTrue(np.allclose(tr / 5.0, np.round(tr / 5.0)))
        self.assertEqual(tr[0], 20.0)              # tone 3: 18.75 Hz, 4 counts


class Encoders(unittest.TestCase):

    def test_ft8_table(self):
        t = dm.Table("ft8", FT8_CQ, [1] * 79, 160000, 6250)
        self.assertAlmostEqual(t.duration_s(), 12.64)
        self.assertEqual(len(t.symbol_bytes()), 158)

    @unittest.skipUnless(have("ft8code"), "WSJT-X ft8code not installed")
    def test_ft8code(self):
        self.assertEqual(dm.ft8_tones("CQ K1ABC FN42"), FT8_CQ)

    @unittest.skipUnless(have("q65code") and have("jt65code"), "WSJT-X tools not installed")
    def test_q65_jt65(self):
        q = dm.q65_tones("CQ K1ABC FN42")
        self.assertEqual(len(q), 85)
        self.assertEqual(q[:5], [0, 1, 1, 1, 1])
        j = dm.jt65_tones("CQ K1ABC FN42")
        self.assertEqual(len(j), 126)
        self.assertTrue(all(x == 0 for x, s in zip(j, dm.JT65_SYNC) if s))
        self.assertTrue(all(x >= 2 for x, s in zip(j, dm.JT65_SYNC) if not s))

    def test_rtty_roundtrip(self):
        text = "CQ CQ DE K1ABC 599 73 TU"
        t = dm.rtty_table(text)
        self.assertEqual(t.unit_us, 11001)
        self.assertTrue(all(u <= 255 for u in t.units))
        tr = t.freq_trace(1000)
        self.assertEqual(dm.rtty_decode(tr, 1000).strip(), text)

    def test_qrss_roundtrip(self):
        for dual in (False, True):
            t = dm.qrss_table("K1ABC FN42", dit_s=0.2, shift_hz=5, dual=dual)
            tr = t.freq_trace(100)
            self.assertEqual(dm.morse_decode(tr, 100, 0.2, dual=dual), "K1ABC FN42")

    def test_gfsk_trace(self):
        tr = dm.gfsk_trace([0, 7, 7, 0], 1920, 6.25)
        self.assertAlmostEqual(tr[1920 + 960], 7 * 6.25, places=1)
        self.assertAlmostEqual(tr[960], 0.0, places=1)


class Protocol(unittest.TestCase):

    def setUp(self):
        self.fake = FakeRadio()
        sys.modules["serial"] = fake_serial(self.fake)

    def tearDown(self):
        del sys.modules["serial"]

    def test_upload_in_lines_that_fit_the_console(self):
        radio = dm.Radio("fake")
        t = dm.Table("ft8", FT8_CQ, [1] * 79, 160000, 6250, ramp_ms=20)
        radio.upload(t)
        self.assertEqual(self.fake.lines[0], "fsk load ft8 160000 6250 79 20")
        syms = [l for l in self.fake.lines if l.startswith("fsk sym")]
        self.assertEqual(len(syms), 3)
        self.assertTrue(all(len(l) < 160 for l in self.fake.lines))   # console line[160]
        self.assertEqual(self.fake.lines[-1], "fsk sum")

    def test_upload_checks_the_crc(self):
        radio = dm.Radio("fake")
        t = dm.Table("ft8", FT8_CQ, [1] * 79, 160000, 6250)
        orig = self.fake.reply

        def corrupt(line):
            r = orig(line)
            return re.sub(r"[0-9A-F]{4}$", "0000", r) if line == "fsk sum" else r
        self.fake.reply = corrupt
        with self.assertRaises(RuntimeError):
            radio.upload(t)

    def test_go_and_end(self):
        radio = dm.Radio("fake")
        self.assertEqual(radio.go(144175000, 500, 400), 12640)
        self.assertTrue(radio.wait_end(1).startswith("FSK END done"))


class Calibration(unittest.TestCase):

    def test_fit_refc(self):
        pts = [(v, 4.87 * (v - 120) + 0.01 * (v - 120) ** 2 / 40) for v in range(80, 161, 10)]
        r = cal.fit_refc(pts)
        self.assertAlmostEqual(r["hz_per_count"], 4.87, places=1)
        self.assertEqual(r["k_mhz"], round(r["hz_per_count"] * 1000))
        self.assertTrue(r["monotonic"])
        r = cal.fit_refc([(1, 0.0), (2, 5.0), (3, 4.0), (4, 15.0)])
        self.assertFalse(r["monotonic"])

    def test_fit_da(self):
        rate = 2000
        t = np.arange(4 * rate) / rate
        step = 1.0
        y = np.where(t >= step, 40.0 * np.exp(-(t - step) / 0.4), 0.0)
        r = cal.fit_da(y, rate, step, 200)
        self.assertAlmostEqual(r["jump_hz"], 40 * np.exp(-0.015 / 0.4), delta=1.0)
        self.assertAlmostEqual(r["tau_ms"], 400, delta=20)
        self.assertEqual(r["da_mhz"], round(r["jump_hz"] / 200 * 1000))


class Chain(unittest.TestCase):
    """The HackRF decode chain on synthesized IQ (id5100_hackrf.py sim)."""

    def sim(self, *args):
        with tempfile.TemporaryDirectory() as d:
            return hrf.main(["sim", "--out", d, *args])

    @unittest.skipUnless(have("jt9") and have("ft8code"), "WSJT-X not installed")
    def test_ft8_decodes_through_refc_steps(self):
        self.assertEqual(self.sim("--mode", "ft8", "--k", "5", "--snr", "0"), 0)

    @unittest.skipUnless(have("jt9") and have("ft8code"), "WSJT-X not installed")
    def test_ft8_coarse_steps_and_an_error(self):
        # REFC alone at 70 cm (12-18 Hz/count) merges FT8's 6.25 Hz tones in
        # pairs: only a strong signal decodes (15 Hz/count fails at 12 dB)
        self.assertEqual(self.sim("--mode", "ft8", "--k", "12", "--snr", "15",
                                  "--error", "-1700", "--auto-center"), 0)

    def test_rtty(self):
        self.assertEqual(self.sim("--mode", "rtty", "--message", "RYRY DE K1ABC 599",
                                  "--snr", "10", "--error", "250"), 0)

    def test_qrss(self):
        self.assertEqual(self.sim("--mode", "qrss", "--message", "K1ABC", "--dit", "0.5",
                                  "--snr", "10"), 0)


class Discriminator(unittest.TestCase):
    """Receive through the radio's discriminator stream (fsk rx, 250 S/s):
    what resolution the bench's disc-cal must show for each mode."""

    def stream_hz(self, table, hz_per_unit, noise_units, offset=300.0):
        rng = np.random.default_rng(3)
        tr = table.freq_trace(digi.STREAM_RATE)
        if table.period_s:
            full = np.zeros(int(table.period_s * digi.STREAM_RATE))
            a = int(table.start_s * digi.STREAM_RATE)
            full[a:a + len(tr)] = tr
            tr = full
        units = np.round(8192 + (tr + offset) / hz_per_unit
                         + rng.normal(0, noise_units, len(tr)))
        return digi.disc_to_hz(units, {"zero": 8192, "units_per_hz": 1 / hz_per_unit})

    def test_rtty_at_20_hz_rms(self):
        t = dm.rtty_table("RYRY DE K1ABC 599")
        with tempfile.TemporaryDirectory() as d:
            r = digi.decode_disc(self.stream_hz(t, 10.0, 2.0), "rtty", d)
        self.assertIn("RYRY DE K1ABC 599", r[0])

    @unittest.skipUnless(have("jt9"), "WSJT-X not installed")
    def test_ft8_at_10_hz_rms(self):
        t = dm.Table("ft8", FT8_CQ, [1] * 79, 160000, 6250, 20, 15.0, 0.5)
        with tempfile.TemporaryDirectory() as d:
            r = digi.decode_disc(self.stream_hz(t, 5.0, 2.0), "ft8", d)
        self.assertEqual([m for _, _, _, m in r[0]], ["CQ K1ABC FN42"])


if __name__ == "__main__":
    unittest.main()
