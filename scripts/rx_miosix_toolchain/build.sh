#!/usr/bin/env bash
#
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build the rx-miosix-elf toolchain of cross_rx610.txt (ID-5100 main unit):
# binutils, GCC 9.2.0 and newlib 3.1.0 with the Miosix mp3.2 patches, as
# Miosix's install-script.sh builds arm-miosix-eabi, plus the patches next to
# this script, which add the RX target. Every download is checked against its
# SHA-256.
#
# Usage: scripts/rx_miosix_toolchain/build.sh PREFIX
#   PREFIX: install directory; put PREFIX/bin in PATH to build for the RX610.
#
# Env: WORK (build directory, default a new temporary one), JOBS.
# Debian/Ubuntu needs build-essential curl xz-utils libgmp-dev libmpfr-dev
# libmpc-dev zlib1g-dev flex bison.

set -euo pipefail

if [ $# -ne 1 ]; then
    echo "usage: $0 PREFIX" >&2
    exit 1
fi

here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
PREFIX=$(cd "$1" && pwd)
WORK=${WORK:-$(mktemp -d)}
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN)}
T=rx-miosix-elf

BINUTILS_VER=2.47
BINUTILS_URL=https://ftp.gnu.org/gnu/binutils/binutils-2.47.tar.xz
BINUTILS_SHA256=154ab23b60070e8f27013c22977f1129425d67d1e8acd6e13010e617811e4cff
GCC_VER=9.2.0
GCC_URL=https://ftp.gnu.org/gnu/gcc/gcc-9.2.0/gcc-9.2.0.tar.xz
GCC_SHA256=ea6ef08f121239da5695f76c9b33637a118dcf63e24164422231917fa61fb206
NEWLIB_VER=3.1.0
NEWLIB_URL=https://sourceware.org/pub/newlib/newlib-3.1.0.tar.gz
NEWLIB_SHA256=fb4fa1cc21e9060719208300a61420e4089d6de6ef59cf533b57fe74801d102a
MIOSIX_PATCHES=https://raw.githubusercontent.com/fedetft/miosix-kernel/21a9e932d25ed411e02ea1dbd0cd96d609012f06/miosix/_tools/compiler/gcc-9.2.0-mp3.2/patches
MIOSIX_GCC_PATCH_SHA256=9096be7b286bd0f9cf5394de57759b865bebecc8d29a08762bcda842d567ff34
MIOSIX_NEWLIB_PATCH_SHA256=c57e83d577db3fd13bec44359c45f0370b3c49c99d6d5095d9a29771c8b26afb
MIOSIX_MAC_ARM64_PATCH_SHA256=70e487bac95fcae3a6cad3bb57a5f646860d9fc63c37752afc42988beb5f81f3

sha256() {
    if command -v sha256sum >/dev/null; then
        sha256sum "$1"
    else
        shasum -a 256 "$1"
    fi | cut -d' ' -f1
}

# Download into $WORK/dl, check the SHA-256, print the path.
fetch() {
    local url=$1 want=$2 file got
    file="$WORK/dl/$(basename "$url")"
    mkdir -p "$WORK/dl"
    [ -f "$file" ] || curl -fsSL --retry 3 -o "$file" "$url"
    got=$(sha256 "$file")
    if [ "$got" != "$want" ]; then
        echo "checksum mismatch for $url: got $got, want $want" >&2
        exit 1
    fi
    echo "$file"
}

# GMP, MPFR and MPC: Homebrew on macOS, system packages elsewhere.
hostlibs=()
if [ "$(uname -s)" = Darwin ] && command -v brew >/dev/null; then
    hostlibs=(--with-gmp="$(brew --prefix gmp)"
              --with-mpfr="$(brew --prefix mpfr)"
              --with-mpc="$(brew --prefix libmpc)")
fi

mkdir -p "$WORK/src" "$WORK/build-binutils" "$WORK/build-gcc" \
         "$WORK/build-newlib"
