#!/bin/sh
# The demo, live: serves the Core of deploy/compose.yaml and flies it from the `poseidon` CLI.
# The operator edits the mission as it flies. Then the supervisor takes control, and the operator can
# only stop. Then a second Core joins.
set -eu
cd "$(dirname "$0")"
# The docs site's pages on a first API client, in Python and in C++, followed as a reader does. Each
# serves a Core of its own.
client/run.sh
client/cpp/run.sh
# The same for the page on operating a mission.
./operate.sh
mkdir -p out/trees
cp trees/*.yaml mission.yaml client/hop.yaml out/trees/
export TREES="$PWD/out/trees"
compose="docker compose -f ../deploy/compose.yaml"
poseidon="$compose run --rm -T poseidon"
trap '$compose --profile team down' EXIT
$compose up --build --detach poseidon-core

set -x
# Poseidon C2 serves its page and hears the Core, though the second one it looks for is not up.
$compose up --detach poseidon-c2
curl -fsS --retry 10 --retry-all-errors http://localhost:8600/ | grep '<title>Poseidon C2</title>'
curl -sN --max-time 3 http://localhost:8600/status | grep -m 1 '/v1/status/summary'
$poseidon cores
$poseidon nodes
$poseidon trees
$poseidon start hop 2>&1 | grep 'take it first' # nobody commands without control
$poseidon take                 # station-1 holds it
$poseidon start hop --watch    # a short mission, followed to its end
# Ctrl-C in its terminal ends a client that follows, and the mission flies on.
$poseidon start demo --watch &
sleep 5
$compose kill --signal INT poseidon
if wait $!; then exit 1; fi
$poseidon state | grep 'demo running'
$poseidon stop
$poseidon start demo --watch & # the long one, followed until an operator stops it
sleep 5
$poseidon tree demo
# The waypoint it is driving to, moved as it drives.
$poseidon set demo 5 'target={north: 30, east: 20}' | grep ', live'
$poseidon tree demo | grep -F 'level={depth: 5.0, altitude: ~} speed=1.5 target={north: 30.0, east: 20.0}'
POSEIDON_AS=station-2 $poseidon take 2>&1 | grep "'station-1' holds control" # another operator cannot
POSEIDON_AS=lead $poseidon take # the supervisor can
$poseidon set demo 5 speed=1 2>&1 | grep 'permission denied' # so station-1 edits no more
$poseidon state | grep 'control is with lead'
$poseidon stop | grep '^auv1: stopped' # and still stops: everyone does, always
if wait $!; then exit 1; fi    # it was stopped, so it did not succeed
$poseidon state | grep 'demo stopped'
# A second Core joins, with a router of its own. Each flies its own vehicle.
$compose up --detach second-core
export CLIENT=team.json5       # the CLI reaches both from here on
tries=0
until $poseidon cores | grep '^auv2 '; do
  tries=$((tries + 1))
  [ $tries -lt 30 ]  # or it ends here
  sleep 1
done
$poseidon --core auv2 take     # each Core has a holder of its own
$poseidon --core auv2 start hop --watch
$compose logs second-core | grep 'link rf: hears robot 1'  # over a simulated radio
$poseidon --core auv1 state | grep 'demo stopped'
$compose kill poseidon-core    # the first one is gone, and the second still takes commands
$poseidon --core auv2 start hop --watch
$poseidon stop 2>&1 | grep 'Choose one with --core' # which must name it, though it is alone
