#!/bin/sh
set -eu
usage='deploy/upgrade.sh <older tag or commit> <its image> <the image of this commit>'
: "${3:?$usage}"
set -x
cd "$(dirname "$0")/.."
older=$1
older_image=$2
newer_image=$3

work=$(mktemp -d)
mkdir "$work/older"
git archive "$older" deploy demo | tar -x -C "$work/older"
for version in older newer; do
  [ $version = older ] && image=$older_image || image=$newer_image
  cat > "$work/$version.yaml" <<END
services:
  poseidon-core: { image: "$image", pull_policy: missing }
  poseidon: { image: "$image", pull_policy: missing }
END
done
older() { docker compose -p upgrade -f "$work/older/deploy/compose.yaml" -f "$work/older.yaml" "$@"; }
newer() { docker compose -p upgrade -f deploy/compose.yaml -f "$work/newer.yaml" "$@"; }
trap 'newer logs --tail 20 poseidon-core; newer down --volumes; rm -rf "$work"' EXIT
until_says() {
  text=$1
  shift
  tries=0
  until "$@" > "$work/said" 2>&1 && grep -F "$text" "$work/said"; do
    tries=$((tries + 1))
    [ $tries -lt 15 ] || { cat "$work/said"; exit 1; }
    sleep 1
  done
}

older down --volumes
older up --no-build --detach poseidon-core
until_says 'station-1' older run --rm -T poseidon take
older run --rm -T poseidon save /dev/stdin < "$work/older/demo/trees/drift_for.yaml"
older run --rm -T poseidon save /dev/stdin < "$work/older/demo/trees/loiter_for.yaml"
older run --rm -T poseidon save /dev/stdin < "$work/older/demo/guide/first.yaml"
sed 's/speed: 1.5/speed: 1/' "$work/older/demo/guide/first.yaml" |
  older run --rm -T poseidon save /dev/stdin
older run --rm -T poseidon save /dev/stdin < "$work/older/demo/mission.yaml"
older run --rm -T poseidon trees --all > "$work/trees.older"
older run --rm -T poseidon start demo
older run --rm -T poseidon set demo 5 'target={north: 5, east: 0}'
until_says 'behavior is node 6/3' older run --rm -T poseidon state
older kill poseidon-core

newer up --no-build --detach poseidon-core
until_says "it went on where it was" newer run --rm -T poseidon state
grep -F "behavior is node 6/3" "$work/said"
newer run --rm -T poseidon tree demo > "$work/demo.newer"
grep -F 'target={north: 5.0, east: 0.0}' "$work/demo.newer"
newer run --rm -T poseidon trees --all > "$work/trees.newer"
hashes() { grep -oE '[A-Za-z]+@[0-9a-f]+' "$1" | sort -u; }
hashes "$work/trees.older" > "$work/hashes"
[ "$(wc -l < "$work/hashes")" = 5 ]
hashes "$work/trees.newer" | diff "$work/hashes" -

older run --rm -T poseidon stop
older run --rm -T poseidon take
older run --rm -T poseidon keys | grep '^telemetry'
older run --rm -T poseidon start first --watch > "$work/watched"
grep -F 'mission first succeeded' "$work/watched"
newer run --rm -T poseidon state | grep '^first succeeded'

older down
flies() {
  image=$1
  platform_folder=$2
  docker run --rm -v "$work/older/demo:/older:ro" -v "$platform_folder:/demo:ro" \
    -v "$work/older/demo/trees:/var/lib/poseidon/trees:ro" \
    "$image" "/older/$file" /tmp/track.csv /demo/platform.yaml
}
flown=0
for file in $(cd "$work/older/demo" && grep -l '^tree:' ./*.yaml guide/*.yaml); do
  if flies "$older_image" "$work/older/demo"; then
    flies "$newer_image" "$PWD/demo"
    flown=$((flown + 1))
  fi
done
[ $flown -gt 0 ]
