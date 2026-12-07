#!/usr/bin/env bash
# Check a release tarball the way the app uses it.
#
#   bash packaging/release/smoke.sh dist/linux-wallpaperengine-<VERSION>-linux-x86_64.tar.gz
#
# Extracts it with --strip-components=1 into a temporary folder, then, from another
# working directory and with no LD_LIBRARY_PATH:
# - ldd on every ELF file must resolve every library;
# - the engine's RUNPATH must still be $ORIGIN:$ORIGIN/lib:$ORIGIN/lib64;
# - `linux-wallpaperengine --help` must list every flag the app passes.
set -euo pipefail

tarball="$(realpath "$1")"
unset LD_LIBRARY_PATH

top="$(tar -tzf "$tarball" | cut -d/ -f1 | sort -u)"
expected="$(basename "$tarball" .tar.gz)"
if [ "$top" != "$expected" ]; then
    echo "the tarball must hold one top-level directory, $expected (found: $top)" >&2
    exit 1
fi

dir="$(mktemp -d)"
trap 'rm -rf "$dir"' EXIT
tar -xzf "$tarball" -C "$dir" --strip-components=1
cd /

fail=0
while IFS= read -r -d '' f; do
    if [ "$(head -c4 "$f" | od -An -c | tr -d ' ')" = '177ELF' ]; then
        if ldd "$f" 2>&1 | grep -q "not found"; then
            echo "unresolved libraries in ${f#"$dir"/}:" >&2
            ldd "$f" | grep "not found" >&2
            fail=1
        fi
    fi
done < <(find "$dir" -type f -print0)
[ "$fail" = 0 ] || exit 1

for exe in linux-wallpaperengine liblinux-wallpaperengine-lib.so; do
    rp="$(readelf -d -W "$dir/$exe" | sed -n 's/.*(RUNPATH).*\[\(.*\)\]/\1/p')"
    if [ "$rp" != '$ORIGIN:$ORIGIN/lib:$ORIGIN/lib64' ]; then
        echo "$exe has RUNPATH '$rp', expected \$ORIGIN:\$ORIGIN/lib:\$ORIGIN/lib64" >&2
        exit 1
    fi
done

help="$("$dir/linux-wallpaperengine" --help 2>&1)" || {
    echo "linux-wallpaperengine --help failed:" >&2
    echo "$help" >&2
    exit 1
}
for flag in --screen-root --window --bg --playlist --scaling --fps --no-fullscreen-pause \
    --volume --silent --noautomute --no-audio-processing --assets-dir --disable-mouse \
    --disable-parallax --disable-particles --set-property --headless --frame-stream; do
    if ! grep -q -- "$flag\b" <<<"$help"; then
        echo "--help does not list $flag" >&2
        echo "$help" >&2
        exit 1
    fi
done

echo "smoke test passed: every library resolves and --help lists every flag the app uses"
