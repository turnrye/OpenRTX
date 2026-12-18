#!/bin/sh
# SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build OpenRTX's SUB RAM flasher with an h8300-elf GCC and regenerate
# ../sub_flasher_blob.h, the image the main unit uploads through Icom's
# loader. H8300_PREFIX: the toolchain's bin directory (default: from PATH).
#
#   platform/targets/ID5100_main/sub_flasher/build.sh [outdir]
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE/build}
CC=${H8300_PREFIX:+$H8300_PREFIX/}h8300-elf-gcc
OBJCOPY=${H8300_PREFIX:+$H8300_PREFIX/}h8300-elf-objcopy
mkdir -p "$OUT"
$CC -ms -Os -ffreestanding -nostdlib -fno-builtin -Wall -Wextra -Werror \
    -fno-jump-tables -T "$HERE/sub_flasher.ld" -Wl,--gc-sections \
    -o "$OUT/sub_flasher.elf" "$HERE/sub_flasher.c"
$OBJCOPY -O binary "$OUT/sub_flasher.elf" "$OUT/sub_flasher.bin"
python3 "$HERE/mkblob.py" "$OUT/sub_flasher.bin" "$HERE/../sub_flasher_blob.h"
