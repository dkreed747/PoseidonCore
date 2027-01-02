#!/bin/sh
set -eux
cd "$(dirname "$0")/../.."
example="$PWD/plugins/example"

docker compose -f deploy/compose.yaml build
docker build -f docker/Dockerfile --target workbench -t poseidon-workbench .

# docs: clone
export POSEIDON="$PWD"  # the clone. Set it again in a new terminal
# docs: end clone

work=$(mktemp -d)
mkdir "$work/clone"
cd "$work/clone"  # stands in for the clone, where the reader is
# docs: folder
mkdir -p ../my-plugin/src ../my-plugin/tests
cd ../my-plugin
# docs: end folder

cp "$example/CMakeLists.txt" "$example"/*.yaml .
cp "$example"/src/*.cpp src/
cp "$example/tests/crew_test.cpp" "$example/tests/modem_test.cpp" "$example/tests/node_test.cpp" \
  "$example/tests/winch_test.cpp" tests/

# docs: build
docker run --rm -u "$(id -u)" -v "$PWD:/src" -w /src poseidon-workbench sh -c '
  cmake -B build -G Ninja && cmake --build build'
# docs: end build

# docs: test
docker run --rm -u "$(id -u)" -v "$PWD:/src" -w /src poseidon-workbench \
  ctest --test-dir build --output-on-failure
# docs: end test

# docs: load
cp build/libposeidon_example.so "$POSEIDON/deploy/plugins/"
docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm --entrypoint poseidon-core \
  poseidon-core | grep -x 'node AtLeast'
# docs: end load

# docs: fly
docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm -v "$PWD:/my-plugin:ro" \
  --entrypoint poseidon-core poseidon-core /my-plugin/mission.yaml /tmp/track.csv
# docs: end fly

trap 'docker compose -f "$POSEIDON/deploy/compose.yaml" --profile team down
  rm -f "$POSEIDON/deploy/trees/crew.yaml" "$POSEIDON/deploy/trees/winch.yaml" "$POSEIDON/deploy/config/winch-platform.yaml"' EXIT
# docs: winch
cp build/libposeidon_winch.so "$POSEIDON/deploy/plugins/"
cp winch-platform.yaml "$POSEIDON/deploy/config/"
cp winch.yaml "$POSEIDON/deploy/trees/"
docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm --entrypoint poseidon-core \
  poseidon-core /var/lib/poseidon/trees/winch.yaml /tmp/track.csv \
  /etc/poseidon/winch-platform.yaml
# docs: end winch

# docs: serve
export PLATFORM=winch-platform.yaml
docker compose -f "$POSEIDON/deploy/compose.yaml" up --detach poseidon-core
docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm poseidon take
docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm poseidon start winch --watch
# docs: end serve

# docs: logs
docker compose -f "$POSEIDON/deploy/compose.yaml" logs poseidon-core
# docs: end logs

# docs: down
docker compose -f "$POSEIDON/deploy/compose.yaml" down
# docs: end down

# docs: crew
cp build/libposeidon_crew.so "$POSEIDON/deploy/plugins/"
cp crew.yaml "$POSEIDON/deploy/trees/"
export PLATFORM=platform.yaml
docker compose -f "$POSEIDON/deploy/compose.yaml" up --detach poseidon-core
docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm poseidon take
docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm poseidon start crew
# docs: end crew

# docs: second
docker compose -f "$POSEIDON/deploy/compose.yaml" --profile team up --detach second-core
docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm poseidon start crew --watch
docker compose -f "$POSEIDON/deploy/compose.yaml" --profile team down
# docs: end second
