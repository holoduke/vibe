#!/bin/bash
# A CONSISTENT copy of the game on the second machine (the AMD test PC), 2026-12-04.
#
#   tools/deploy/second_pc.sh [<build folder name>] [--host <ip>] [--stop] [--fresh-cache]
#
# Why a script: on 2026-12-03 the copy there was made by hand while a build ran here - an exe of one
# moment with compiled shaders of another (the scene block had grown in between) and assets of a
# third. The owner saw "no road, just dirt", holes and grass in the air round the service station, cars
# jumping at the bridge. One finished build goes over as a whole:
#   - waits while that build folder is being built (build/trshot/.buildlock[_<name>]);
#   - refuses when the game runs there (--stop: closes it first; ask the owner before using it);
#   - the exe, its DLLs and its shaders folder, mirrored (a shader that is gone here is gone there);
#   - assets/, mirrored;
#   - reads back and compares what it wrote (count and bytes of the shaders, the exe's bytes);
#   - writes deploy_stamp.txt there (commit, time, build folder).
# The cache there is that machine's own. --fresh-cache: empties cache/regions and the baked ground there
# (ground stored by earlier versions - bomb holes of old sessions were written into it until 2026-12-04).
# The exe itself refuses a shaders folder that is not its own (engine/spirv_layout.h): a half copy says so
# in words at start-up.
# <build folder name>: "" or "build" = build\ ; "fix1" = build_fix1\ (it goes to build\ over there).
set -e
NAME=""; HOST=192.168.2.74; STOP=0; FRESH=0
while [ $# -gt 0 ]; do
  case "$1" in
    --host) HOST="$2"; shift 2 ;;
    --stop) STOP=1; shift ;;
    --fresh-cache) FRESH=1; shift ;;
    *) NAME="$1"; shift ;;
  esac
done
REPO=$(cd "$(dirname "$0")/../.." && pwd)
cd "$REPO"
SRC=build; LOCK=build/trshot/.buildlock
if [ -n "$NAME" ] && [ "$NAME" != build ]; then SRC="build_$NAME"; LOCK="build/trshot/.buildlock_$NAME"; fi
[ -x "$SRC/vibe.exe" ] || { echo "no $SRC/vibe.exe - build first"; exit 1; }
# (a build made without the upscaler SDK - a worktree whose external/ submodules are empty - has no FSR at all:
#  the AMD machine then shows the render-size picture enlarged by plain filtering, "very blocky", 2026-12-06)
[ -f "$SRC/amd_fidelityfx_loader_vk.dll" ] && [ -f "$SRC/amd_fidelityfx_upscaler_vk.dll" ] || { echo "$SRC has no FSR DLLs: built without external/FidelityFX-SDK (git submodule update --init) - not copied"; exit 1; }
[ -f "$SRC/shaders/layout_probe.comp.spv" ] || { echo "$SRC/shaders has no layout_probe.comp.spv - build first (bld.sh)"; exit 1; }
DST="//$HOST/C\$/Users/gillis/dev/quake-like"
DSTW="\\\\$HOST\\C\$\\Users\\gillis\\dev\\quake-like"
# (reachable = its share answers. Not ping: that machine drops ICMP while the share works - 2026-12-06.)
[ -d "$DST" ] || { echo "$DST is not reachable: the machine is off or asleep, or the share is closed"; exit 3; }
if MSYS_NO_PATHCONV=1 tasklist /S "$HOST" /FI "IMAGENAME eq vibe.exe" 2>/dev/null | grep -qi "vibe.exe"; then
  if [ "$STOP" = 1 ]; then MSYS_NO_PATHCONV=1 taskkill /S "$HOST" /IM vibe.exe /F; ping -n 3 127.0.0.1 > /dev/null
  else echo "the game runs on $HOST - not touched (--stop closes it; ask first)"; exit 4; fi
fi
while [ -d "$LOCK" ]; do echo "waiting for the build of $SRC ..."; ping -n 6 127.0.0.1 > /dev/null; done
# (held while copying: nobody builds this folder under the copy)
mkdir "$LOCK" 2>/dev/null || { echo "somebody took the build lock - try again"; exit 5; }
trap 'rmdir "$LOCK" 2>/dev/null' EXIT
rc() { local r=0; MSYS_NO_PATHCONV=1 robocopy "$@" /NFL /NDL /NJH /NP /R:2 /W:2 > /tmp/second_pc_robo.txt 2>&1 || r=$?; [ $r -lt 8 ] || { cat /tmp/second_pc_robo.txt; echo "robocopy failed ($r)"; exit 6; }; }
SRCW=$(cygpath -w "$REPO/$SRC")
echo "exe, DLLs ..."
rc "$SRCW" "$DSTW\\build" vibe.exe "*.dll"
echo "shaders (mirrored) ..."
rc "$SRCW\\shaders" "$DSTW\\build\\shaders" "*.spv" hot_manifest.txt /MIR
echo "assets (mirrored) ..."
rc "$(cygpath -w "$REPO/assets")" "$DSTW\\assets" /MIR
# read back
n_here=$(ls "$SRC/shaders"/*.spv | wc -l); n_there=$(ls "$DST/build/shaders"/*.spv | wc -l)
b_here=$(cat "$SRC/shaders"/*.spv | wc -c); b_there=$(cat "$DST/build/shaders"/*.spv | wc -c)
[ "$n_here" = "$n_there" ] && [ "$b_here" = "$b_there" ] || { echo "SHADERS DIFFER after the copy: $n_here files / $b_here bytes here, $n_there / $b_there there"; exit 7; }
cmp -s "$SRC/vibe.exe" "$DST/build/vibe.exe" || { echo "THE EXE DIFFERS after the copy"; exit 7; }
if [ "$FRESH" = 1 ]; then
  rm -f "$DST"/cache/regions/* 2>/dev/null || true
  rm -f "$DST"/cache/ground_bake* "$DST"/cache/terrain_bake* 2>/dev/null || true
  echo "cache/regions there emptied"
fi
{ echo "commit $(git rev-parse --short HEAD)"; echo "from $SRC on $(hostname)"; echo "at $(date '+%Y-%m-%d %H:%M:%S')"; echo "shaders $n_here files, $b_here bytes"; } > "$DST/deploy_stamp.txt"
echo "done: $SRC -> $HOST ($n_here shaders, exe $(stat -c %s "$SRC/vibe.exe") bytes); stamp in deploy_stamp.txt"
