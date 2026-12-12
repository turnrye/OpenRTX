#!/bin/sh
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
# Build + run the ID-5100 LCD driver test firmware on QEMU Cortex-M3,
# capture the semihosting stream, then decode + validate it.
#
# This is the pixel-perfect validation harness that travels with the driver:
# it links the in-tree id5100_lcd core against a logging stub of the five board
# primitives, replays init + a known test pattern under QEMU, and asserts the
# emitted command/data stream matches the reverse-engineered init and that the
# rendered bitmap round-trips the pattern exactly. See the icom-id5100 research
# repo for the RE this was built from.
set -e
cd "$(dirname "$0")"

# The portable driver now lives in the OpenRTX display drivers directory.
DRV=../../../drivers/display

CC=arm-none-eabi-gcc
CFLAGS="-mcpu=cortex-m3 -mthumb -nostdlib -ffreestanding -Os -g \
  -Wall -Wextra -ffunction-sections -fdata-sections"
LDFLAGS="-T lm3s6965.ld -Wl,--gc-sections -Wl,-e,Reset_Handler -nostartfiles"

echo "== compile + link =="
$CC $CFLAGS $LDFLAGS \
    startup.c test_main.c "$DRV/id5100_lcd.c" \
    -o test.elf
echo "built test.elf"

echo "== run under qemu-system-arm (lm3s6965evb, semihosting) =="
# This QEMU routes semihosting SYS_WRITE0 to stderr; capture that.
# QEMU returns non-zero from the firmware's SYS_EXIT; that is expected.
qemu-system-arm -M lm3s6965evb -nographic -semihosting \
    -kernel test.elf 2>stream.txt 1>/dev/null || true
echo "captured $(wc -l < stream.txt) lines to stream.txt"

echo "== decode + validate =="
python3 -I decode.py stream.txt
