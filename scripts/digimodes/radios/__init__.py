# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Radio backends: each implements digimodes.radio.FskRadio."""


def open_radio(model, port, log=None):
    """A backend by model name; port "sim" is the simulated bench
    (digimodes/sim.py: no hardware, virtual time)."""
    if model == "id5100":
        from .id5100 import Id5100
        if port == "sim":
            from ..sim import SimClock, SimConsole
            return Id5100("sim", log, ser=SimConsole(SimClock()))
        return Id5100(port, log)
    raise ValueError(f"no backend for {model!r} (have: id5100)")
