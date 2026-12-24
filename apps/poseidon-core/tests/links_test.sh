#!/usr/bin/env bash
set -eu
core=$1
cd "$2"
rm -rf ./*.log state?
mkdir -p state1/saving.new state2 state3
mkfifo state3/saving.new
trap 'kill -9 $(jobs -p) 2>/dev/null || true; cat ./*.log' EXIT

serve() { ZENOH_CONFIG=$PWD/$1.json5 "$core" "$1.yaml" >"$2.log" 2>&1 & }
says() {
  for _ in $(seq 100); do
    if [ "$(grep -cx "$3" "$1.log")" -ge "$2" ]; then return; fi
    sleep 0.1
  done
  echo "$1 did not say $2 times: $3"
  exit 1
}
counts() {
  for _ in $(seq 100); do
    if grep -qsx "$1" state2/starts; then return; fi
    sleep 0.1
  done
  echo "state2/starts is not $1: $(cat state2/starts)"
  exit 1
}
serve 1 first
first=$!
serve 2 second
second=$!
says first 1 'link rf: hears robot 2'
says second 1 'link rf: hears robot 1'
serve 3 third
says first 1 'robot 3 is reached through robot 2'
says third 1 'robot 1 is reached through robot 2'
counts 1
kill -9 "$second"
says first 1 'link rf: no longer hears robot 2'
says first 1 'robot 3 is out of reach'
serve 2 again
says again 1 'link rf: hears robot 1'
says first 2 'link rf: hears robot 2'
says first 1 'robot 2 has started again'
says first 2 'robot 3 is reached through robot 2'
counts 2
says first 1 "cannot write in the 'state' folder.*"
if ls state[13]/starts 2>/dev/null; then exit 1; fi
kill "$first"
wait "$first"
if grep -i fault first.log; then exit 1; fi
