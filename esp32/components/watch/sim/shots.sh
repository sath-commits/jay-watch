#!/usr/bin/env bash
# Builds the simulator and writes a picture of every screen to docs/screens/.
#   LVGL_DIR=/path/to/lvgl-9.5.0 ./shots.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=$(cd "$here/../../../.." && pwd)/docs/screens
mkdir -p "$out"
"$here/build.sh" >/dev/null
cd "$out"
sed "s|^picture |picture $here/|" "$here/screens.txt" | grep -v '^#' | "$here/build/wsim" 2>&1 | grep -v "Warn" || true
# The simulator writes plain uncompressed PNGs; pack them if Pillow is around.
python3 - "$out" <<'PY' || true
import glob, sys
from PIL import Image
for f in glob.glob(sys.argv[1] + "/*.png"):
    Image.open(f).convert("RGB").save(f, optimize=True)
PY
ls "$out" | wc -l
