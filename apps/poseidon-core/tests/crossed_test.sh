#!/usr/bin/env bash
set -eu
core=$1
cd "$2"
rm -rf ./*.log state? rf sound far
mkdir state1 state2 state3
trap 'kill -9 $(jobs -p) 2>/dev/null || true; cat ./*.log' EXIT

says() {
  for _ in $(seq 100); do
    if grep -qx "$2" "$1.log"; then return; fi
    sleep 0.1
  done
  echo "$1 did not say: $2"
  exit 1
}
for robot in 1 2 3; do
  ZENOH_CONFIG=$PWD/$robot.json5 "$core" "$robot.yaml" >"$robot.log" 2>&1 &
done
says 1 'link sound: hears robot 2'
says 2 'link rf: hears robot 1'
says 1 'robot 2 is reached directly'
says 2 'robot 1 is reached directly'
says 1 'robot 3 is reached through robot 2'
says 3 'robot 1 is reached through robot 2'
if grep 'link rf: hears' 1.log || grep 'link sound: hears' 2.log; then exit 1; fi
