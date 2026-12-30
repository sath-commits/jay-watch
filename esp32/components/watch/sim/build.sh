#!/usr/bin/env bash
# Builds the desktop harness `wsim`: the watch's real UI and core code against
# LVGL 9.5 with an in-memory 410x502 screen. No display server needed.
#
#   LVGL_DIR=/path/to/lvgl-9.5.0 ./build.sh        (default: clones v9.5.0 into build/)
#
# Output: build/wsim. See README.md for the script commands.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
watch=$(cd "$here/.." && pwd)
out=${WSIM_BUILD:-$here/build}
mkdir -p "$out/obj"
if [ -z "${LVGL_DIR:-}" ]; then
    LVGL_DIR=$out/lvgl
    [ -d "$LVGL_DIR" ] || git clone --depth 1 -b v9.5.0 https://github.com/lvgl/lvgl "$LVGL_DIR"
fi
CC=${CC:-gcc}
CFLAGS="-std=gnu11 -O2 -g -DLV_CONF_INCLUDE_SIMPLE -DW_SIM=1 -I$here -I$LVGL_DIR -I$watch/core -I$watch/ui -I$watch/fonts"
WARN="-Wall -Wextra -Wshadow -Werror -Wno-unused-parameter"
# LVGL as one archive, rebuilt only when lv_conf.h changes.
if [ ! -f "$out/liblvgl.a" ] || [ "$here/lv_conf.h" -nt "$out/liblvgl.a" ]; then
    rm -rf "$out/lvobj" && mkdir -p "$out/lvobj"
    find "$LVGL_DIR/src" -name '*.c' | sort > "$out/lv_sources.txt"
    n=0
    while read -r f; do
        n=$((n + 1))
        echo "$CC $CFLAGS -w -c $f -o $out/lvobj/$n.o"
    done < "$out/lv_sources.txt" | xargs -P "$(nproc)" -I{} sh -c '{}'
    ar rcs "$out/liblvgl.a" "$out"/lvobj/*.o
fi
objs=()
for f in "$watch"/core/*.c "$watch"/ui/*.c "$watch"/fonts/*.c "$here"/*.c; do
    [ -e "$f" ] || continue
    o="$out/obj/$(echo "${f#"$watch"/}" | tr / _).o"
    w=$WARN
    case "$f" in */fonts/*) w=-w ;; esac
    if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ -n "$(find "$watch/core" "$watch/ui" "$here" -name '*.h' -newer "$o" | head -1)" ]; then
        echo "$CC $CFLAGS $w -c $f -o $o"
    fi
    objs+=("$o")
done | xargs -P "$(nproc)" -I{} sh -c '{}'
objs=()
for f in "$watch"/core/*.c "$watch"/ui/*.c "$watch"/fonts/*.c "$here"/*.c; do
    [ -e "$f" ] || continue
    objs+=("$out/obj/$(echo "${f#"$watch"/}" | tr / _).o")
done
$CC -o "$out/wsim" "${objs[@]}" "$out/liblvgl.a" -lm
echo "built $out/wsim"
