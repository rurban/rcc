#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
# Takes the files of KRAMPUS in krampus/ from a commit of it, by default its
# newest. Then: make plugins check-plugins.
# Not before https://github.com/chadbrewbaker/krampus/pull/2 is in that
# commit: asm.hpp and prove.hpp here have its changes, the calling convention
# of Windows, and would lose them.
# Usage: sh plugins/krampus/update.sh [COMMIT]
set -e
cd "$(dirname "$0")/krampus"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git clone -q https://github.com/chadbrewbaker/krampus "$tmp/krampus"
git -C "$tmp/krampus" -c advice.detachedHead=false checkout -q "${1:-HEAD}"
for f in asm.hpp prove.hpp rules.inc syscalls.inc LICENSE; do
    cp "$tmp/krampus/$f" .
done
git -C "$tmp/krampus" rev-parse HEAD > COMMIT
echo "KRAMPUS is at $(cat COMMIT)"
