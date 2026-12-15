#!/bin/sh
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
# Host tests of the main unit's EEPROM driver and settings/codeplug store.
set -e
here=$(dirname "$0")
root=$here/../../../..
out=${TMPDIR:-/tmp}/id5100_test_store
cc -std=c99 -Wall -Wextra -Werror -I"$root/platform/drivers/NVM" \
   -I"$root/platform/drivers/id5100_link" -I"$here/.." -o "$out" \
   "$here/test_store.c" "$here/../store.c" "$root/platform/drivers/NVM/M24M02.c" \
   "$root/platform/drivers/id5100_link/id5100_link.c"
"$out"
