#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""The ID-5100's digital modes from a computer: python3 -m digimodes with
--radio id5100 (digimodes/cli.py has the commands; "modes" lists them).

Run with: uv run --with pyserial --with numpy scripts/id5100_digi.py ...
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from digimodes.cli import *  # noqa: E402,F401,F403
from digimodes.cli import main  # noqa: E402

if __name__ == "__main__":
    sys.exit(main(default_radio="id5100"))
