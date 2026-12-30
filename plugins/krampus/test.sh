#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
# Tests of the KRAMPUS plugin. It needs z3, and code for x86-64 or arm64.
# Usage: sh plugins/krampus/test.sh [rcc]      (`make check-plugins`)
# rcc finds lib/rcc_plugin_krampus.so (.dylib, .dll) by itself: lib/ is the
# library directory of the rcc of the build tree.
#
# A line of test/*.c with `// WARN: check` must get a warning of that check,
# one with `// ALL: check` only with --krampus=all, and no other line any.
cd "$(dirname "$0")/../.." || exit 1
rcc=${1:-./rcc}
dir=plugins/krampus/test
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
export LC_ALL=C
failed=0
ran=0
case $(uname -s) in
Darwin) ext=.dylib ;;
MINGW* | MSYS* | CYGWIN*) ext=.dll ;;
*) ext=.so ;;
esac
# rcc.exe elsewhere: by wine
case $rcc in *.exe) ext=.dll ;; esac

# marked FILE WORDS: "line check" of each mark in FILE that is one of WORDS
marked() {
    awk -v words="$2" '{
        n = split(words, w, " ")
        for (k = 1; k <= n; k++)
            if ((p = index($0, "// " w[k] ": "))) { split(substr($0, p + length(w[k]) + 5), c, " "); print NR, c[1] }
    }' "$1" | sort
}

# warnings FILE: "line check" of each warning in the output FILE
warnings() {
    tr -d '\r' < "$1" | sed -n 's/^[^:]*:\([0-9]*\): .*warning: .*\[-Wkrampus-\([a-z]*\)\]$/\1 \2/p' | sort
}

# lines NAME FILE WORDS OPTIONS..: the warnings of FILE are the marks of WORDS
lines() {
    name=$1 file=$2 words=$3
    shift 3
    ran=$((ran + 1))
    "$rcc" "$@" -c "$dir/$file" -o "$tmp/out.o" > "$tmp/out" 2>&1
    marked "$dir/$file" "$words" > "$tmp/want"
    warnings "$tmp/out" > "$tmp/got"
    if ! cmp -s "$tmp/want" "$tmp/got"; then
        echo "FAIL $name: $file $*  (< expected, > found)"
        diff "$tmp/want" "$tmp/got"
        cat "$tmp/out"
        failed=$((failed + 1))
    fi
}

# says NAME STATUS TEXT OPTIONS..: rcc exits with STATUS and its output has TEXT
says() {
    name=$1 status=$2 text=$3
    shift 3
    ran=$((ran + 1))
    "$rcc" "$@" -o "$tmp/out.o" > "$tmp/out" 2>&1
    got=$?
    if [ $got != "$status" ] || ! grep -q -e "$text" "$tmp/out"; then
        echo "FAIL $name: $*: exit $got, expected $status and \"$text\""
        cat "$tmp/out"
        failed=$((failed + 1))
    fi
}

# The source says where: the same at every -O, with and without -g, and
# what the code shows of it again is not said twice.
for opt in -O0 -O1 -O2 "-O2 -g"; do
    # shellcheck disable=SC2086
    lines "checks $opt" checks.c WARN --krampus $opt
done
lines "all" all.c "WARN ALL" --krampus=all -O2
lines "not all" all.c WARN --krampus -O2

# One check alone, and all but some.
grep -v -e "WARN: copy" -e "WARN: recursion" $dir/checks.c > "$tmp/less.c"
"$rcc" --krampus -Wno-krampus-copy -Wno-krampus-recursion -c $dir/checks.c -o "$tmp/out.o" > "$tmp/out" 2>&1
ran=$((ran + 1))
marked "$tmp/less.c" WARN | wc -l > "$tmp/want"
warnings "$tmp/out" | wc -l > "$tmp/got"
if ! cmp -s "$tmp/want" "$tmp/got" || grep -q -e "krampus-copy" -e "krampus-recursion" "$tmp/out"; then
    echo "FAIL -Wno-krampus-copy -Wno-krampus-recursion"
    cat "$tmp/out"
    failed=$((failed + 1))
fi
"$rcc" -Wkrampus-byvalue -c $dir/checks.c -o "$tmp/out.o" > "$tmp/out" 2>&1
ran=$((ran + 1))
if [ "$(warnings "$tmp/out" | sed 's/.* //' | uniq)" != byvalue ]; then
    echo "FAIL -Wkrampus-byvalue alone"
    cat "$tmp/out"
    failed=$((failed + 1))
fi
says "no such check" 1 "no such check" -Wkrampus-nothing -c $dir/checks.c
says "-Werror" 1 "\[-Werror=krampus-copy\]" --krampus -Werror -c $dir/checks.c
"$rcc" -O2 -c $dir/checks.c -o "$tmp/out.o" > "$tmp/out" 2>&1
ran=$((ran + 1))
if [ -s "$tmp/out" ]; then
    echo "FAIL off: output without an option of the plugin"
    cat "$tmp/out"
    failed=$((failed + 1))
fi

# Loading: by name, as a file, and what cannot be loaded.
says "-fplugin=NAME" 0 "\[-Wkrampus-copy\]" -fplugin=krampus --krampus -c $dir/checks.c
says "-fplugin=FILE" 0 "\[-Wkrampus-copy\]" -fplugin=./lib/rcc_plugin_krampus$ext --krampus -c $dir/checks.c
says "no such plugin" 1 "cannot load the plugin" -fplugin=nothing -c $dir/prove.c
printf 'int rcc_plugin_abi = 0;\n' > "$tmp/not.c"
if ${CC:-cc} -shared "$tmp/not.c" -o "$tmp/not$ext" 2> /dev/null; then
    says "not a plugin" 1 "is not a plugin of rcc" "-fplugin=$tmp/not$ext" -c $dir/prove.c
fi
"$rcc" --plugins > "$tmp/out" 2>&1
ran=$((ran + 1))
if ! grep -q "^krampus " "$tmp/out"; then
    echo "FAIL --plugins"
    cat "$tmp/out"
    failed=$((failed + 1))
fi

# Assembly is looked at as it is, at its own lines.
case "$(uname -s) $(uname -m)" in
"Linux x86_64") says "assembly" 0 "lost.s:7: warning: result lost: fflush() in lost()" --krampus -c $dir/lost.s ;;
esac

# The prover. abi.c is proved only with the calling convention of the target.
for opt in -O2 "-O2 -g" -O3; do
    # shellcheck disable=SC2086
    lines "prove $opt" prove.c WARN --prove $opt
    # shellcheck disable=SC2086
    lines "abi $opt" abi.c WARN --prove $opt
done
says "proved" 0 "1 of 2 uses of memory proved bounded" --prove -O2 -c $dir/prove.c
says "-Wkrampus-unproved" 0 "1 of 2 uses of memory proved bounded" -Wkrampus-unproved -O2 -c $dir/prove.c
says "bound" 0 "0 of 2 uses of memory proved bounded" --prove-heap=100 -O2 -c $dir/prove.c
for opt in -O0 -O1; do
    says "prove $opt" 1 "--prove needs -O2 or higher" --prove $opt -c $dir/prove.c
done
KRAMPUS_SOLVER=/nonexistent/z3 says "no solver" 1 "--prove: " --prove -O2 -c $dir/prove.c

echo "krampus plugin: $((ran - failed)) of $ran tests passed"
[ $failed = 0 ]
