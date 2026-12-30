#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
# Takes the files of KRAMPUS in krampus/ from a commit of it, by default its
# newest, and puts win64.patch on top: what KRAMPUS does not have yet. Once
# it has it the patch does not apply any more: remove it then.
# Then: make plugins check-plugins.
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
if [ -s ../win64.patch ]; then patch -p1 < ../win64.patch; fi
echo "KRAMPUS is at $(cat COMMIT)"
