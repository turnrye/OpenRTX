# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""Direct-carrier FSK digital modes for radios with no audio path to spare.

- core: the tables (encoders, synthesis, decoders, HackRF);
- modes: the modes that need a fast lever (FT4, MSK144, WSPR, POCSAG, ...);
- radio: the FskRadio interface a radio implements;
- radios/: the backends (radios/id5100.py);
- calstore: each unit's measured calibration, on the host.
"""
