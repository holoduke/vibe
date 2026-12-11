#!/bin/bash
# bld.sh [<name>] [--tests] [--all] [--clean] [--list]      (docs/ARCHITECTURE.md "Build speed")
#
#   bld.sh                 the shared build: build\vibe.exe + its shaders. ONE at a time for everybody
#                          (lock build/trshot/.buildlock); closes the game copy that runs from build\.
#   bld.sh <name>          YOUR OWN build folder build_<name>\ (made on first use; shares the fetched
#                          dependencies, the compiler cache and the shader cache with every other folder).
#                          No queue behind other agents' builds, and nobody's build closes your test run:
#                          run it with `run.sh <shot> <frames> BUILD=<name>`.
#   --tests                also build the unit tests and RUN them (vibe_tests, vibe_anim_tests) - do this
#                          before a commit. Without it only the game is built; the tests are built anyway
#                          when a file under tests/ is newer than the test exe.
#                          (the QUICK run: the slow simulation tests of tools/dev/slow_tests.txt are skipped,
#                          20 s instead of 95; --tests=all runs every test - before a release.)
#   --tests=<tags>         build the tests but RUN only those categories, e.g. --tests=smoke or
#                          --tests=smoke,car (Catch2 tags [smoke] OR [car]; "anim" runs vibe_anim_tests).
#                          Use this while working on one subject. The FULL --tests run is for the
#                          shared build and a release, not for every change (owner, 2026-12-04).
#   --all                  every target (tools too), as before 2026-12-03.
#   --clean                delete that build folder first (--clean <name>; the shared one: not from here).
#   --list                 the build folders of this tree, their size and age. Nothing is built.
#
# Says honestly whether vibe.exe was linked: "linked now" / "nothing to link: vibe.exe is from HH:MM:SS".
cd "$(dirname "$0")/../.." || exit 1          # (the project root; the old path build/trshot/bld.sh forwards here)
mkdir -p build/trshot                           # (the work folder: locks, cfgs, pictures, logs - not tracked)
name=""; tests=0; all=0; clean=0
for a in "$@"; do
  case "$a" in
    --tests) tests=1 ;;
    --tests=*) tests=1; tags="${a#--tests=}" ;;
    --all) all=1 ;;
    --clean) clean=1 ;;
    --list)
      for d in build build_*/; do d=${d%/}; [ -f "$d/CMakeCache.txt" ] || continue
        echo "$(du -sh "$d" 2>/dev/null | cut -f1)	$d	vibe.exe: $(date -r "$d/vibe.exe" '+%m-%d %H:%M' 2>/dev/null || echo none)"; done
      echo "(delete one: bld.sh --clean <name>; the compiler cache: sccache --show-stats; the shader cache: \$LOCALAPPDATA/vibe_build_cache)"
      exit 0 ;;
    -*) echo "unknown switch $a"; exit 2 ;;
    *) name="$a" ;;
  esac
done
case "$name" in *[!A-Za-z0-9_]*) echo "a build name is letters, digits, _"; exit 2 ;; esac
dir=build; L=build/trshot/.buildlock; psname=""
if [ -n "$name" ]; then dir="build_$name"; L="build/trshot/.buildlock_$name"; psname="-Name $name"; fi
if [ $clean = 1 ]; then
  [ -z "$name" ] && { echo "--clean needs a name (the shared build\\ is cleaned with ./build.ps1 -Clean)"; exit 2; }
fi
waited=0
until mkdir "$L" 2>/dev/null; do
  # a lock older than 25 minutes is a dead builder's
  if [ -n "$(find "$L" -maxdepth 0 -mmin +25 2>/dev/null)" ]; then rmdir "$L" 2>/dev/null; continue; fi
  ping -n 11 127.0.0.1 > /dev/null; waited=$((waited+10))
