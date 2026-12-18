#!/bin/bash
#
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Generate the nanopb code of core/peer from peer.proto, and from
# sub_peer.proto, its pruned twin for an RF processor. The generated files
# are committed, so building the firmware needs neither Python nor protobuf.
#
# Usage: scripts/gen_peer_proto.sh [--check]
#   --check: change nothing, fail if the committed files are out of date.
#
# Needs uv, or a python3 with protobuf and grpcio-tools (PEER_PYTHON).

set -e

cd "$(git rev-parse --show-toplevel)"

DIR=openrtx/src/core/peer
NANOPB=subprojects/nanopb

if [ ! -f "$NANOPB/generator/nanopb_generator.py" ]; then
    meson subprojects download nanopb >/dev/null
fi

if [ -n "$PEER_PYTHON" ]; then
    PY=("$PEER_PYTHON")
else
    PY=(uv run -q --no-project --with protobuf==7.37.0
        --with grpcio-tools==1.86.1 python3)
fi

OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT

"${PY[@]}" "$NANOPB/generator/nanopb_generator.py" -q -I "$DIR" -D "$OUT" \
    "$DIR/peer.proto" "$DIR/sub_peer.proto"

for f in peer.pb.h peer.pb.c sub_peer.pb.h sub_peer.pb.c; do
    if [ "$1" == "--check" ]; then
        if ! cmp -s "$OUT/$f" "$DIR/$f"; then
            echo "$DIR/$f is out of date: run scripts/gen_peer_proto.sh"
            exit 1
        fi
    else
        cp "$OUT/$f" "$DIR/$f"
    fi
done
