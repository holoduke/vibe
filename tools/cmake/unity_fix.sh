#!/bin/bash
# unity_fix.sh  - make the unity build (./build.ps1 -Unity -> build_unity\) compile again: builds, reads
# which source files the errors are in, adds them to tools/cmake/unity_alone.txt (compiled on their own
# from then on) and builds again, until it links or nothing new is found. Run it from Git Bash.
cd "$(dirname "$0")/../.." || exit 1
log="${TEMP:-/tmp}/vibe_unity_fix.txt"
for round in 1 2 3 4 5 6 7 8 9 10 11 12; do
  # (-k 0: every batch is tried, so one round finds all the clashes it can)
  powershell -NoProfile -Command "\$env:VIBE_NINJA_KEEP_GOING='1'; try { ./build.ps1 -Unity -Target vibe,vibe_tests,vibe_anim_tests,vibe_server *> '$(cygpath -w "$log")' } catch { }"
  errs=$(tr -d '\0' < "$log" | grep -E "error (C|LNK)[0-9]+|FAILED" | wc -l)
  if [ "$errs" = "0" ]; then echo "unity build: links (round $round); $(grep -c '^[^#]' tools/cmake/unity_alone.txt) file(s) compiled on their own"; exit 0; fi
  new=0
  for f in $(tr -d '\0' < "$log" | perl -ne 'next unless /error C\d+/; s{\\}{/}g; print "$1\n" if m{/((?:src|tests)/[\w/.-]+\.(?:cpp|inl))\(}' | sort -u); do
    # (an error inside an .inl: the .cpp that includes it)
    case "$f" in *.inl) f=$(grep -rl --include=*.cpp "$(basename "$f")" src | head -1); [ -n "$f" ] || continue ;; esac
    grep -q -x -F "$f" tools/cmake/unity_alone.txt || { echo "$f" >> tools/cmake/unity_alone.txt; echo "  on its own: $f"; new=$((new+1)); }
  done
  if [ $new = 0 ]; then
    # Errors that name only a header (a macro an earlier file of the batch left defined): every file of
    # the batches that failed goes on its own.
    for u in $(tr -d '\0' < "$log" | grep -o "CMakeFiles/[A-Za-z_]*\.dir/Unity/unity_[0-9]*_cxx\.cxx" | sort -u); do
      for f in $(grep -o '(src|tests)/[A-Za-z0-9_/.-]*\.cpp' -E "build_unity/$u" 2>/dev/null); do
        grep -q -x -F "$f" tools/cmake/unity_alone.txt || { echo "$f" >> tools/cmake/unity_alone.txt; echo "  on its own (its batch failed): $f"; new=$((new+1)); }
      done
    done
  fi
  if [ $new = 0 ]; then echo "unity build: $errs error line(s) that name no new file - see $log"; tr -d '\0' < "$log" | grep -E "error (C|LNK)[0-9]+" | head -5 | cut -c1-220; exit 1; fi
done
echo "unity build: still failing after 12 rounds"; exit 1
