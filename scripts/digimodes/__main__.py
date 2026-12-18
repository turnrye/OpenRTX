# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""python3 -m digimodes (from scripts/): the command line, digimodes/cli.py."""
import sys

from .cli import main

sys.exit(main())
