#!/bin/bash
# animlab.sh <shot> [<scenarios>|all] [VAR=val ...]   - the animation lab's scenarios, unattended (docs/animation/animlab.md)
#
# Runs the game through tools/dev/run.sh (its lock: one game copy at a time) with VIBE_ANIMLAB=<scenarios>, captures on
# (two strips a scenario: from the side and over the shoulder, and the frames), the 60 Hz clock for the effects too.
# Writes build/trshot/<shot>.csv (a line a scenario), <shot>.log ("[animlab] result" lines), <shot>.png (the overlay with
# every result at the end), <shot>_<scenario>_{side,shoulder}.png (strips) and _NN.png frames. When ffmpeg is on the
# PATH (checked, never installed) each frame sequence also becomes <shot>_<scenario>_<view>.mp4 and .gif.
# Extras go to run.sh as they are: BUILD=<name> (your build folder), VIBE_ANIMLAB_CAPTURE=0 (no pictures) ...
cd "$(dirname "$0")/../.." || exit 1
shot=${1:-animlab}; list=${2:-all}
shift; [ $# -gt 0 ] && shift
mkdir -p build/trshot
cfg=build/trshot/$shot.cfg
[ -f "$cfg" ] || cp vibe_settings.cfg "$cfg" 2>/dev/null || cp vibe_settings.cfg.default "$cfg"
rm -f build/trshot/$shot.csv build/trshot/${shot}_*.png
bash tools/dev/run.sh "$shot" 16000 VIBE_ANIMLAB="$list" VIBE_ANIMLAB_OUT="build/trshot/$shot" VIBE_ANIMLAB_CAPTURE=1 VIBE_SHOT_CLOCK=1 "$@"
rc=$?
[ -f build/trshot/$shot.csv ] && column -s, -t < build/trshot/$shot.csv 2>/dev/null || cat build/trshot/$shot.csv 2>/dev/null
if command -v ffmpeg > /dev/null 2>&1; then
  for f in build/trshot/${shot}_*_00.png; do
    [ -f "$f" ] || continue
    b=${f%_00.png}
    ffmpeg -y -loglevel error -framerate 12 -i "${b}_%02d.png" -vf "scale=1280:-2" -pix_fmt yuv420p "$b.mp4"
    ffmpeg -y -loglevel error -framerate 12 -i "${b}_%02d.png" -vf "scale=640:-1:flags=lanczos,split[a][b];[a]palettegen[p];[b][p]paletteuse" "$b.gif"
  done
  echo "videos: build/trshot/${shot}_*.mp4 / .gif"
else
  echo "(no ffmpeg on the PATH: strips and frames only)"
fi
exit $rc
