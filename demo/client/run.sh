#!/bin/sh
# Follows the client page of the docs site, from an empty folder to a mission flown and one stopped.
# The site shows the marked parts, and CI runs the file.
# shellcheck disable=SC1091  # the virtual environment is made below
set -eux
cd "$(dirname "$0")/../.."

trap 'docker compose -f "$POSEIDON/deploy/compose.yaml" down
  rm -f "$POSEIDON/deploy/trees/first.yaml"' EXIT
# docs: serve
export POSEIDON="$PWD"  # the clone. Set it again in a new terminal
cp demo/guide/first.yaml deploy/trees/
docker compose -f "$POSEIDON/deploy/compose.yaml" up --build --detach poseidon-core
docker compose -f "$POSEIDON/deploy/compose.yaml" run --rm poseidon trees
# docs: end serve

cd "$(mktemp -d)"
# docs: install
mkdir my-client
cd my-client
python3 -m venv .venv
. .venv/bin/activate
pip install eclipse-zenoh==1.10.2 grpcio-tools==1.86.1
# docs: end install

# docs: generate
python -m grpc_tools.protoc -I "$POSEIDON/libs/triton/proto" --python_out=. \
  poseidon/triton/v1/triton.proto
# docs: end generate

# What the reader pastes.
cp "$POSEIDON/demo/client/client.py" .

# docs: missions
python client.py missions
# docs: end missions
python client.py missions | grep '^first '

# docs: start
python client.py start first
# docs: end start

# A second flight, stopped from another process: `start` prints that, and exits 1.
python client.py start first > flight.txt &
sleep 5
# docs: stop
python client.py stop
# docs: end stop
if wait $!; then exit 1; fi
cat flight.txt
tail -n 1 flight.txt | grep -x MISSION_STATE_STOPPED

# docs: down
docker compose -f "$POSEIDON/deploy/compose.yaml" down
rm "$POSEIDON/deploy/trees/first.yaml"
# docs: end down
