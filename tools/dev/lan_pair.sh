#!/bin/bash
# lan_pair.sh <name> <shot_ms> [VAR=val for BOTH | H:VAR=val only the host | C:VAR=val only the client | C+<secs> the client starts that much later]
# THE ONE ALLOWED EXCEPTION to "one game copy": a host (VIBE_NET_ID=1) and a client (2) on this machine.
# It holds build/trshot/.runlock for the whole run (others queue) and waits while somebody builds.
# Both take their picture at the same moment of the SESSION's clock (VIBE_SHOT_AT_MS=<shot_ms>, counted
# from the host's start of the network) and end right after. cfg: build/trshot/<name>.cfg (the client's:
# <name>_c.cfg when there is one). Leaves <name>_h.png/.log and <name>_c.png/.log. VIBE_LOG_NET=1 is on.
cd "$(dirname "$0")/../.." || exit 1          # (the project root; the old path build/trshot/lan_pair.sh forwards here)
mkdir -p build/trshot                           # (the work folder: locks, cfgs, pictures, logs - not tracked)
n=$1; at=$2; shift; shift
he=(); ce=(); late=0; again=0
for a in "$@"; do
  case "$a" in
    H:*) he+=("${a#H:}");;
    C:*) ce+=("${a#C:}");;
    C+*) late=${a#C+};;
    R*) again=${a#R};;
    *) he+=("$a"); ce+=("$a");;
  esac
done
ccfg=build/trshot/$n.cfg; [ -f build/trshot/${n}_c.cfg ] && ccfg=build/trshot/${n}_c.cfg
R=build/trshot/.runlock
until mkdir "$R" 2>/dev/null; do
  if [ -n "$(find "$R" -maxdepth 0 -mmin +12 2>/dev/null)" ]; then rmdir "$R" 2>/dev/null; continue; fi
  ping -n 2 127.0.0.1 > /dev/null       # (two copies wait longest: it asks more often)
done
trap 'rmdir "$R" 2>/dev/null' EXIT
port=$((48200 + RANDOM % 400))
fr=$(( at / 1000 * 260 + 8000 ))         # (a cap only: the run ends at the picture)
for i in 1 2; do
  while [ -d build/trshot/.buildlock ]; do ping -n 6 127.0.0.1 > /dev/null; done
  touch "$R"
  rm -f build/trshot/${n}_h.png build/trshot/${n}_c.png build/trshot/${n}_h.log build/trshot/${n}_c.log
  env "${he[@]}" VIBE_TEST_NO_CLOSE=1 VIBE_NET=1 VIBE_NET_PORT=$port VIBE_NET_ID=1 VIBE_LOG_NET=1 VIBE_SHOT_AT_MS=$at VIBE_TEST_REALTIME=1 VIBE_CFG=build/trshot/$n.cfg VIBE_TEST_SIZE=960x540 VIBE_TEST_HOLD=1 build/vibe.exe --frames $fr --screenshot build/trshot/${n}_h.png --screenshot-after 9999999 --log build/trshot/${n}_h.log > /dev/null 2>&1 &
  hp=$!
  # (the client only when the host has its port: started together both may take the same one)
  for w in $(seq 1 80); do grep -aq "\[net\] started" build/trshot/${n}_h.log 2>/dev/null && break; kill -0 $hp 2>/dev/null || break; ping -n 3 127.0.0.1 > /dev/null; done
  if ! grep -aq "\[net\] started" build/trshot/${n}_h.log 2>/dev/null; then echo "the host did not come up (try $i)"; kill $hp 2>/dev/null; wait $hp; ping -n 20 127.0.0.1 > /dev/null; continue; fi
  [ "$late" != "0" ] && ping -n $((late+1)) 127.0.0.1 > /dev/null
  touch "$R"
  # (R<secs>: the client is first killed that long after it joined - no goodbye - and comes again with the same id;
  #  its first log is kept as <name>_c1.log)
  if [ "$again" != "0" ]; then
    env "${ce[@]}" VIBE_TEST_NO_CLOSE=1 VIBE_NET=1 VIBE_NET_PORT=$port VIBE_NET_ID=2 VIBE_LOG_NET=1 VIBE_TEST_REALTIME=1 VIBE_CFG=$ccfg VIBE_TEST_SIZE=960x540 VIBE_TEST_HOLD=1 build/vibe.exe --frames $fr --log build/trshot/${n}_c1.log > /dev/null 2>&1 &
    c1=$!
    for w in $(seq 1 60); do grep -aq "joined a host" build/trshot/${n}_c1.log 2>/dev/null && break; kill -0 $c1 2>/dev/null || break; ping -n 3 127.0.0.1 > /dev/null; done
    ping -n $((again+1)) 127.0.0.1 > /dev/null
    kill -9 $c1 2>/dev/null; wait $c1 2>/dev/null
    ping -n 3 127.0.0.1 > /dev/null
    touch "$R"
  fi
  env "${ce[@]}" VIBE_TEST_NO_CLOSE=1 VIBE_NET=1 VIBE_NET_PORT=$port VIBE_NET_ID=2 VIBE_LOG_NET=1 VIBE_SHOT_AT_MS=$at VIBE_TEST_REALTIME=1 VIBE_CFG=$ccfg VIBE_TEST_SIZE=960x540 VIBE_TEST_HOLD=1 build/vibe.exe --frames $fr --screenshot build/trshot/${n}_c.png --screenshot-after 9999999 --log build/trshot/${n}_c.log > /dev/null 2>&1 &
  cp=$!
  wait $cp; wait $hp
  [ -f build/trshot/${n}_h.png ] && [ -f build/trshot/${n}_c.png ] && exit 0
  ping -n 10 127.0.0.1 > /dev/null
done
echo "NO PICTURES"
