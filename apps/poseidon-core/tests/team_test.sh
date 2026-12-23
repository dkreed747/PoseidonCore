#!/usr/bin/env bash
set -eu
core=$1
cli=$2
cd "$3"
rm -rf ./*.log rf cut state?
mkdir state1 state2
trap 'kill -9 $(jobs -p) 2>/dev/null || true; cat ./*.log' EXIT

serve() { ZENOH_CONFIG=$PWD/$1.json5 "$core" "$1.yaml" >"$1.log" 2>&1 & }
ask() { ZENOH_CONFIG=$PWD/client$1.json5 "$cli" "${@:2}"; }
says() {
  for _ in $(seq 100); do
    if [ "$(grep -cx "$3" "$1.log")" -ge "$2" ]; then return; fi
    sleep 0.1
  done
  echo "$1 did not say $2 times: $3"
  exit 1
}

serve 1
first=$!
serve 2
says 1 1 "serving .*"
says 2 1 "serving .*"
for robot in 1 2; do
  ask $robot watch >"watch$robot.log" 2>&1 &
  says "watch$robot" 1 "idle, .* faults"
done
ask 1 take
ask 2 take
ask 2 start chase
says 2 1 "valve 2"
says 2 1 "robot 1 is auv1"
says 2 1 "peers: auv1 in reach, not running, held by 1 station-1"
says 2 1 "no robot has the role 'scout'. Heard so far: auv1 (no role)"
ask 1 start scout
says 2 1 "robot 1 is auv1, with the role scout"
says 2 1 "valve 7"
says 2 1 "peers: auv1 the scout in reach, running, held by 1 station-1"

cuts=0
if [ -d rf ]; then
  cuts=1
  mv rf cut
  says 2 2 "valve 2"
  ask 2 state | tee /dev/stderr | grep -q "chase running"
  says 2 1 "peers: auv1 the scout out of reach, running, held by 1 station-1"
  mv cut rf
  says 2 2 "valve 7"
  says 2 2 "peers: auv1 the scout in reach, running, held by 1 station-1"
fi

ask 1 stop
says 2 2 "robot 1 is auv1"
says 2 2 "peers: auv1 in reach, not running, held by 1 station-1"
says 2 $((cuts + 2)) "valve 2"
ask 2 state | tee /dev/stderr | grep -q "chase running"

lost=$(grep -c "no longer hears robot 1" 2.log || true)
ask 1 start hush
says 2 1 "peers: auv1 in reach, running, held by 1 station-1, silent"
sleep 4
grep "^peers" 2.log | tail -n 1 | grep -x "peers: auv1 in reach, running, held by 1 station-1, silent"
[ "$(grep -c "no longer hears robot 1" 2.log || true)" -eq "$lost" ]
ask 1 stop
says 2 3 "peers: auv1 in reach, not running, held by 1 station-1"
says 2 1 "robot 1 speaks again"
ask 1 start flop
says 2 2 "peers: auv1 in reach, running, held by 1 station-1, silent"
says 2 1 "peers: auv1 in reach, recovering, held by 1 station-1"
ask 1 stop

ask 1 pass lead
says 2 1 "peers: auv1 in reach, not running, held by 4 lead"
POSEIDON_AS=lead ask 1 release
says 2 1 "peers: auv1 in reach, not running, held by nobody"
ask 2 stop
says watch1 1 "mission scout stopped.*"
says watch2 1 "mission chase stopped.*"
if grep "^fault" watch?.log | grep -vE ": the tick overran its period: |, or not in time\. "; then exit 1; fi
if grep -E "auv|robot|link|rf" trees/chase.yaml; then exit 1; fi

ask 1 take
ask 1 start hush
says 2 3 "peers: auv1 in reach, running, held by 1 station-1, silent"
spoke=$(grep -c "robot 1 speaks again" 2.log)
kill -9 "$first"
wait "$first" || true
mv quiet_fallback.yaml fallback.yaml
serve 1
says 2 1 "robot 1 has started again"
says 1 1 "goes silent for .*"
[ "$(grep -c "robot 1 speaks again" 2.log)" -eq "$spoke" ]