done
trap 'rmdir "$L" 2>/dev/null' EXIT
export VIBE_BUILD_LOCK_HELD=1      # (build.ps1 takes this same lock when it is called on its own)
[ $waited -gt 0 ] && echo "(waited $waited s for another build of $dir)"
if [ $clean = 1 ]; then rm -rf "$dir"; echo "deleted $dir"; [ $tests = 0 ] && [ $all = 0 ] && exit 0; fi
log="$TEMP/vibe_build_$$.txt"
mark="$TEMP/vibe_mark_$$"; : > "$mark"
out=""
# The game copy that runs from THIS folder (only that one: another folder's exe is not in the way).
# let a test run that is under way finish (up to 5 minutes) instead of killing it: no new one can
# start while we hold the build lock (run.sh waits for it)
exe_w=$(cygpath -w "$PWD/$dir/vibe.exe")
running() { powershell -NoProfile -Command "@(Get-Process vibe -ErrorAction SilentlyContinue | Where-Object { \$_.Path -eq '$exe_w' }).Count" 2>/dev/null | tr -d '\r'; }
w=0
while [ $w -lt 300 ] && [ "$(running)" != "0" ]; do ping -n 11 127.0.0.1 > /dev/null; w=$((w+10)); done
[ $w -gt 0 ] && echo "(waited $w s for a running game copy)"
# What to build: the game alone (its shaders come with it); the tests when asked for, or when somebody is working on them.
targets="vibe"
if [ $tests = 0 ] && [ -f "$dir/tests/vibe_tests.exe" ] && [ -n "$(find tests -newer "$dir/tests/vibe_tests.exe" -type f 2>/dev/null | head -1)" ]; then tests=2; fi
[ $tests != 0 ] && targets="vibe,vibe_tests,vibe_anim_tests,vibe_server"
tgt="-Target $targets"; [ $all = 1 ] && tgt=""
for i in 1 2 3 4 5 6; do
  powershell -NoProfile -Command "Get-Process vibe -ErrorAction SilentlyContinue | Where-Object { \$_.Path -eq '$exe_w' } | ForEach-Object { \$_.CloseMainWindow() | Out-Null }" > /dev/null 2>&1
  if [ "$(running)" != "0" ]; then
    ping -n 5 127.0.0.1 > /dev/null
    powershell -NoProfile -Command "Get-Process vibe -ErrorAction SilentlyContinue | Where-Object { \$_.Path -eq '$exe_w' } | Stop-Process -Force" > /dev/null 2>&1
    ping -n 2 127.0.0.1 > /dev/null
  fi
  touch -c "$L"      # (-c: never make a FILE called .buildlock when the folder is gone - mkdir could then never take it)
  powershell -NoProfile -Command "try { .\build.ps1 -Config Release $psname $tgt *> \"$(cygpath -w "$log")\" } catch { }"
  # (a source FILE named error.cpp - a dependency has one - is not an error: its name is taken out before the check;
  #  a real error inside it still matches, "error.cpp(12): error C2065" keeps its "error C2065")
  out=$(tr -d '\0' < "$log" | sed -E 's#[^ ]*error\.(c|cc|cpp|cxx)(\.obj|\.o)?##g' | grep -E "error|FAILED|Permission denied" | head -20)
  if echo "$out" | grep -q "LNK1104\|Permission denied\|C1041\|C1083.*pdb"; then ping -n 10 127.0.0.1 > /dev/null; continue; fi
  [ -n "$out" ] && echo "$out"
  if [ -n "$out" ]; then echo "BUILD FAILED (try $i) - errors above"; rm -f "$mark"; exit 1; fi
  if [ $dir/vibe.exe -nt "$mark" ]; then echo "BUILD DONE (try $i), $dir/vibe.exe linked now"
  else echo "BUILD DONE (try $i), nothing to link: $dir/vibe.exe is from $(date -r $dir/vibe.exe '+%H:%M:%S')"; fi
  rm -f "$mark"
  if [ $tests = 0 ] && [ $all = 0 ]; then
    echo "(the unit tests were NOT built: $dir/tests/vibe_tests.exe is from $(date -r $dir/tests/vibe_tests.exe '+%m-%d %H:%M' 2>/dev/null || echo 'never') - bld.sh${name:+ $name} --tests builds and runs them)"
    exit 0
  fi
  [ $tests = 2 ] && echo "(files under tests/ changed: the tests were built too)"
  if [ $tests = 1 ]; then
    rc=0
    # --tests=<tags>: only those categories ([a],[b] = a OR b in Catch2); "anim" = the animation suite
    flt=""; runs="vibe_tests vibe_anim_tests"; quick=""
    # plain --tests: the QUICK run - the tests named in tools/dev/slow_tests.txt (whole simulations, over a
    # second each: 75 of the suite's 95 s) are skipped. --tests=all runs every test (a release).
    if [ -z "$tags" ]; then
      while IFS= read -r l; do case "$l" in \#*|"") continue ;; esac; quick="$quick~\"$l*\""; done < tools/dev/slow_tests.txt
      echo "(the quick run: the slow simulation tests are skipped - bld.sh --tests=all runs every test)"
    fi
    [ "$tags" = all ] && tags=""
    if [ -n "$tags" ]; then
      runs=""; anim=0
      for g in ${tags//,/ }; do
        if [ "$g" = anim ]; then anim=1; else flt="${flt:+$flt,}[$g]"; fi
      done
      [ -n "$flt" ] && runs="vibe_tests"
      [ $anim = 1 ] && runs="$runs vibe_anim_tests"
      echo "(only the categories $tags - the full run is for the shared build and a release)"
    fi
    for t in $runs; do
      if [ "$t" = vibe_tests ] && [ -n "$flt" ]; then
        r=$("$dir/tests/$t.exe" "$flt" 2>&1 | tail -3 | tr '\n' ' ')
      elif [ "$t" = vibe_tests ] && [ -n "$quick" ]; then
        r=$("$dir/tests/$t.exe" "$quick" 2>&1 | tail -3 | tr '\n' ' ')
      else
        r=$("$dir/tests/$t.exe" 2>&1 | tail -3 | tr '\n' ' ')
      fi
      echo "$t: $r"
      echo "$r" | grep -q "All tests passed" || rc=1
    done
    [ $rc = 0 ] && echo "TESTS PASSED" || { echo "TESTS FAILED (run $dir/tests/vibe_tests.exe for the list)"; exit 1; }
  fi
  exit 0
done
echo "$out"; echo "BUILD GAVE UP (locked files)"; rm -f "$mark"; exit 1
