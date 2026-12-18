# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Per-unit calibration of the levers, kept on the host.

Every value is measured on the bench for one unit (id5100_fsk_cal.py):
none is ever compiled in, and nothing is assumed for a unit that was not
measured. The file is JSON, one per unit, keyed by the radio's own unit id
(FskRadio.unit_id(): the ID-5100's is the CRC-32 of its factory calibration
block), so a calibration never follows the wrong radio:

  {"model": "id5100", "unit": "id5100-1a2b3c4d", "updated": "...",
   "bands": {"a": {"k_mhz": -5012, "centre": 117, ..., "measured": {...}},
             "b": {...}}}

Default location: $DIGIMODES_CAL_DIR or ~/.config/openrtx-digimodes/,
file <unit>.json. A --cal path overrides it; a file of the old layout
({"a": {...}, "b": {...}}) is read as its bands.
"""
import json
import os
import time

DEFAULT_DIR = os.path.expanduser(os.environ.get("DIGIMODES_CAL_DIR",
                                                "~/.config/openrtx-digimodes"))

# What a band's calibration holds (all optional; None = not measured)
BAND_KEYS = (
    "k_mhz",        # slow lever: carrier mHz per REFC count (signed)
    "centre",       # REFC that puts the carrier on frequency (None = stock trim)
    "da_mhz",       # DA0: carrier mHz per count (0 = DA0 unused)
    "tau_ms",       # DA0 path's high-pass time constant
    "deviation",    # SC-1445 reg 6 on the FM path while keyed (None = stock)
    "dsp_mhz",      # DSP TX DAC: carrier mHz per DAC count (DV path)
    "dsp_tau_ms",   # DV path's high-pass time constant (0 = DC-coupled enough)
    "dv_deviation", # SC-1445 reg 6 on the DV path (None = the DV cal's)
    "dsp_pol",      # +1 / -1: the DV path's sign (folded into dsp_mhz's sign)
)


class CalStore:
    """One unit's calibration file."""

    def __init__(self, unit=None, path=None, model="radio"):
        if path is None:
            if unit is None:
                raise ValueError("a calibration needs the unit id or a path")
            path = os.path.join(DEFAULT_DIR, f"{unit}.json")
        self.path = path
        self.data = {"model": model, "unit": unit, "bands": {}}
        if os.path.exists(path):
            with open(path) as f:
                d = json.load(f)
            if "bands" not in d:  # the first layout: {"a": {...}, "b": {...}}
                d = {"model": model, "unit": unit,
                     "bands": {k: v for k, v in d.items() if k in ("a", "b")}}
            self.data = d
        if unit and self.data.get("unit") not in (None, unit):
            raise ValueError(f"{path} is unit {self.data['unit']}, this radio is {unit}: "
                             "measure this one (id5100_fsk_cal.py) or pass --cal")
        if unit:
            self.data["unit"] = unit

    def band(self, band):
        """A band's values (a dict; missing keys = not measured)."""
        return dict(self.data["bands"].get(band, {}))

    def update(self, band, **values):
        b = self.data["bands"].setdefault(band, {})
        for k, v in values.items():
            if v is not None or k in b:
                b[k] = v
        self.data["updated"] = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())

    def save(self):
        d = os.path.dirname(os.path.abspath(self.path))
        os.makedirs(d, exist_ok=True)
        tmp = self.path + ".tmp"
        with open(tmp, "w") as f:
            json.dump(self.data, f, indent=1, sort_keys=True)
            f.write("\n")
        os.replace(tmp, self.path)
        return self.path
