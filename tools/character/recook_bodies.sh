#!/bin/bash
# recook_bodies.sh <out dir> [<who> ...]      (2026-12-10, agent clip; docs/ARCHITECTURE.md "Skin through clothes")
#
# The BODY files of the cast again - every identity's first outfit (make_mh_people.py --body-only) and every further
# outfit of mh_<who>.outfits (--outfit, with the game file it was last cooked with: the newest <raw root>/_made*/<outfit>/<who>.json)
# - after a change of the cook that touches only bodies (SKIN UNDER CLOTHES). Heads, hair, face shapes, rigs, the atlases
# and cast.txt are not written. Each cook runs THE CLIP RULE; a failing one is listed at the end (its files stay in
# <out>/_clip_stage) and the others go on.
#   RAW    the cast's exports (default C:/Users/gillis/dev/mh_raw)      TILES  the atlases' pieces (default $RAW/_tiles)
#   BLENDER the Blender exe
cd "$(dirname "$0")/../.." || exit 1
OUT=${1:?usage: recook_bodies.sh <out dir> [<who> ...]}; shift
RAW=${RAW:-C:/Users/gillis/dev/mh_raw}
TILES=${TILES:-$RAW/_tiles}
BLENDER=${BLENDER:-"C:/Program Files/Blender Foundation/Blender 5.3/blender.exe"}
whos=("$@")
[ ${#whos[@]} -eq 0 ] && whos=($(awk '$1=="mh"{print $3}' "$OUT/cast.txt"))
failed=()
for who in "${whos[@]}"; do
  raw=$(sed -n "s/.*\"$who\": *\"\([^\"]*\)\".*/\1/p" "$TILES/raw.json" | head -1)
  [ -z "$raw" ] && { echo "[bodies] $who: no export in $TILES/raw.json"; failed+=("$who"); continue; }
  t0=$(date +%s)
  "$BLENDER" -b --python-exit-code 9 --python tools/character/make_mh_people.py -- "$RAW/$raw" "$who" "$OUT" --tiles="$TILES" --body-only --no-face --no-pack > "$TEMP/bodies_$who.txt" 2>&1
  rc=$?
  echo "[bodies] $who: exit $rc ($(( $(date +%s) - t0 )) s) $(grep -o 'clip rule: [^(]*' "$TEMP/bodies_$who.txt" | sed 's/clip rule: //' | tr '\n' ' ')"
  [ $rc -ne 0 ] && { failed+=("$who"); grep -E "ERROR|Traceback|Error" "$TEMP/bodies_$who.txt" | head -5; }
  [ -f "$OUT/mh_$who.outfits" ] || continue
  for of in $(awk '$1=="outfit"{print $2}' "$OUT/mh_$who.outfits"); do
    game=$(ls -t "$RAW"/_made*/"$of"/"$who".json 2>/dev/null | head -1)
    [ -z "$game" ] && { echo "[bodies] $who@$of: no game file"; failed+=("$who@$of"); continue; }
    t0=$(date +%s)
    "$BLENDER" -b --python-exit-code 9 --python tools/character/make_mh_people.py -- "$RAW/$raw" "$who" "$OUT" --tiles="$TILES" --game="$game" --outfit="$of" --no-pack > "$TEMP/bodies_${who}_$of.txt" 2>&1
    rc=$?
    echo "[bodies] $who@$of: exit $rc ($(( $(date +%s) - t0 )) s, $game) $(grep -o 'clip rule: [^(]*' "$TEMP/bodies_${who}_$of.txt" | sed 's/clip rule: //' | tr '\n' ' ')"
    [ $rc -ne 0 ] && { failed+=("$who@$of"); grep -E "ERROR|Traceback|Error" "$TEMP/bodies_${who}_$of.txt" | head -5; }
  done
done
echo "[bodies] done; failed: ${failed[*]:-none}"
[ ${#failed[@]} -eq 0 ]
