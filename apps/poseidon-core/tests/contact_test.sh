#!/usr/bin/env bash
set -eu
core=$1
cli=$2
cd "$3"
rm -rf ./*.log rf state?
mkdir state1 state2
trap 'kill -9 $(jobs -p) 2>/dev/null || true; cat ./*.log' EXIT

ask() { ZENOH_CONFIG=$PWD/client$1.json5 "$cli" "${@:2}"; }
says() {
  for _ in $(seq 100); do
    if [ "$(grep -cx "$3" "$1.log")" -ge "$2" ]; then return; fi
    sleep 0.1
  done
  echo "$1 did not say $2 times: $3"
  exit 1
}

for robot in 1 2; do
  ZENOH_CONFIG=$PWD/$robot.json5 "$core" "$robot.yaml" >"$robot.log" 2>&1 &
  says $robot 1 "serving .*"
  ask $robot take
done
ask 2 start chase
says 2 1 "no contact"
ask 1 start scout
says 1 1 "contact 1 at 60.0002 5.0000, .*"
says 2 1 "contact 1 at 60.0002 5.0000, 0\.[0-9]* s old"
ask 1 stop
says 2 2 "no contact"
ask 2 state | tee /dev/stderr | grep -q "chase running"