tar -xf "$(fetch "$BINUTILS_URL" "$BINUTILS_SHA256")" -C "$WORK/src"
tar -xf "$(fetch "$GCC_URL" "$GCC_SHA256")" -C "$WORK/src"
tar -xf "$(fetch "$NEWLIB_URL" "$NEWLIB_SHA256")" -C "$WORK/src"
gcc_patch=$(fetch "$MIOSIX_PATCHES/gcc.patch" "$MIOSIX_GCC_PATCH_SHA256")
newlib_patch=$(fetch "$MIOSIX_PATCHES/newlib.patch" \
                     "$MIOSIX_NEWLIB_PATCH_SHA256")
mac_patch=$(fetch "$MIOSIX_PATCHES/gcc_mac_arm64.patch" \
                  "$MIOSIX_MAC_ARM64_PATCH_SHA256")

cd "$WORK/src"
patch -p0 -s < "$gcc_patch"
patch -p0 -s < "$mac_patch"
patch -p0 -s < "$here/gcc-rx-miosix.patch"
patch -p0 -s < "$here/gcc-9.2-host-clang.patch"
patch -p0 -s < "$newlib_patch"
patch -p0 -s < "$here/newlib-rx-miosix.patch"

export PATH="$PREFIX/bin:$PATH"
# GCC 9 predates C++17 and clang 16's stricter C defaults
hcflags="-O2 -Wno-implicit-function-declaration"
hcflags+=" -Wno-incompatible-function-pointer-types -Wno-int-conversion"
hcxxflags="-O2 -std=gnu++98 -Wno-register"

cd "$WORK/build-binutils"
"$WORK/src/binutils-$BINUTILS_VER/configure" --target=$T --prefix="$PREFIX" \
    --with-system-zlib --disable-nls --disable-werror --disable-gdb \
    --disable-sim --disable-gprofng
make -j"$JOBS" MAKEINFO=true all
make MAKEINFO=true install

cd "$WORK/build-gcc"
CFLAGS="$hcflags" CXXFLAGS="$hcxxflags" \
"$WORK/src/gcc-$GCC_VER/configure" --target=$T --prefix="$PREFIX" \
    "${hostlibs[@]}" --without-isl --with-system-zlib MAKEINFO=missing \
    --disable-shared --disable-libssp --disable-nls --disable-libgomp \
    --disable-libquadmath --disable-libstdcxx-pch \
    --disable-libstdcxx-dual-abi --disable-libstdcxx-filesystem-ts \
    --enable-threads=miosix --enable-languages=c,c++ --disable-lto \
    --disable-wchar_t --with-newlib \
    --with-headers="$WORK/src/newlib-$NEWLIB_VER/newlib/libc/include" \
    --disable-werror \
    --with-pkgversion="rx-miosix gcc $GCC_VER-mp3.2 + newlib $NEWLIB_VER"
# GCC 9's self-test can race the xgcc link under -j; a serial pass finishes it
make -j"$JOBS" all-gcc || make all-gcc
make install-gcc
# As Miosix's script: drop sys-include, so that GCC sees the newlib.h (with
# _WANT_REENT_SMALL) installed with newlib
rm -rf "$PREFIX/$T/sys-include"

cd "$WORK/build-newlib"
"$WORK/src/newlib-$NEWLIB_VER/configure" --target=$T --prefix="$PREFIX" \
    --enable-multilib --enable-newlib-reent-small \
    --enable-newlib-multithread --enable-newlib-io-long-long \
    --disable-newlib-io-c99-formats --disable-newlib-io-long-double \
    --disable-newlib-io-pos-args --disable-newlib-mb \
    --disable-newlib-supplied-syscalls
make -j"$JOBS"
make install

cd "$WORK/build-gcc"
make -j"$JOBS" all
make install

"$PREFIX/bin/$T-gcc" --version | head -1
