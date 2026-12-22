#!/bin/sh
# Follows the C++ client page of the docs site, from an empty folder to a mission flown and one
# stopped. The site shows the marked parts, and CI runs the file.
set -eux
cd "$(dirname "$0")/../../.."

trap 'docker compose -f "$POSEIDON/deploy/compose.yaml" down
  rm -f "$POSEIDON/deploy/trees/hop.yaml" "$POSEIDON/deploy/trees/first.yaml"' EXIT
# docs: serve
export POSEIDON="$PWD"  # the clone. Set it again in a new terminal
cp demo/client/hop.yaml demo/guide/first.yaml deploy/trees/
docker compose -f "$POSEIDON/deploy/compose.yaml" up --build --detach poseidon-core
docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm poseidon trees
docker build -f docker/Dockerfile --target workbench -t poseidon-workbench .
# docs: end serve

# docs: folder
mkdir "$POSEIDON/../my-cpp-client"
cd "$POSEIDON/../my-cpp-client"
cp -r "$POSEIDON/libs/triton/proto" .
# docs: end folder
trap 'docker compose -f "$POSEIDON/deploy/compose.yaml" down
  rm -rf "$POSEIDON/deploy/trees/hop.yaml" "$POSEIDON/deploy/trees/first.yaml" \
    "$POSEIDON/../my-cpp-client"' EXIT

# What the reader pastes.
cp "$POSEIDON/demo/client/cpp/CMakeLists.txt" "$POSEIDON/demo/client/cpp/client.cpp" .

# docs: workbench
workbench() {
  docker run --rm --init -u "$(id -u)" --network deploy_default \
    -v "$PWD:/src" -w /src poseidon-workbench "$@"
}
# docs: end workbench

# docs: build
workbench cmake -B build -G Ninja
workbench cmake --build build
# docs: end build

# docs: start
workbench build/client missions
workbench build/client start hop
# docs: end start

# A longer flight, stopped from another process: `start` prints that, and exits 1.
workbench build/client start first > flight.txt &
sleep 5
# docs: stop
workbench build/client stop
# docs: end stop
if wait $!; then exit 1; fi
cat flight.txt
tail -n 1 flight.txt | grep -x MISSION_STATE_STOPPED

# docs: down
docker compose -f "$POSEIDON/deploy/compose.yaml" down
rm "$POSEIDON/deploy/trees/hop.yaml" "$POSEIDON/deploy/trees/first.yaml"
# docs: end down
