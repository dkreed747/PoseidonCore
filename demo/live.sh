#!/bin/sh
# The demo, live: serves the Core of deploy/compose.yaml and flies it from the `poseidon` CLI.
# Station 1 edits the mission as it flies. Station 2 takes control, and 1 can only stop. Then a
# second Core joins.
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
$poseidon cores
$poseidon nodes
$poseidon trees
$poseidon start hop --watch    # a short mission, followed to its end
# Ctrl-C in its terminal ends a client that follows, and the mission flies on.
$poseidon start demo --watch &
sleep 5
$compose kill --signal INT poseidon
if wait $!; then exit 1; fi
$poseidon state | grep 'demo running'
$poseidon stop
$poseidon take                 # station-1 holds control
$poseidon start demo --watch & # the long one, followed until an operator stops it
sleep 5
$poseidon tree demo
# The waypoint it is driving to, moved as it drives.
$poseidon set demo 4 'target={north: 30, east: 20}' | grep ', live'
$poseidon tree demo | grep -F 'depth=5.0 speed=1.5 target={north: 30.0, east: 20.0}'
POSEIDON_AS=station-2 $poseidon take # station-2 takes control from it
$poseidon set demo 4 speed=1 2>&1 | grep 'permission denied' # so station-1 edits no more
$poseidon state | grep 'control is with station-2'
$poseidon stop | grep '^auv1: stopped' # and still stops: every station does, always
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
$poseidon --core auv2 start hop --watch
$compose logs second-core | grep 'link rf: hears robot 1'  # over a simulated radio
$poseidon --core auv1 state | grep 'demo stopped'
$compose kill poseidon-core    # the first one is gone, and the second still takes commands
$poseidon --core auv2 start hop --watch
$poseidon stop 2>&1 | grep 'Choose one with --core' # which must name it, though it is alone
