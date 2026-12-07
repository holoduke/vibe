#!/bin/bash
# strips.sh <shot> <turn deg> <clip,clip,...> [VAR=val ...]  - picture strips of cooked action clips on the body
# One run (through tools/dev/run.sh, cfg build/trshot/<shot>.cfg): the body stands VIBE_BODY_FRONT (3.4 m) in front of
# the camera turned <turn> degrees (180 = facing it) and shows each clip as cooked at POSES (6) even moments, each held
# HOLD (30) frames after WARM (2500) frames of start-up (player_body.cpp, VIBE_BODY_CLIP). Pictures:
# build/trshot/<shot>_s<k>.png for k = 0 .. clips*POSES-2 and build/trshot/<shot>.png for the last; pose k of the
# list is clip k/POSES, moment k%POSES. A cooked set other than the game's: VIBE_ANIM_ASSET=<path.qanim> among the extras.
cd "$(dirname "$0")/../.." || exit 1
shot=$1; turn=$2; clips=$3; shift 3
POSES=${POSES:-6}; HOLD=${HOLD:-30}; WARM=${WARM:-2500}
n=$(( $(echo "$clips" | tr ',' '\n' | grep -c .) * POSES ))
from=$WARM; fr=$(( WARM + HOLD * (n - 1) + 100 ))
bash tools/dev/run.sh "$shot" "$fr" VIBE_SHOT_NO_HUD=1 VIBE_NO_NPC=1 VIBE_TEST_WEAPON=3 VIBE_BODY_FRONT=${FRONT:-3.4} VIBE_BODY_TURN=$turn \
    VIBE_BODY_CLIP="$clips" VIBE_BODY_CLIP_POSES=$POSES VIBE_BODY_CLIP_HOLD=$HOLD VIBE_BODY_CLIP_FROM=$from VIBE_SHOT_SEQ=$HOLD,$((n - 1)) "$@"
