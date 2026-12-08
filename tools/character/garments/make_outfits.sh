#!/bin/bash
# The made garments' test wardrobe (agent cloth1, 2026-12-08; docs/ARCHITECTURE.md "Made garments"): four garments sewn and
# draped on three of the cast, cooked as extra identities (<who>_shirt, <who>_dress, <who>_waiter) beside the cast's own.
#   bash tools/character/garments/make_outfits.sh sew    the garments, one .blend a garment a body (about a minute each)
#   bash tools/character/garments/make_outfits.sh cook   the identities into $OUT, then the atlases
# RAW   the cast's exports (C:/Users/gillis/dev/mh_raw)        MADE  where the draped garments go
# OUT   the cooked folder (a COPY of assets/people_mh)         TILES the atlases' pieces (a COPY of $RAW/_tiles: a trial cook
#                                                                    must not move the cast's own wardrobe)
cd "$(dirname "$0")/../../.." || exit 1
B="${BLENDER:-C:/Program Files/Blender Foundation/Blender 5.3/blender.exe}"
RAW="${RAW:-C:/Users/gillis/dev/mh_raw}"; MADE="${MADE:-C:/Users/gillis/dev/mh_raw/_made}"
OUT="${OUT:-assets/people_mh}"; TILES="${TILES:-$RAW/_tiles}"
G=tools/character/garments
PEOPLE="${PEOPLE:-mateo:c_mateo jorge:c_jorge zuri:c_zuri}"
mkdir -p "$MADE"
sew() { "$B" -b --python $G/sew.py -- $G/patterns/$1.json "$RAW/$2" "$MADE" --preview ${3:+--over $3} 2>&1 | grep -E "SEAM|Error|Traceback|assert|in all"; }
if [ "$1" = sew ]; then
  for p in $PEOPLE; do n=${p#*:}
    sew linen_shorts $n
    sew beach_shirt $n "$MADE/linen_shorts_$n.blend"
    sew sundress $n
    sew waiter_apron $n "$MADE/beach_shirt_$n.blend,$MADE/linen_shorts_$n.blend"
  done
fi
made() { echo "{\"blend\": \"$MADE/$1_$2.blend\", \"tile\": \"$MADE/$1\", \"kind\": \"$3\"${4:+, \"palette\": \"$4\"}}"; }
if [ "$1" = cook ]; then
  for p in $PEOPLE; do w=${p%:*}; n=${p#*:}
    base=$(tr -d '\n' < "$RAW/$n/game.json" | sed 's/}[[:space:]]*$//')
    common='"keep": ["_shs_", "shoes"], "under_out": {"mi_body": 0.03, "linen_shorts": 0.02, "beach_shirt": 0.03}'
    shirt="$(made beach_shirt $n own), $(made linen_shorts $n bottom linen)"
    echo "$base, $common, \"made\": [$shirt], \"under\": {\"mi_body\": [\"made_\", \"_shs_\", \"shoes\"], \"linen_shorts\": [\"beach_shirt\"]}}" > "$MADE/${w}_shirt.json"
    echo "$base, $common, \"made\": [$(made sundress $n top sundress)], \"under\": {\"mi_body\": [\"made_\", \"_shs_\", \"shoes\"]}}" > "$MADE/${w}_dress.json"
    echo "$base, $common, \"made\": [$shirt, $(made waiter_apron $n third apron)], \"under\": {\"mi_body\": [\"made_\", \"_shs_\", \"shoes\"], \"beach_shirt\": [\"waiter_apron\"], \"linen_shorts\": [\"beach_shirt\", \"waiter_apron\"]}}" > "$MADE/${w}_waiter.json"
    for o in shirt dress waiter; do
      "$B" -b --python tools/character/make_mh_people.py -- "$RAW/$n" ${w}_$o "$OUT" --no-pack --tiles="$TILES" --game="$MADE/${w}_$o.json" 2>&1 | grep -E "OUTFIT|ERROR|Error|Traceback|whole body|made garment|covered|done"
    done
  done
  "$B" -b --python tools/character/make_mh_people.py -- --pack "$RAW" "$OUT" --tiles="$TILES" 2>&1 | grep -E "pack|Error|Traceback"
fi
