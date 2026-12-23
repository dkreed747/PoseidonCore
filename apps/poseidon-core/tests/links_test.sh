#!/usr/bin/env bash
# Two Cores hear each other over a link. The second is killed, and starts again. The first has
# nothing to say about it, and flies on. Usage: links_test.sh <poseidon-core> <folder of 1.yaml...>
set -eu
core=$1
cd "$2"
rm -f ./*.log
trap 'kill -9 $(jobs -p) 2>/dev/null || true; cat ./*.log' EXIT

serve() { ZENOH_CONFIG=$PWD/$1.json5 "$core" "$1.yaml" >"$2.log" 2>&1 & }
hears() {  # <log> <robot>, within ten seconds
  for _ in $(seq 100); do
    if grep -qx "link rf: hears robot $2" "$1.log"; then return; fi
    sleep 0.1
  done
  echo "$1 never heard robot $2"
  exit 1
}
serve 1 first
first=$!
serve 2 second
second=$!
hears first 2
hears second 1
kill -9 "$second"
sleep 1
serve 2 again
hears again 1
kill "$first"
wait "$first" # it ends as it should: exit code 0
if grep -i fault first.log; then exit 1; fi
