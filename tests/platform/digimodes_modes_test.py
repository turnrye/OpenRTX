# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host tests of scripts/digimodes/modes.py (FT4, WSPR, MSK144, POCSAG,
PSK31, G3RUH 9600, fast RTTY, FSK441) and decoders.py: each mode's table
-> Table.freq_trace (its own ramp shape) -> what a receiver hears -> an
independent decoder (WSJT-X's jt9 / wsprd, multimon-ng, direwolf's atest)
-> the message comes back, clean and with noise; plus encoder known-answer
checks against WSJT-X's own tools. Tests needing a missing tool skip.

Run with:
  uv run --with numpy python3 -m unittest tests/platform/digimodes_modes_test.py
"""
import os
import random
import shutil
import sys
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "scripts"))
from digimodes import core  # noqa: E402
from digimodes import decoders as dec  # noqa: E402
from digimodes import modes  # noqa: E402

WSJTX_EXTRA = "/usr/local/wsjtx"           # ft4sim, wsprcode (WSJT-X's build tree)


def have_wsjtx(tool):
    try:
        core.wsjtx_tool(tool)
        return True
    except FileNotFoundError:
        return False


def extra_tool(name):
    p = os.path.join(WSJTX_EXTRA, name)
    return p if os.access(p, os.X_OK) else shutil.which(name)


def have(name):
    return bool(shutil.which(name) or extra_tool(name))


def ints_block(out, header):
    """The integers in the block after a header line (wsprcode's output)."""
    lines = out.splitlines()
    i = next(k for k, line in enumerate(lines) if line.strip().startswith(header))
    vals = []
    for line in lines[i + 1:]:
        if not line.strip():
            break
        vals += [int(x) for x in line.split()]
    return vals


def run(tool, *args):
    import subprocess
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        return subprocess.run([tool, *args], cwd=d, capture_output=True, text=True,
                              timeout=60).stdout


def mean_frac(t):
    """The table's time-weighted mean level from the middle of its levels,
    as a fraction of the span: what an AC-coupled lever shifts the carrier by."""
    off = np.array(t.offsets_mhz(), dtype=float)
    w = np.array(t.units, dtype=float)
    mean = np.sum(off[t.tones] * w) / w.sum()
    return (mean - (off.max() + off.min()) / 2) / (off.max() - off.min())


FT4_MSG = "CQ K1ABC FN42"


@unittest.skipUnless(have_wsjtx("ft8code"), "needs WSJT-X's ft8code")
class Ft4Test(unittest.TestCase):

    def test_crc_and_parity_match_ft8code(self):
        for msg in (FT4_MSG, "K1ABC W9XYZ R-09", "TNX BOB 73 GL", "123456789ABCDEF012",
                    "<PA9XYZ> <G4ABC/P> 570123 IO91NP", "CQ PJ4/K1ABC"):
            m, crc, par = modes.ft8code_bits(msg)
            self.assertEqual(modes.crc14(m), crc, msg)
            self.assertEqual(modes.ldpc_codeword(m), m + crc + par, msg)

    def test_derive_ldpc_parity(self):
        """The procedure that made LDPC_PARITY reproduces it."""
        rng = random.Random(1)
        alpha = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ+-./?"
        msgs = ["".join(rng.choice(alpha) for _ in range(13)) for _ in range(60)]
        msgs += ["%X" % rng.getrandbits(71) for _ in range(20)]
        msgs += ["CQ K1ABC FN42", "K1ABC RR73; W9XYZ <KH1/KH7Z> -08", "K1ABC W9XYZ 6A WI",
                 "W9XYZ K1ABC R 17B EMA", "CQ G4ABC/P IO91", "K1ABC W9XYZ 579 WI",
                 "<PA9XYZ> <G4ABC/P> 570123 IO91NP", "CQ PJ4/K1ABC", "K1ABC/R W9XYZ EN37"]
        np.testing.assert_array_equal(modes.derive_ldpc_parity(msgs), modes.LDPC_PARITY)

    def test_table(self):
        t = modes.make_table("ft4", FT4_MSG)
        self.assertEqual(len(t.tones), 103)
        self.assertEqual(t.tones[:4], [0, 1, 3, 2])
        self.assertEqual(t.tones[99:], [3, 2, 0, 1])
        self.assertAlmostEqual(t.duration_s(), 103 * 0.048)
        self.assertEqual((t.spacing_mhz, t.period_s, t.start_s, t.path, t.ramp_shape),
                         (20833, 7.5, 0.5, "any", "cosine"))

    @unittest.skipUnless(extra_tool("ft4sim"), "needs WSJT-X's ft4sim")
    def test_tones_match_ft4sim(self):
        out = run(extra_tool("ft4sim"), FT4_MSG, "1500", "0", "0", "0", "1", "99")
        lines = out.splitlines()
        i = next(k for k, line in enumerate(lines) if line.startswith("Channel symbols"))
        ref = [int(c) for c in (lines[i + 1] + lines[i + 2]).strip()]
        self.assertEqual(modes.ft4_tones(FT4_MSG), ref)

    @unittest.skipUnless(have_wsjtx("jt9"), "needs WSJT-X's jt9")
    def test_jt9_decodes(self):
        t = modes.make_table("ft4", FT4_MSG)
        tr = t.freq_trace(core.AUDIO_RATE)
        for snr in (None, -14):
            au = dec.usb_audio_from_trace(tr, core.AUDIO_RATE, t.audio_hz, snr_db=snr,
                                          lead_s=t.start_s, total_s=t.period_s)
            res = dec.jt9_audio(au, ["-5"], period=7.5)
            self.assertIn(FT4_MSG, [r[3] for r in res], f"SNR {snr}")
            self.assertTrue(all(abs(r[1]) < 0.2 for r in res), res)  # DT 0: 0.5 s in


class WsprTest(unittest.TestCase):
    MSG = "K1ABC FN42 37"

    def test_table(self):
        t = modes.make_table("wspr", self.MSG)
        self.assertEqual(len(t.tones), 162)
        self.assertEqual([x & 1 for x in t.tones], modes.WSPR_SYNC)
        self.assertAlmostEqual(t.duration_s(), 162 * 8192 / 12000, places=6)
        self.assertEqual((t.spacing_mhz, t.period_s, t.start_s, t.path), (1465, 120.0, 1.0,
                                                                           "slow"))
        self.assertEqual(t, modes.make_table("wspr", "", call="k1abc", grid="fn42", dbm=37))

    @unittest.skipUnless(extra_tool("wsprcode"), "needs WSJT-X's wsprcode")
    def test_tones_match_wsprcode(self):
        for msg in (self.MSG, "W9XYZ EN37 30", "G4JNT IO90 0", "KA1ABC FN31 50"):
            out = run(extra_tool("wsprcode"), msg)
            self.assertEqual(ints_block(out, "Sync symbols"), modes.WSPR_SYNC)
            call, grid, dbm = msg.split()
            self.assertEqual(modes.wspr_tones(call, grid, int(dbm)),
                             ints_block(out, "Channel symbols"), msg)

    @unittest.skipUnless(have_wsjtx("wsprd"), "needs WSJT-X's wsprd")
    def test_wsprd_decodes(self):
        t = modes.make_table("wspr", self.MSG)
        tr = t.freq_trace(core.AUDIO_RATE)
        for snr in (None, -24):
            au = dec.usb_audio_from_trace(tr, core.AUDIO_RATE, t.audio_hz, snr_db=snr,
                                          lead_s=t.start_s, total_s=114.0)
            res = dec.wspr_decode(au, dial_mhz=144.489)
            self.assertIn(self.MSG, [r[4] for r in res], f"SNR {snr}")
            # dial + 1500 Hz + 1.5 tones
            self.assertAlmostEqual(res[0][2], 144.4905022, places=5)


MSK_MSG = "K1ABC W9XYZ EN37"


@unittest.skipUnless(have_wsjtx("msk144code"), "needs WSJT-X's msk144code")
class Msk144Test(unittest.TestCase):

    def test_table(self):
        t = modes.make_table("msk144", MSK_MSG)
        self.assertEqual(len(t.tones), 144)
        self.assertEqual((t.unit_us, t.spacing_mhz, t.audio_hz, t.path, t.repeat),
                         (500, 1000000, 1000.0, "fast", 208))
        self.assertAlmostEqual(t.duration_s(), 208 * 0.072)

    def test_fm_matches_oqpsk(self):
        """The FM form (rectangular +-500 Hz pulses, continuous phase) is
        genmsk_128_90's half-sine OQPSK of the same bits, to a constant phase."""
        t = modes.make_table("msk144", MSK_MSG, repeat=1)
        bits = modes.msk144_bits_from_tones(t.tones)
        self.assertEqual(bits[:8], modes.MSK144_SYNC)
        sps = 64
        rate = 2000 * sps
        f = t.freq_trace(rate, ramp=False) - 500.0
        ph = 2 * np.pi * (np.cumsum(f) - f / 2) / rate     # the phase mid-sample
        z = np.exp(1j * ph)
        ref = modes.msk144_oqpsk(bits, sps)
        c = np.vdot(ref, z) / np.linalg.norm(ref) / np.linalg.norm(z)
        self.assertGreater(abs(c), 0.999)

    @unittest.skipUnless(have_wsjtx("jt9"), "needs WSJT-X's jt9")
    def test_jt9_decodes(self):
        t = modes.make_table("msk144", MSK_MSG)
        tr = t.freq_trace(core.AUDIO_RATE)
        for snr, corner in ((None, 0), (-2, 0), (None, 1.0)):
            x = dec.ac_coupled(tr, core.AUDIO_RATE, corner)     # an AC-coupled lever
            au = dec.usb_audio_from_trace(x, core.AUDIO_RATE, t.audio_hz, snr_db=snr)
            self.assertIn(MSK_MSG, dec.msk144_decode(au), f"SNR {snr}, corner {corner}")


class PocsagTest(unittest.TestCase):

    def test_bch(self):
        # The sync and idle codewords are themselves codewords (ITU-R M.584)
        self.assertEqual(modes.pocsag_codeword(modes.POCSAG_SYNC >> 11), modes.POCSAG_SYNC)
        self.assertEqual(modes.pocsag_codeword(modes.POCSAG_IDLE >> 11), modes.POCSAG_IDLE)
        # Every codeword: even parity, and divisible by the generator
        for d in (0, 1, 0x155555, 0x1FFFFF, 1234567 >> 3 << 2 | 3):
            cw = modes.pocsag_codeword(d)
            self.assertEqual(bin(cw).count("1") % 2, 0)
            reg = cw >> 1
            for i in range(30, 9, -1):
                if reg & (1 << i):
                    reg ^= modes.POCSAG_BCH_POLY << (i - 10)
            self.assertEqual(reg, 0)

    def test_structure(self):
        cws = modes.pocsag_codewords(1234567, 3, "HELLO")
        self.assertEqual(len(cws) % 17, 0)
        self.assertEqual(cws[0], modes.POCSAG_SYNC)
        frame = 1234567 % 8
        self.assertTrue(all(c == modes.POCSAG_IDLE for c in cws[1:1 + 2 * frame]))
        addr = cws[1 + 2 * frame]
        self.assertEqual(addr >> 31, 0)
        self.assertEqual((addr >> 11) & 0xFFFFF, ((1234567 >> 3) << 2) | 3)
        t = modes.make_table("pocsag1200", "1234567:A:HELLO")
        self.assertEqual(t.tones[:4], [0, 1, 0, 1])              # preamble 1010: 1 = low
        self.assertEqual(len(t.tones), 576 + 32 * len(cws))
        self.assertEqual((t.unit_ns, t.spacing_mhz, t.audio_hz, t.path, t.ramp_shape),
                         (833333, 9000000, -4500.0, "fast", "cosine"))

    @unittest.skipUnless(have("multimon-ng"), "needs multimon-ng")
    def test_multimon_decodes(self):
        rate = 48000
        for baud in (512, 1200, 2400):
            for msg, want in (("1234567:A:HELLO WORLD", (1234567, 3, "Alpha", "HELLO WORLD")),
                              ("123456:N:0123 456-789", (123456, 0, "Numeric", "0123 456-789"))):
                t = modes.make_table(f"pocsag{baud}", msg)
                pad = np.zeros(rate // 10)
                tr = np.concatenate([pad, t.freq_trace(rate) + t.audio_hz, pad])
                au = dec.disc_audio_from_trace(tr, rate, dec.MULTIMON_RATE, 4500)
                self.assertIn(want, dec.pocsag_decode(au, baud=baud), (baud, msg))
                if baud == 1200:
                    # The polarity is the standard's: inverted does not decode
                    self.assertEqual(dec.pocsag_decode(au, baud=baud, polarity="inverted"),
                                     [])
                    noisy = dec.disc_audio_from_trace(tr, rate, dec.MULTIMON_RATE, 4500,
                                                      snr_db=8, bw_hz=12000)
                    self.assertIn(want, dec.pocsag_decode(noisy, baud=baud), "8 dB CNR")
                    ac = dec.disc_audio_from_trace(dec.ac_coupled(tr, rate, 1.0), rate,
                                                   dec.MULTIMON_RATE, 4500)
                    self.assertIn(want, dec.pocsag_decode(ac, baud=baud), "AC-coupled")


class Psk31Test(unittest.TestCase):
    TEXT = "CQ CQ de K1ABC: Hello, PSK31 world 0123456789!"

    def test_varicode(self):
        bits = modes.psk31_bits("e ", preamble=2, postamble=2)
        self.assertEqual(bits, [1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 1, 1])
        self.assertEqual(modes.PSK31_VARICODE[ord("e")], "11")
        self.assertEqual(modes.PSK31_VARICODE[ord("A")], "1111101")

    def test_pulses_are_half_cycles(self):
        """Phase at each bit centre is 0 or half a cycle (the pulses alternate
        sign), and steps by half a cycle exactly where a 0 bit is."""
        t = modes.make_table("psk31", "e Te")
        self.assertEqual((t.levels_mhz, t.unit_us, t.path, t.ramp_shape),
                         ([0, 31250, -31250], 4000, "fast", "cosine"))
        rate = 8000
        ph = np.cumsum(t.freq_trace(rate)) / rate
        spb = rate // 31.25
        bits = modes.psk31_bits("e Te")
        centres = ph[(np.arange(len(bits)) * spb + spb / 2).astype(int)]
        np.testing.assert_allclose(np.minimum(np.abs(centres), np.abs(centres - 0.5)), 0,
                                   atol=1e-9)
        steps = np.abs(np.diff(centres))
        np.testing.assert_allclose(steps, [0.5 if b == 0 else 0 for b in bits[1:]], atol=1e-9)
        self.assertLess(abs(np.mean(t.freq_trace(rate))), 0.5)

    def test_decodes(self):
        t = modes.make_table("psk31", self.TEXT)
        tr = t.freq_trace(core.AUDIO_RATE)
        for snr, corner in ((None, 0), (-6, 0), (None, 1.0)):
            x = dec.ac_coupled(tr, core.AUDIO_RATE, corner)
            au = dec.usb_audio_from_trace(x, core.AUDIO_RATE, t.audio_hz, snr_db=snr)
            self.assertEqual(dec.psk31_decode(au, audio_hz=t.audio_hz), self.TEXT,
                             f"SNR {snr}, corner {corner}")


AX25 = "N0CALL>APRS,WIDE1-1:Hello 9600 world"


class G3ruhTest(unittest.TestCase):

    def test_frame(self):
        self.assertEqual(modes.crc16_x25(b"123456789"), 0x906E)    # CRC-16/X.25 check
        f = modes.ax25_ui_frame("N0CALL", "APRS", "hi", ["WIDE1-1"])
        self.assertEqual(f[:7], bytes(c << 1 for c in b"APRS  ") + b"\xe0")
        self.assertEqual(f[20], (0x60 | 1 << 1 | 1))               # WIDE1-1, last address
        self.assertEqual(f[21:25], b"\x03\xf0hi")
        self.assertEqual(modes.crc16_x25(f[:-2]), f[-2] | f[-1] << 8)
        # The scrambler and its inverse
        x = [random.Random(2).getrandbits(1) for _ in range(200)]
        y = np.array(modes.g3ruh_scramble(x))
        d = y.copy()
        d[17:] = y[17:] ^ y[5:-12] ^ y[:-17]
        self.assertEqual(list(d[17:]), x[17:])
        t = modes.make_table("g3ruh", AX25)
        self.assertEqual((t.unit_ns, t.spacing_mhz, t.audio_hz, t.path, t.ramp_shape),
                         (104167, 6000000, -3000.0, "fast", "cosine"))
        self.assertEqual(t.message, AX25)

    def _trace(self, rate):
        t = modes.make_table("g3ruh", AX25)
        pad = np.zeros(rate // 20)
        return np.concatenate([pad, t.freq_trace(rate) + t.audio_hz, pad])

    def test_own_decoder(self):
        rate = 48000
        tr = self._trace(rate)
        self.assertEqual(dec.g3ruh_decode(dec.disc_audio_from_trace(tr, rate, rate, 3000),
                                          rate), [AX25])

    @unittest.skipUnless(have("atest"), "needs direwolf's atest")
    def test_atest_decodes(self):
        rate = 48000
        tr = self._trace(rate)
        for snr, corner in ((None, 0), (15, 0), (None, 1.0)):
            au = dec.disc_audio_from_trace(dec.ac_coupled(tr, rate, corner), rate, rate, 3000,
                                           snr_db=snr, bw_hz=20000)
            self.assertEqual(dec.ax25_decode(au, rate), [AX25], f"CNR {snr}, corner {corner}")

    @unittest.skipUnless(have("gen_packets") and have("atest"), "needs direwolf")
    def test_gen_packets_reference(self):
        """direwolf's own 9600 bd baseband decodes with the conventions
        modes.py uses (NRZI, then x^17 + x^12 + 1), either polarity."""
        ref = dec.gen_packets_9600(AX25, 48000)
        self.assertEqual(dec.g3ruh_decode(ref, 48000), [AX25])
        self.assertEqual(dec.g3ruh_decode(-ref, 48000), [AX25])
        self.assertEqual(dec.ax25_decode(ref, 48000), [AX25])


class RttyFastTest(unittest.TestCase):
    TEXT = "CQ CQ DE K1ABC 73 RYRYRY"

    def test_decodes(self):
        rate = core.AUDIO_RATE
        for mode, baud, shift in (("rtty75", 75, 170), ("rtty100", 100, 170),
                                  ("rtty75-850", 75, 850), ("rtty-850", 45.45, 850)):
            t = modes.make_table(mode, self.TEXT)
            self.assertEqual((t.path, t.ramp_shape, t.spacing_mhz), ("any", "cosine",
                                                                      shift * 1000))
            self.assertAlmostEqual(1 / t.unit_s / 2, baud, places=3)
            tr = t.freq_trace(rate)
            self.assertEqual(core.rtty_decode(tr, rate, baud=baud), self.TEXT, mode)
            noisy = dec.disc_audio_from_trace(tr - shift / 2, rate, rate, shift, snr_db=9,
                                              bw_hz=shift + 2 * baud)
            self.assertEqual(core.rtty_decode(noisy, rate, baud=baud), self.TEXT,
                             f"{mode} 9 dB CNR")


class Fsk441Test(unittest.TestCase):

    def test_alphabet(self):
        self.assertEqual(modes.fsk441_tones(" "), [0, 3, 3])       # space = code 15
        self.assertEqual(modes.fsk441_tones("A"), [1, 0, 1])       # 17
        self.assertEqual(modes.fsk441_tones("0E"), [2, 2, 3, 2, 3, 0])

    def test_decodes(self):
        t = modes.make_table("fsk441", "CQ K1ABC FN42")
        self.assertEqual((t.spacing_mhz, t.audio_hz, t.path, t.unit_ns), (441000, 882.0,
                                                                           "fast", 2267574))
        tr = t.freq_trace(core.AUDIO_RATE)[:core.AUDIO_RATE]      # a 1 s ping
        for snr in (None, 5):
            au = dec.usb_audio_from_trace(tr, core.AUDIO_RATE, t.audio_hz, snr_db=snr)
            self.assertIn("CQ K1ABC FN42 CQ K1ABC FN42", dec.fsk441_decode(au), f"SNR {snr}")


class TablesTest(unittest.TestCase):

    def test_names(self):
        with self.assertRaises(KeyError):
            modes.make_table("ft8", "CQ K1ABC FN42")       # core's, not here
        with self.assertRaises(KeyError):
            modes.make_table("rtty", "RY")
        self.assertEqual(modes.make_table("pocsag", "1:A:X").mode, "pocsag1200")
        self.assertEqual(modes.make_table("pocsag", "1:A:X", baud=2400).mode, "pocsag2400")

    def test_fast_tables_mean(self):
        """An AC-coupled lever moves the carrier by the table's mean level.
        The fast tables keep it small: PSK31's alternating pulses and
        POCSAG's preamble and codewords are balanced; MSK144's and G3RUH's
        (scrambled) bits nearly so; FSK441 repeats a message, so its mean is
        a fixed offset of a few % of the span (the decoders' frequency search
        absorbs it). RTTY (path "any") idles on mark, so its mean is far off
        the middle: on an AC-coupled lever its low corner must be well under
        1 Hz; on a DC-coupled one it does not matter."""
        limits = {"psk31": 0.01, "pocsag1200": 0.01, "msk144": 0.05, "g3ruh": 0.05,
                  "fsk441": 0.1}
        msgs = {"psk31": "CQ CQ de K1ABC", "pocsag1200": "1234567:A:HELLO WORLD",
                "msk144": MSK_MSG, "g3ruh": AX25, "fsk441": "CQ K1ABC FN42"}
        for mode, lim in limits.items():
            if mode == "msk144" and not have_wsjtx("msk144code"):
                continue
            t = modes.make_table(mode, msgs[mode])
            self.assertEqual(t.path, "fast")
            self.assertLess(abs(mean_frac(t)), lim, mode)
        self.assertGreater(mean_frac(modes.make_table("rtty75", "RYRY")), 0.1)
        # What the host adds to the rest carrier on an AC-coupled lever
        self.assertAlmostEqual(modes.mean_offset_hz(modes.make_table("psk31", "CQ")), 0,
                               delta=0.1)
        t = modes.make_table("pocsag1200", "1234567:A:HELLO WORLD")
        self.assertAlmostEqual(modes.mean_offset_hz(t), 4500 + mean_frac(t) * 9000)


if __name__ == "__main__":
    unittest.main()


class AprsTest(unittest.TestCase):
    """APRS / AX.25 on 1200 bd Bell 202 AFSK, as the DSP plays it."""

    def test_messages(self):
        t = modes.make_table("aprs", "", source="k1abc", lat=42.6190, lon=-71.3472,
                             comment="ID-5100")
        self.assertEqual(t.message, "K1ABC>APRS,WIDE1-1:!4237.14N/07120.83W>ID-5100")
        self.assertEqual(modes.make_table("aprs", "x", source="K1ABC", status="on air").message,
                         "K1ABC>APRS,WIDE1-1:>on air")
        self.assertEqual(modes.make_table("aprs", "N0CALL>APRS:raw").message, "N0CALL>APRS:raw")
        self.assertEqual(modes.make_table("aprs", "hi", source="K1ABC", path="").message,
                         "K1ABC>APRS:hi")
        with self.assertRaises(ValueError):
            modes.make_table("aprs", "no source")

    def test_table_fits_the_dsp(self):
        t = modes.make_table("aprs", "!4237.14N/07120.83W>ID-5100 OpenRTX", source="K1ABC")
        self.assertLessEqual(max(t.tones), 127)          # 8-bit symbols, 128 levels
        self.assertEqual(len(t.levels_mhz), 128)
        self.assertLess(len(t.tones), 16384)             # the DSP's table
        self.assertEqual(t.unit_ns, 83333)               # 12 kS/s: 4 / 48000 s
        # 300 ms of flags lead
        self.assertGreater(t.duration_s(), 0.3 + 40 * 8 / 1200)

    def test_decodes_direwolf_and_multimon(self):
        for dev, snr in ((3000, 20), (1400, 25)):
            t = modes.make_table("aprs", "!4237.14N/07120.83W>ID-5100", source="K1ABC",
                                 deviation_hz=dev)
            tr = t.freq_trace(48000) + t.levels_mhz[0] / 1000.0
            tr = dec.ac_coupled(tr, 48000, 1 / (2 * np.pi * 0.32))
            disc = dec.disc_audio_from_trace(tr, 48000, 48000, 2 * dev, snr_db=snr)
            want = "K1ABC>APRS,WIDE1-1:!4237.14N/07120.83W>ID-5100"
            if shutil.which("atest") or os.path.exists("/opt/homebrew/bin/atest"):
                self.assertIn(want, dec.ax25_decode(disc, 48000, baud=1200), (dev, snr))
            if shutil.which("multimon-ng") or os.path.exists("/usr/local/bin/multimon-ng"):
                got = dec.afsk1200_multimon(disc, 48000)
                self.assertTrue(any(want.split(":", 1)[1] in g for g in got), (dev, snr, got))
