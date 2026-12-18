# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""The ID-5100's name for the digimodes package (scripts/digimodes/), kept
for the tools and runbooks that import it: the platform-neutral core, and
the ID-5100 backend as Radio."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from digimodes.core import *  # noqa: E402,F401,F403
from digimodes.core import _ints_after, _run  # noqa: E402,F401
from digimodes.radios.id5100 import Id5100 as Radio  # noqa: E402,F401
