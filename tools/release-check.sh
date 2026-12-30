#!/bin/sh
# release-check.sh -- verify a release can be cut, without tagging or
# pushing anything.
#
# Usage: tools/release-check.sh VERSION
#   VERSION with or without the "v" prefix, e.g. "v1.2.5".
#
# Run by `make release-check VERSION=...` (and so by `make release`)
# after `make dist` has built the archives. Checks:
#
#   1. On a clean main branch, HEAD commit GPG-signed.
#   2. NEWS documents VERSION with today's date (test/news-check.sh).
#   3. The tag vVERSION does not exist yet, or points at HEAD.
#   4. The dist archives exist; rcc and its man page in the binary one
#      have VERSION; the source tarball unpacks, builds rcc, and the
#      built rcc compiles and runs a test program.
#   5. The release tools are usable: a GPG secret key to sign with,
#      gh installed and logged in.
#   6. The Fedora and Debian packages build from the source archive and
#      pass their checks: pkg/releaser.sh --local, which publishes
#      nothing. On Fedora only, where that script runs: skipped elsewhere.
set -eu

version="${1:?usage: $0 VERSION}"
version="${version#v}"
tag="v${version}"
gpg_fpr="${RCC_RELEASE_GPG_FPR:-38A4167B0DB69E49C5F7216CB8C28866AB27A7A2}"
fail=0

ok() { echo "  ok: $*"; }
bad() {
    echo "  FAIL: $*" >&2
    fail=1
}

echo "==> Git state"
branch="$(git rev-parse --abbrev-ref HEAD)"
if [ "$branch" = "main" ]; then ok "on main"; else bad "on branch $branch, not main"; fi
if [ -z "$(git status --porcelain --untracked-files=no)" ]; then
    ok "clean tree"
else
    bad "uncommitted changes"
fi
case "$(git log -1 --pretty=%G?)" in
    G | U) ok "HEAD is GPG-signed" ;;
    *) bad "HEAD is not GPG-signed (git commit --amend -S --no-edit)" ;;
esac
if git rev-parse -q --verify "refs/tags/$tag" >/dev/null; then
    if [ "$(git rev-parse "$tag^{commit}")" = "$(git rev-parse HEAD)" ]; then
        ok "tag $tag exists at HEAD (will be reused)"
    else
        bad "tag $tag exists and points elsewhere"
    fi
else
    ok "tag $tag is free"
fi

echo "==> NEWS"
if test/news-check.sh "$tag"; then :; else bad "NEWS not ready for $version"; fi

echo "==> Dist archives"
for f in rcc-"$version".tar.gz rcc-"$version".tar.xz \
    rcc-"$version"-src.tar.gz rcc-"$version"-src.tar.xz; do
    if [ -s "$f" ]; then ok "$f"; else bad "missing $f (make dist VERSION=$tag)"; fi
done

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
bin="rcc-$version.tar.gz"
if [ -s "$bin" ]; then
    echo "==> Version in $bin"
    mkdir "$tmp/bin"
    tar xzf "$bin" -C "$tmp/bin"
    exe="$(find "$tmp/bin" -type f -path '*/bin/rcc' | head -1)"
    if [ -n "$exe" ] && "$exe" --version | grep -q "^rcc $tag "; then
        ok "rcc --version is $tag"
    else
        bad "rcc --version in $bin is not $tag: $("$exe" --version 2>&1 | head -1)"
    fi
    man="$(find "$tmp/bin" -type f -name rcc.1 | head -1)"
    if [ -z "$man" ]; then
        echo "  skipped: no rcc.1 in $bin (pod2man missing)"
    elif grep -q "\"rcc $tag\"" "$man"; then
        ok "rcc.1 is of $tag"
    else
        bad "rcc.1 in $bin is not of $tag: $(grep -m1 '^\.TH' "$man")"
    fi
fi

src="rcc-$version-src.tar.gz"
if [ -s "$src" ]; then
    echo "==> Building from $src"
    tar xzf "$src" -C "$tmp"
    dir="$tmp/rcc-$version-src"
    if (cd "$dir" && make -s rcc >build.log 2>&1); then
        ok "rcc builds"
        printf '#include <stdio.h>\nint main(void){printf("%%d\\n",6*7);return 0;}\n' >"$tmp/t.c"
        if "$dir/rcc" "$tmp/t.c" -o "$tmp/t" && [ "$("$tmp/t")" = "42" ]; then
            ok "built rcc compiles and runs a test program"
        else
            bad "built rcc fails on a test program"
        fi
    else
        tail -20 "$dir/build.log" >&2
        bad "rcc does not build from $src"
    fi
fi

echo "==> Release tools"
if command -v gpg >/dev/null 2>&1 && gpg --list-secret-keys "$gpg_fpr" >/dev/null 2>&1; then
    ok "GPG secret key $gpg_fpr"
else
    bad "no GPG secret key $gpg_fpr (set RCC_RELEASE_GPG_FPR)"
fi
if command -v gh >/dev/null 2>&1 && gh auth status >/dev/null 2>&1; then
    ok "gh logged in"
else
    bad "gh missing or not logged in (gh auth login)"
fi

echo "==> Packages"
if grep -qs '^ID=fedora$' /etc/os-release; then
    if pkg/releaser.sh --local "$version"; then
        ok "Fedora and Debian packages build"
    else
        bad "pkg/releaser.sh --local $version"
    fi
else
    echo "  skipped: pkg/releaser.sh runs on Fedora only"
fi

if [ "$fail" -ne 0 ]; then
    echo "release-check: $tag is NOT ready" >&2
    exit 1
fi
echo "release-check: $tag is ready"
