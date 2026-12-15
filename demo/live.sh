#!/bin/sh
# The demo, live: serves the Core of deploy/compose.yaml with the demo's trees, and flies it from
# the `poseidon` CLI the way an operator does. Run it from anywhere: demo/live.sh
set -eu
cd "$(dirname "$0")"
mkdir -p out/trees
cp trees/*.yaml mission.yaml out/trees/
echo 'poseidon: 1
tree: hop
root: { type: MoveToWaypoint, ports: { target: [8, 0, 0] } }' > out/trees/hop.yaml
export TREES="$PWD/out/trees"
compose="docker compose -f ../deploy/compose.yaml"
poseidon="$compose run --rm -T poseidon"
trap '$compose down' EXIT
$compose up --build --detach poseidon-core

set -x
$poseidon cores
$poseidon nodes
$poseidon trees
$poseidon start hop --watch    # a short mission, followed to its end
$poseidon start demo --watch & # the long one, followed until the operator stops it
sleep 10
$poseidon state
$poseidon stop
! wait $!                      # it was stopped, so it did not succeed
$poseidon state | grep 'demo stopped'
