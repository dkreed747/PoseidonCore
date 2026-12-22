#!/bin/sh
# Builds this plugin out of tree against the installed SDK, loads it into the Core and flies its
# mission. The docs site shows the marked parts, and CI runs the file.
set -eux
cd "$(dirname "$0")/../.."

# docs: images
docker compose -f deploy/compose.yaml build
docker build -f docker/Dockerfile --target workbench -t poseidon-workbench .
# docs: end images

# docs: build
docker run --rm -u "$(id -u)" -v "$PWD:/src" -w /src poseidon-workbench sh -c '
  cmake -S plugins/example -B build/plugin -G Ninja && cmake --build build/plugin'
# docs: end build

# docs: test
docker run --rm -u "$(id -u)" -v "$PWD:/src" -w /src poseidon-workbench \
  ctest --test-dir build/plugin --output-on-failure
# docs: end test

# docs: load
cp build/plugin/libposeidon_example.so deploy/plugins/
docker compose -f deploy/compose.yaml run --rm --entrypoint poseidon-core poseidon-core |
  grep -x 'node AtLeast'
# docs: end load

# docs: fly
docker compose -f deploy/compose.yaml run --rm -v "$PWD/plugins/example:/example:ro" \
  --entrypoint poseidon-core poseidon-core /example/mission.yaml /tmp/track.csv
# docs: end fly
