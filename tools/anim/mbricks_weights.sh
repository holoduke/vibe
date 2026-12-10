#!/bin/bash
# mbricks_weights.sh [<build folder>]  - NVIDIA's MotionBricks SOMA weights into assets/mbricks (git-ignored, 0.72 GB)
#
# Downloads the SafeTensors checkpoint from Hugging Face (nvidia/MotionBricks, no sign-in) at the revision the port
# pins, with sizes and SHA-256 checked (motion-bricks.cpp's reference/fetch_soma.py), and converts it to the GGUF bundle
# the game loads (its scripts/convert_soma_to_gguf.py). Python: a private venv made by uv (numpy + safetensors) in
# $LOCALAPPDATA/vibe_mbricks_venv; the port's sources come from the build folder's FetchContent copy
# (<build>/_deps/motionbricks_cpp-src - configure a build first). Downloads go to $LOCALAPPDATA/vibe_mbricks_dl.
# Run from anywhere; writes assets/mbricks/{pose,root,vq-decoder,support}.gguf, manifest.json, the licence and NOTICE.
set -e
REPO=$(cd "$(dirname "$0")/../.." && pwd)
BLD=${1:-build}
SRC="$REPO/$BLD/_deps/motionbricks_cpp-src"
[ -f "$SRC/reference/fetch_soma.py" ] || { echo "no $SRC - configure that build first (cmake fetches the port)"; exit 1; }
UV=$(command -v uv || echo /c/Users/gillis/dev/tools/uv/uv.exe)
[ -x "$UV" ] || { echo "uv not found (https://docs.astral.sh/uv/)"; exit 1; }
LAD=${LOCALAPPDATA:-$HOME/.cache}
VENV="$LAD/vibe_mbricks_venv"; DL="$LAD/vibe_mbricks_dl"; OUT="$REPO/assets/mbricks"
[ -x "$VENV/Scripts/python.exe" ] || "$UV" venv --python 3.12 "$VENV"
"$UV" pip install --python "$VENV/Scripts/python.exe" numpy safetensors
PY="$VENV/Scripts/python.exe"
# (isolated mode: the port's scripts import each other, so their folders are put on the path explicitly)
run() { "$PY" -I -c "import runpy,sys; s=sys.argv[1]; sys.path[:0]=[sys.argv[2]+'/scripts', sys.argv[2]+'/reference']; sys.argv=sys.argv[1:2]+sys.argv[3:]; runpy.run_path(s, run_name='__main__')" "$@"; }
run "$SRC/reference/fetch_soma.py" "$SRC" --output "$DL"
mkdir -p "$OUT"
run "$SRC/scripts/convert_soma_to_gguf.py" "$SRC" --reference "$DL" --output "$OUT"
cp "$REPO/third_party/motionbricks_cpp/NVIDIA_Open_Model_Agreement.txt" "$OUT/"
cat > "$OUT/NOTICE.txt" <<'EOF'
NVIDIA MotionBricks (SOMA) weights, converted to GGUF by motion-bricks.cpp's convert_soma_to_gguf.py.
Licensed by NVIDIA Corporation under the NVIDIA Open Model Agreement.
Source: https://huggingface.co/nvidia/MotionBricks (the licence text: NVIDIA_Open_Model_Agreement.txt beside this file)
EOF
ls -la "$OUT"
