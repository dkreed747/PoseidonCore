#!/usr/bin/env bash
set -eu
core=$1
cd "$2"
rm -f ./*.log
trap 'kill -9 $(jobs -p) 2>/dev/null || true; cat ./*.log' EXIT

serve() { ZENOH_CONFIG=$PWD/$1.json5 "$core" "$1.yaml" >"$2.log" 2>&1 & }
says() {
  for _ in $(seq 100); do
    if [ "$(grep -cx "link rf: $3" "$1.log")" -ge "$2" ]; then return; fi
    sleep 0.1
  done
  echo "$1 did not say $2 times: $3"
  exit 1
}
serve 1 first
first=$!
serve 2 second
second=$!
says first 1 'hears robot 2'
says second 1 'hears robot 1'
kill -9 "$second"
says first 1 'no longer hears robot 2'
serve 2 again
says again 1 'hears robot 1'
says first 2 'hears robot 2'
kill "$first"
wait "$first"
if grep -i fault first.log; then exit 1; fi
