#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Builds the watch core (../core/*.c) with the host tests twice, once plain
# and once with the address and undefined-behaviour sanitizers, and runs both.
# The voice-message codec (../plat/w_adpcm.c, the one platform file with no
# ESP-IDF in it) gets the same two builds with test_adpcm.c.
# Exits non-zero when a build warns or a test fails.
#
#   tests/run.sh            both builds
#   CC=clang tests/run.sh   another compiler
set -eu

here=$(cd "$(dirname "$0")" && pwd)
core="$here/../core"
plat="$here/../plat"
out="${TMPDIR:-/tmp}/watch-core-tests.$$"
cc="${CC:-gcc}"
flags="-std=c11 -Wall -Wextra -Wshadow -Wconversion -Werror"

mkdir -p "$out"
trap 'rm -rf "$out"' EXIT

# The build's list of sources must name every file there is.
listed=$(sort "$core/SOURCES.txt")
found=$(cd "$core" && ls w_*.c | sort)
if [ "$listed" != "$found" ]; then
    echo "core/SOURCES.txt does not match core/*.c" >&2
    exit 1
fi

sources=""
for f in $listed; do
    sources="$sources $core/$f"
done

# Runs a test binary: its summary when it passes, everything it said when it
# does not. Not through a pipe, which would hide the binary's exit status.
run_tests() {
    if "$1" >"$out/log" 2>&1; then
        tail -n 3 "$out/log"
    else
        status=$?
        cat "$out/log"
        echo "== FAILED: $(basename "$1") exited with $status" >&2
        exit 1
    fi
}

echo "== plain build ($cc -O2)"
# shellcheck disable=SC2086
"$cc" $flags -O2 -I"$core" $sources "$here/test_core.c" -o "$out/test_plain"
run_tests "$out/test_plain"
# shellcheck disable=SC2086
"$cc" $flags -O2 -I"$plat" "$plat/w_adpcm.c" "$here/test_adpcm.c" -lm -o "$out/adpcm_plain"
run_tests "$out/adpcm_plain"

echo "== sanitizer build ($cc -fsanitize=address,undefined)"
# shellcheck disable=SC2086
"$cc" $flags -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
    -fno-sanitize-recover=all -I"$core" $sources "$here/test_core.c" -o "$out/test_san"
ASAN_OPTIONS=detect_leaks=1:abort_on_error=0 UBSAN_OPTIONS=print_stacktrace=1 \
    run_tests "$out/test_san"
# shellcheck disable=SC2086
"$cc" $flags -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
    -fno-sanitize-recover=all -I"$plat" "$plat/w_adpcm.c" "$here/test_adpcm.c" -lm -o "$out/adpcm_san"
ASAN_OPTIONS=detect_leaks=1:abort_on_error=0 UBSAN_OPTIONS=print_stacktrace=1 \
    run_tests "$out/adpcm_san"

echo "== all green"
