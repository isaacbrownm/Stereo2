#!/bin/bash
# import_suite.sh - every model in a folder, imported unchanged and rendered: a tiny scene per model (a golden look, a
# meadow, the model at 6 m), rendered by ./stereomaker, then one contact sheet of them all, each with a close-up of
# its middle copy, and a summary of what the importer said about each (summary.txt: model, seconds, triangles, and
# every warning and note on what was used or left out).
#
#   tests/import_suite.sh ASSETS OUT [WxH] [quality]
#
# ASSETS holds .glb files, .gltf files (in their own folders, beside their buffers and images) and .obj files, at
# any depth.  OUT gets NAME.sm, NAME.png, NAME_report.txt per model, summary.txt and sheet.png.  Environment:
# STEREOMAKER (the engine, default ./stereomaker), PERIOD (a stereo period= for every scene, e.g. 1/4 for a closer
# look), Z (the model's depth, default 6), SIZE_M (its size, default 1.4), LOOK (default golden), ONLY (a regular
# expression: only the models whose file name matches).
set -u
ASSETS=${1:?assets folder}
OUT=${2:?output folder}
PIC=${3:-640x360}
Q=${4:-draft}
SM=${STEREOMAKER:-./stereomaker}
Z=${Z:-6}
SIZE_M=${SIZE_M:-1.4}
LOOK=${LOOK:-golden}
ONLY=${ONLY:-.}
mkdir -p "$OUT"
: > "$OUT/summary.txt"
find "$ASSETS" -type f \( -iname '*.glb' -o -iname '*.gltf' -o -iname '*.obj' \) -not -path "$OUT/*" | grep -E "$ONLY" | sort | while read -r f; do
    name=$(basename "${f%.*}")
    abs=$(cd "$(dirname "$f")" && pwd)/$(basename "$f")
    {
        echo "look $LOOK"
        [ -n "${PERIOD:-}" ] && echo "stereo period=$PERIOD"
        echo "ground meadow"
        echo "model file=$abs at=0,$Z size=$SIZE_M"
    } > "$OUT/$name.sm"
    t0=$(date +%s.%N)
    "$SM" "$OUT/$name.sm" --size "$PIC" --quality "$Q" --no-depth -o "$OUT/$name" > "$OUT/$name.log" 2>&1
    code=$?
    t1=$(date +%s.%N)
    secs=$(echo "$t1 - $t0" | bc)
    tris=$(grep -m1 -o "$name: [0-9]* triangles" "$OUT/${name}_report.txt" 2>/dev/null | grep -o '[0-9]* triangles')
    printf '%-28s %6.1f s  exit %d  %s\n' "$name" "$secs" "$code" "${tris:-no triangles}" | tee -a "$OUT/summary.txt"
    grep -E "^(warning|error|note) +model $name:|^error" "$OUT/${name}_report.txt" 2>/dev/null | grep -v "triangles," |
        sed 's/^/    /' >> "$OUT/summary.txt"
done

# the contact sheet: each render small, beside a close-up of its middle (where the model stands)
python3 -I - "$OUT" <<'EOF'
import glob, os, sys
from PIL import Image, ImageDraw
out = sys.argv[1]
names = sorted(p[:-3] for p in glob.glob(os.path.join(out, "*.sm")))
tiles = []
for n in names:
    try: im = Image.open(n + ".png").convert("RGB")
    except OSError: im = Image.new("RGB", (640, 360), (90, 0, 0))
    W, H = im.size
    full = im.resize((480, 270), Image.LANCZOS)
    crop = im.crop((int(W * 0.4), int(H * 0.5), int(W * 0.6), H)).resize((216, 270), Image.LANCZOS)
    t = Image.new("RGB", (700, 292), (20, 20, 20))
    t.paste(full, (0, 22)); t.paste(crop, (484, 22))
    ImageDraw.Draw(t).text((4, 4), os.path.basename(n), fill=(255, 255, 255))
    tiles.append(t)
cols = 3
rows = (len(tiles) + cols - 1) // cols
sheet = Image.new("RGB", (cols * 704, max(rows, 1) * 296), (0, 0, 0))
for i, t in enumerate(tiles): sheet.paste(t, ((i % cols) * 704, (i // cols) * 296))
sheet.save(os.path.join(out, "sheet.png"))
print("wrote", os.path.join(out, "sheet.png"), len(tiles), "models")
EOF
