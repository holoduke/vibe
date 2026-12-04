#!/bin/bash
# joins.sh <tag> [<only> [<lights> [<views>]]] [VAR=val ...]  - THE ROAD JOINS, MEASURED (docs/ARCHITECTURE.md "Road joins, fifth look").
#
# For every join of the road network (engine/road_joins.h: each junction record, side road, ramp end, deck end)
# the game takes pictures 3 m and 8 m from the seam at eye height looking across and along it and from 22 m
# above, in four lights - noon, a low sun, night with a car's dipped beam, wet - and measures the picture's
# colour in a patch 1 m either side of the seam (vk_engine/places/join_shots.cpp, VIBE_JOIN_SHOTS).
#   <tag>     the run's name: pictures build/trshot/<tag>_<join>_<light>_<view>.png, the table
#             build/trshot/<tag>_table.md, contact sheets build/trshot/<tag>_sheet_<join>_<x3|l3|far>.png
#   <only>    joins whose name holds one of these (a,b,c); "" or "all": every join
#   <lights>  default "noon low night wet"       <views>  digits of x3 x8 l3 l8 top, default 01234
#   VAR=val   more for the game (BUILD=<agent>: that build folder's exe; a VIBE_* switch to compare with)
# One game copy at a time (run.sh's lock); a full pass is four runs of a few minutes each.
# Needs build/trshot/jam2.cfg (any settings file of a test run: the place and the hour are set by the game).
cd "$(dirname "$0")/../.." || exit 1
tag=$1; only=$2; lights=${3:-noon low night wet}; views=${4:-01234}
[ -n "$tag" ] || { echo "joins.sh <tag> [<only> [<lights> [<views>]]] [VAR=val ...]"; exit 1; }
shift; [ $# -gt 0 ] && shift; [ $# -gt 0 ] && shift; [ $# -gt 0 ] && shift
[ "$only" = all ] && only=""
[ -f build/trshot/jam2.cfg ] || { echo "no build/trshot/jam2.cfg"; exit 1; }
logs=""
for l in $lights; do
  n=${tag}_$l
  cp build/trshot/jam2.cfg build/trshot/$n.cfg
  bash tools/dev/run.sh $n 400000 "VIBE_JOIN_SHOTS=$l:$tag:$only:$views" VIBE_NO_NPC=1 VIBE_SHOT_NO_HUD=1 VIBE_SHOT_NO_BODY=1 "$@"
  grep -c "\[join\] shot" build/trshot/$n.log | sed "s/^/$l: pictures /"
  logs="$logs build/trshot/$n.log"
done
perl tools/dev/joins.pl $logs > build/trshot/${tag}_table.md
cat build/trshot/${tag}_table.md
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev/joins_sheet.ps1 $tag $logs > /dev/null 2>&1
echo "table: build/trshot/${tag}_table.md   sheets: build/trshot/${tag}_sheet_<join>_<x3|l3|far>.png"
