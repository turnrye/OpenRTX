# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a radio offers the digital modes, behind one interface.

A radio that can move its carrier by small amounts while keyed can carry
these modes with no audio path at all. Its frequency levers come in two
kinds, and a mode needs one or both:

- a *slow* lever, DC-coupled but coarse and slow to move: a reference
  oscillator trim (the ID-5100's REFC, the TCXO's VCON; a PLL's fractional
  word on other radios). It holds a long tone (FT8, WSPR, QRSS), so it
  carries the tone or the mean of a fast mode;
- a *fast* lever, AC-coupled but fine and wide: a modulator input driven by
  a DSP or a D/A (the ID-5100's SC-1445 TX DAC through its DV path, or its
  DA0). It carries MSK144, 9600 bd, POCSAG, PSK31's phase pulses.

A radio's backend (digimodes/radios/) implements FskRadio over whatever its
firmware speaks; the CLI, the calibration and the tests only use this. The
firmware enforces its own limits (bands, power, key time) whatever a host
sends: the host checks too, so it can say why before keying.
"""
from abc import ABC, abstractmethod
from dataclasses import dataclass


@dataclass
class Lever:
    """One way a radio moves its carrier while keyed."""
    name: str                 # "refc", "da0", "dsp"
    kind: str                 # "slow" (DC-coupled) or "fast" (AC-coupled)
    step_hz: float = 0.0      # resolution, Hz (0 = unknown, uncalibrated)
    range_hz: float = 0.0     # reach either side of the centre, Hz
    max_rate_bd: float = 0.0  # fastest symbol rate it follows
    tau_s: float = 0.0        # AC coupling's time constant (0 = DC or unknown)
    calibrated: bool = False


class PlayResult(str):
    """How a key-up ended: the firmware's end line (so it still reads as
    one), with what it says parsed out."""

    def __new__(cls, line, ok, reason, symbols=0, ms=0, extra=None):
        obj = str.__new__(cls, line)
        obj.line = line
        obj.ok = ok
        obj.reason = reason   # done, stop, byte, ptt, timeout, nolock, unkeyed, dsp
        obj.symbols = symbols
        obj.ms = ms
        obj.extra = extra or {}
        return obj


class FskRadio(ABC):
    """A radio that keys a data carrier and moves it with its levers."""

    #: radio model, for the calibration store ("id5100")
    model = "radio"

    @abstractmethod
    def unit_id(self):
        """A string unique to this unit (its calibration lives under it)."""

    @abstractmethod
    def levers(self, freq_hz):
        """The levers on the band of `freq_hz`, with their calibration."""

    @abstractmethod
    def apply_cal(self, cal):
        """Send a calibration (CalStore.band(...) dict) to the radio."""

    @abstractmethod
    def play(self, table, carrier_hz, offset_hz, delay_ms=0, lever="slow"):
        """Key at the radio's data-carrier power and play `table`, its tone
        0 at `carrier_hz + offset_hz`; returns at once, the play runs on the
        radio's own clock. Nothing may be sent until wait_end()."""

    @abstractmethod
    def wait_end(self, timeout_s):
        """Wait for the key-up to end: a PlayResult."""

    @abstractmethod
    def stop(self):
        """End a play or a stream now."""

    # Calibration carrier: key, move the levers, unkey
    @abstractmethod
    def cal_key(self, freq_hz, lever="slow"):
        """Key a steady carrier for calibration."""

    @abstractmethod
    def cal_set(self, coarse=None, fine=None):
        """Move the calibration carrier: the slow lever's raw value and/or
        the fast lever's (or DA0's) raw value."""

    @abstractmethod
    def cal_unkey(self):
        """End the calibration carrier."""

    def rx_stream(self, band, seconds, path="dsp", decim=None):
        """Receive: (rate, samples) blocks of the band's discriminator, the
        carrier's offset in the radio's units. Optional."""
        raise NotImplementedError

    def close(self):
        pass


def table_fits(table, lever):
    """Why `lever` cannot carry `table`, or None when it can."""
    if not lever.calibrated:
        return f"{lever.name} is not calibrated"
    if table.path == "fast" and lever.kind == "slow":
        return f"{table.mode} needs a fast lever ({lever.name} is DC-coupled and slow)"
    rate = 1.0 / table.unit_s if table.unit_s else 0.0
    if lever.max_rate_bd and rate > lever.max_rate_bd:
        return f"{table.mode} runs {rate:.0f} units/s, {lever.name} follows {lever.max_rate_bd:.0f}"
    span = (max(table.offsets_mhz()) - min(table.offsets_mhz())) / 1000.0
    if lever.range_hz and span / 2 > lever.range_hz:
        return f"{table.mode} spans {span:.0f} Hz, {lever.name} reaches +-{lever.range_hz:.0f}"
    return None
