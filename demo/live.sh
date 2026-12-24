#!/bin/sh
set -eu
cd "$(dirname "$0")"
client/run.sh
client/cpp/run.sh
./operate.sh
mkdir -p out/trees
cp trees/*.yaml mission.yaml client/hop.yaml out/trees/
export TREES="$PWD/out/trees"
DEMO_UID=$(id -u) docker compose -f compose.yaml run --rm -T scout-and-tag >out/scout-and-tag.txt 2>&1 &
team=$!
compose="docker compose -f ../deploy/compose.yaml"
poseidon="$compose run --rm -T poseidon"
trap '$compose --profile team down' EXIT
$compose up --build --detach poseidon-core

set -x
$poseidon cores
$poseidon nodes
$poseidon trees
$poseidon start hop 2>&1 | grep 'take it first'
$poseidon take
$poseidon start hop --watch
$poseidon start demo --watch &
sleep 5
$compose kill --signal INT poseidon
if wait $!; then exit 1; fi
$poseidon state | grep 'demo running'
$poseidon stop
$poseidon start demo --watch &
sleep 5
$poseidon tree demo
$poseidon set demo 5 'target={north: 30, east: 20}' | grep ', live'
$poseidon tree demo | grep -F 'level={depth: 5.0, altitude: ~} speed=1.5 target={north: 30.0, east: 20.0}'
POSEIDON_AS=station-2 $poseidon take 2>&1 | grep "'station-1' holds control"
POSEIDON_AS=lead $poseidon take
$poseidon set demo 5 speed=1 2>&1 | grep 'permission denied'
$poseidon state | grep 'control is with lead'
$poseidon stop | grep '^auv1: stopped'
if wait $!; then exit 1; fi
$poseidon state | grep 'demo stopped'
$compose up --detach second-core
export CLIENT=team.json5
tries=0
until $poseidon cores | grep '^auv2 '; do
  tries=$((tries + 1))
  [ $tries -lt 30 ]
  sleep 1
done
$poseidon --core auv2 take
$poseidon --core auv2 start hop --watch
$compose logs second-core | grep 'link rf: hears robot 1'
$poseidon --core auv1 state | grep 'demo stopped'
$compose kill poseidon-core
$poseidon --core auv2 start hop --watch
$poseidon stop 2>&1 | grep 'Choose one with --core'
if ! wait $team; then
  cat out/scout-and-tag.txt
  exit 1
fi
