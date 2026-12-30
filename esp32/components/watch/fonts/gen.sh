#!/usr/bin/env bash
# Regenerates the watch's bitmap fonts. Run from this folder.
#
#   FREDOKA=/path/to/Fredoka-variable.ttf LUCIDE=/path/to/lucide.ttf ./gen.sh
#
# Needs: python3 with fonttools, and `npm install lv_font_conv` (LV_FONT_CONV
# points at its binary). Fredoka is under the SIL Open Font License (OFL.txt
# here); the icons are Lucide (ISC licence, lucide.dev), from the npm package
# lucide-static (font/lucide.ttf).
#
# The build prompt allows Fredoka in at most 5 sizes plus one digits-only large
# size: 15, 18, 22, 28, 52 and the 136 px digits for the clock and the math
# question. The 52 holds numerals and signs only, which is all it is used for.
set -euo pipefail
: "${FREDOKA:?set FREDOKA to the variable font}" "${LUCIDE:?set LUCIDE to lucide.ttf}"
CONV=${LV_FONT_CONV:-lv_font_conv}
tmp=$(mktemp -d)
python3 - "$FREDOKA" "$tmp" "$LUCIDE" <<'PY'
import sys
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
for w in (500, 600):
    f = instantiateVariableFont(TTFont(sys.argv[1]), {"wght": w, "wdth": 100})
    f.save(f"{sys.argv[2]}/Fredoka-{w}.ttf")
# The icon font's ligature tables trip the converter: drop them.
f = TTFont(sys.argv[3])
for t in ("GSUB", "GPOS", "GDEF"):
    if t in f:
        del f[t]
f.save(f"{sys.argv[2]}/icons.ttf")
PY
TEXT="0x20-0x7E,0xA0-0xFF,0x2013,0x2019,0x201C,0x201D,0x2022,0x2026,0x2212"
gen() { # name size weight ranges
    "$CONV" --font "$tmp/Fredoka-$3.ttf" -r "$4" --size "$2" --bpp 4 --format lvgl \
        --no-compress --lv-include lvgl.h --lv-font-name "$1" -o "$1.c"
}
gen w_font_15 15 500 "$TEXT"
gen w_font_18 18 600 "$TEXT"
gen w_font_22 22 600 "$TEXT"
gen w_font_28 28 600 "0x20-0x7E,0x2019,0x2026"
gen w_font_52 52 600 "0x20,0x25,0x2B-0x3A,0x3D,0xD7,0xF7,0x2212"
gen w_font_136 136 600 "0x20,0x2B,0x2D,0x30-0x3A,0xD7,0xF7,0x2212"
# Icons (Lucide private-use codes; names in ../ui/w_icons.h).
ICONS="0xE038,0xE03A,0xE053,0xE054,0xE059,0xE05F,0xE063,0xE06C,0xE06F,0xE092,0xE0B2,0xE0B4,0xE0BE,0xE0D0,0xE0D3,0xE0E1,0xE0F2,0xE10B,0xE117,0xE118,0xE11E,0xE122,0xE12E,0xE13C,0xE140,0xE145,0xE152,0xE154,0xE165,0xE176,0xE178,0xE19F,0xE1AB,0xE1AE,0xE1AF,0xE1B2,0xE1B4,0xE1BC,0xE1D0,0xE1D6,0xE1E0,0xE20F,0xE242,0xE25D,0xE2C1,0xE343,0xE345,0xE353,0xE373,0xE39B,0xE3C5,0xE412,0xE4A3,0xE4F7,0xE587,0xE5DA"
icon() { # name size [codes]
    "$CONV" --font "$tmp/icons.ttf" -r "${3:-$ICONS}" --size "$2" --bpp 4 --format lvgl \
        --no-compress --lv-include lvgl.h --lv-font-name "$1" -o "$1.c"
}
icon w_icon_30 30
icon w_icon_20 20
# The big badge on a card and the people in Messages: only the glyphs used there.
icon w_icon_56 56 "0xE03A,0xE059,0xE05F,0xE06C,0xE092,0xE0B4,0xE0BE,0xE0F2,0xE11E,0xE122,0xE165,0xE176,0xE178,0xE19F,0xE1D6,0xE242,0xE345,0xE39B,0xE4A3,0xE4F7"
rm -rf "$tmp"
