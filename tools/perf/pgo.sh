#!/bin/bash
# A ship build optimised by a recorded play session (profile-guided optimisation, MSVC).
#
#   tools/perf/pgo.sh            all three steps
#   tools/perf/pgo.sh plain      only the plain ship build (whole-program optimisation, no profile)
#
#   1. build_ship/vibe.exe is linked instrumented (build.ps1 -Ship -Pgo instrument);
#   2. it plays three scripted scenes from the test hooks - the traffic junction from above, a drive
#      over the home ground at 16 m/s, the forest - and leaves build_ship/vibe!<n>.pgc;
#   3. it is linked again, optimised by those counts (build.ps1 -Ship -Pgo use).
# The result is build_ship/vibe.exe; tools/release/stage.sh takes it from there.
#
# What it gave when measured (2026-12-03) is in docs/ARCHITECTURE.md "Build setup". Run it for a
# release, not for daily work: step 1 and 3 are whole-program links of several minutes each, and the
# instrumented game runs at a fraction of its speed.
# The scenes use a COPY of vibe_settings.cfg (time, weather and season pinned); nothing in the tree changes.
set -u
cd "$(dirname "$0")/../.." || exit 1
B=build_ship
ps() { powershell -NoProfile -ExecutionPolicy Bypass -Command "try { ./build.ps1 $* *> \"\$env:TEMP\\vibe_pgo_build.txt\"; exit 0 } catch { exit 1 }"; }
fail() { tr -d '\0' < "$TEMP/vibe_pgo_build.txt" | grep -E "error|FAILED" | head -20; echo "pgo.sh: $1"; exit 1; }

if [ "${1:-}" = "plain" ]; then
    ps -Ship -Target vibe,vibe_texpack,vibe_meshpack || fail "the ship build failed"
    echo "plain ship build: $B/vibe.exe"; exit 0
fi

echo "[1/3] instrumented ship build"
ps -Ship -Pgo instrument -Target vibe || fail "the instrumented build failed"
rm -f $B/*.pgc
# the profile run-time (pgort140.dll) lives with the compiler
PGORT=$(ls -d "/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC"/*/bin/Hostx64/x64 2>/dev/null | sort -V | tail -1)
[ -f "$PGORT/pgort140.dll" ] || { echo "pgort140.dll not found under the MSVC tools"; exit 1; }
export PATH="$PGORT:$PATH"

echo "[2/3] recording three scenes"
O=$B/pgo; mkdir -p $O
# One test copy of the game on the machine: the same lock build/trshot/run.sh queues on (when that
# folder exists), and no game while somebody builds the shared folder.
R=build/trshot/.runlock
if [ -d build/trshot ]; then
    until mkdir "$R" 2>/dev/null; do
        if [ -n "$(find "$R" -maxdepth 0 -mmin +12 2>/dev/null)" ]; then rmdir "$R" 2>/dev/null; continue; fi
        ping -n 6 127.0.0.1 > /dev/null
    done
    trap 'rmdir "$R" 2>/dev/null' EXIT
fi
scene() {   # name frames "key=value ..." [VAR=val ...]
    local name=$1 frames=$2 kv=$3; shift 3
    cp vibe_settings.cfg "$O/$name.cfg"
    for s in time_of_day=14 weather_preset=0 season=1 $kv; do
        local k="${s%%=*}" v="${s#*=}"
        grep -v "^$k = " "$O/$name.cfg" > "$O/$name.tmp"; echo "$k = $v" >> "$O/$name.tmp"; mv "$O/$name.tmp" "$O/$name.cfg"
    done
    while [ -d build/trshot/.buildlock ]; do ping -n 6 127.0.0.1 > /dev/null; done
    touch -c "$R"
    env "$@" VIBE_CFG="$(cygpath -w "$O/$name.cfg")" VIBE_NO_NET=1 VIBE_TEST_SIZE=1280x720 VIBE_TEST_HOLD=1 \
        $B/vibe.exe --frames "$frames" --log "$(cygpath -w "$O/$name.log")" > /dev/null 2>&1
    echo "   $name: $(grep -c 'gpu-passes' "$O/$name.log" 2>/dev/null) s of play recorded"
}
scene junction 1500 "player_pos_x=1962 player_pos_y=84 player_pos_z=4122 player_yaw=-0.72 player_pitch=-0.55"
scene drive    2400 "player_pos_x=26.6 player_pos_y=24 player_pos_z=123.8 player_yaw=1.2 player_pitch=-0.1" VIBE_TEST_DOLLY=14,0,6 VIBE_TEST_DOLLY_GROUND=1.7
scene forest   1200 "player_pos_x=139.4 player_pos_z=-3.2 player_yaw=0 player_pitch=-0.05" VIBE_TEST_GROUND=1
rmdir "$R" 2>/dev/null; trap - EXIT
ls $B/*.pgc > /dev/null 2>&1 || { echo "no profile was written ($B/*.pgc) - did the game start?"; exit 1; }

echo "[3/3] optimised ship build"
ps -Ship -Pgo use -Target vibe,vibe_texpack,vibe_meshpack || fail "the optimised build failed"
tr -d '\0' < "$TEMP/vibe_pgo_build.txt" | grep -E "profiled functions|of total profile data|PGO" | head -5
echo "done: $B/vibe.exe (optimised by the profile)"
