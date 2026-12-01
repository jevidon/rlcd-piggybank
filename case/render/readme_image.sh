#!/bin/sh
# Render the assembled Truffle pig, showing the firmware's real Balance face, into
# docs/images/case-truffle.png (1600 x 1200) for the README.
#
# The screen picture comes from `tests/host/run.sh render` (about a minute), or set
# FACE to a 400 x 300 PNG to skip that.
# Needs: nurb (its Python has build123d), Google Chrome, and a network fetch of
# three.js r128 from cdnjs the first time. Work files go in a temp directory.
# usage: case/render/readme_image.sh [query]   e.g. "yaw=-26&pitch=10"
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
CASE=$(dirname "$HERE")
REPO=$(dirname "$CASE")
PY=${NURB_PYTHON:-$(head -1 "$(command -v nurb)" | sed 's/^#!//')}
CHROME=${CHROME:-"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"}
QUERY=${1:-"yaw=-26&pitch=10&fill=0.74&coin=%23747980"}
OUT=${OUT:-$REPO/docs/images/case-truffle.png}
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$WORK/mesh"
# the screen shows the firmware's own Balance face in NZD, drawn by the host renderer
if [ -z "$FACE" ]; then
  (cd "$REPO" && tests/host/run.sh render "$WORK/faces" >/dev/null)
  FACE=$WORK/faces/v040/pair-nzd-same-balance-landscape.png
fi
(cd "$CASE" && "$PY" -I "$HERE/export_parts.py" . "$WORK/mesh" >/dev/null)
"$PY" -I "$HERE/prep_meshes.py" "$WORK/mesh" "$WORK/meshes.js" front_half,back_half,KEY_coin,snout,tail,eye,base >/dev/null
printf 'window.FACE_PNG = "data:image/png;base64,%s";\n' "$(base64 < "$FACE" | tr -d '\n')" > "$WORK/face.js"
cp "$HERE/render.html" "$WORK/"
curl -sSf -o "$WORK/three.min.js" https://cdnjs.cloudflare.com/ajax/libs/three.js/r128/three.min.js
"$CHROME" --headless=new --enable-unsafe-swiftshader --use-angle=swiftshader --hide-scrollbars \
  --allow-file-access-from-files --force-device-scale-factor=2 --virtual-time-budget=15000 \
  --window-size=1600,1200 --screenshot="$WORK/raw.png" "file://$WORK/render.html?$QUERY&nocontact=1" 2>/dev/null
"$PY" -I -c "
from PIL import Image; import sys
Image.open(sys.argv[1]).convert('RGB').resize((1600, 1200), Image.LANCZOS).save(sys.argv[2], optimize=True)
" "$WORK/raw.png" "$OUT"
echo "wrote $OUT"
