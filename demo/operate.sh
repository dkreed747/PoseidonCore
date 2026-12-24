#!/bin/sh
# Follows the operator page of the docs site: saves a mission, flies it, changes it in flight, stops
# it, and kills the Core under it. The site shows the marked parts, and CI runs the file.
set -eux
cd "$(dirname "$0")/.."

trap 'docker compose -f "$POSEIDON/deploy/compose.yaml" down' EXIT
# docs: serve
export POSEIDON="$PWD"  # the clone. Set it again in a new terminal
docker compose -f "$POSEIDON/deploy/compose.yaml" up --build --detach poseidon-core
# docs: end serve

# docs: poseidon
poseidon() { docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm -T poseidon "$@"; }
# docs: end poseidon

# docs: cores
poseidon cores
# docs: end cores

# docs: take
poseidon take
# docs: end take

# docs: folder
mkdir "$POSEIDON/../my-missions"
cd "$POSEIDON/../my-missions"
cp "$POSEIDON/demo/guide/first.yaml" .
# docs: end folder
trap 'docker compose -f "$POSEIDON/deploy/compose.yaml" down
  rm -rf "$POSEIDON/../my-missions"' EXIT

# docs: save
poseidon save /dev/stdin < first.yaml | tee saved.txt
# docs: end save

if
# docs: refused
poseidon save /dev/stdin < "$POSEIDON/demo/guide/refused.yaml"
# docs: end refused
then exit 1; fi 2> refusal.txt
cat refusal.txt
grep "node 4 (LocalMoveToWaypoint): no port 'dept', only: target, yaw, radius, speed, depth, and" refusal.txt

# What the reader changes in an editor.
change() { sed "$1" first.yaml > changed.yaml && mv changed.yaml first.yaml; }
change 's/speed: 1.5/speed: 1/'
# docs: again
poseidon save /dev/stdin < first.yaml
poseidon trees --all
# docs: end again

# docs: tree
poseidon tree first
# docs: end tree

# In a second terminal of the reader's.
{
# docs: start
poseidon start first --watch
# docs: end start
} > flight.txt &
flight=$!
tries=0
until grep 'mission first running' flight.txt; do
  tries=$((tries + 1))
  [ $tries -lt 20 ] || { cat flight.txt; exit 1; }
  sleep 1
done

{
# docs: keys
poseidon keys
poseidon read nav.geo_position engineering.battery
# docs: end keys
} > keys.txt
cat keys.txt
grep '^telemetry engineering.battery float  ' keys.txt
grep '^nav.geo_position={latitude: 41.5' keys.txt

# In a third terminal of the reader's.
{
# docs: track
poseidon track nav.position nav.depth > track.csv
# docs: end track
} &
tracker=$!
tries=0
until grep GlobalMoveToWaypoint track.csv; do
  tries=$((tries + 1))
  [ $tries -lt 10 ]
  sleep 1
done

{
# docs: set
poseidon set first 2 'target={latitude: 41.50009}'
# docs: end set
} > edit.txt
cat edit.txt
grep ', live' edit.txt
grep -F 'speed=1.0 target={latitude: 41.50009, longitude: -71.29976}' edit.txt  # the rest stayed
wait $flight || { cat flight.txt; exit 1; }  # it succeeded
wait $tracker
cat flight.txt
grep edited flight.txt

change 's/41.50036/41.50009/'
# docs: keep
poseidon save /dev/stdin < first.yaml
# docs: end keep

DEMO_UID=$(id -u)
export DEMO_UID
# docs: plot
poseidon get first > flown.yaml
mkdir -p "$POSEIDON/demo/out"
cp flown.yaml track.csv "$POSEIDON/demo/out/"
docker compose -f "$POSEIDON/demo/compose.yaml" run --build --rm --entrypoint python3 demo \
  plot.py out/flown.yaml out/track.csv out/flown.png platform.yaml
# docs: end plot

# docs: older
older=$(grep -o 'first@[0-9a-f]*' saved.txt)  # or type what the first save printed
poseidon start "$older"
# docs: end older
{
# docs: stop
poseidon state
poseidon stop
# docs: end stop
} > stop.txt
cat stop.txt
grep "$older running" stop.txt
grep 'stopped' stop.txt

# docs: guarded
poseidon save /dev/stdin < "$POSEIDON/demo/guide/guarded.yaml"
poseidon start guarded
# docs: end guarded
tries=0
until poseidon state | grep '^guarded failed'; do
  tries=$((tries + 1))
  [ $tries -lt 20 ]  # or it ends here
  sleep 1
done
{
# docs: failure
poseidon failure
# docs: end failure
} > failure.txt
cat failure.txt
grep 'node 2 PlatformReady failure' failure.txt
grep -F 'reserve=1.0' failure.txt
grep 'battery=0.*engineering.battery' failure.txt

{
# docs: kill
poseidon start first
poseidon set first 2 speed=2
docker compose -f "$POSEIDON/deploy/compose.yaml" kill poseidon-core
docker compose -f "$POSEIDON/deploy/compose.yaml" up --detach poseidon-core
# docs: end kill
} > kill.txt
cat kill.txt
grep ', live' kill.txt
tries=0
until poseidon state | grep '^failed'; do  # the mission. The fallback tree has flown
  tries=$((tries + 1))
  [ $tries -lt 10 ]  # or it ends here
  sleep 1
done
{
# docs: after
docker compose -f "$POSEIDON/deploy/compose.yaml" logs poseidon-core
poseidon state
poseidon tree first
# docs: end after
} > after.txt
cat after.txt
grep "^a restart of the Core interrupted mission 'first': the fallback tree took over" after.txt  # state
grep -F 'speed=1.0 target={latitude: 41.50009, longitude: -71.29976}' after.txt  # as saved, without the edit

# docs: down
docker compose -f "$POSEIDON/deploy/compose.yaml" down
# docs: end down
