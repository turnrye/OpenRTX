#!/bin/sh
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
# Host tests of the head <-> main link: framing and messages (C and Python,
# each decoding the other's frames) and the head's settings/codeplug records.
set -e
here=$(dirname "$0")
lib=$here/..
root=$here/../../../..
tmp=${TMPDIR:-/tmp}
cc -std=c99 -Wall -Wextra -Werror -I"$lib" -o "$tmp/id5100_test_link" \
   "$here/test_link.c" "$lib/id5100_link.c"
"$tmp/id5100_test_link" "$tmp/id5100_c.bin"
python3 "$lib/id5100_link.py" selftest
python3 "$lib/id5100_link.py" crosscheck "$tmp/id5100_c.bin" "$tmp/id5100_py.bin"
"$tmp/id5100_test_link" "$tmp/id5100_c.bin" "$tmp/id5100_py.bin"
cc -std=c99 -Wall -Wextra -Werror -I"$here" -I"$lib" -I"$root/openrtx/include" \
   -o "$tmp/id5100_test_records" "$here/test_records.c" "$lib/records_ID5100.c"
"$tmp/id5100_test_records"
