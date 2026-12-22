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

# docs: install
mkdir "$POSEIDON/../my-client"
cd "$POSEIDON/../my-client"
python3 -m venv .venv
. .venv/bin/activate
pip install eclipse-zenoh==1.10.2 grpcio-tools==1.86.1
# docs: end install
trap 'docker compose -f "$POSEIDON/deploy/compose.yaml" down
  rm -rf "$POSEIDON/deploy/trees/first.yaml" "$POSEIDON/../my-client"' EXIT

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

exec 3>&1 > flight.txt
# docs: start
python client.py start first
# docs: end start
exec >&3
cat flight.txt
# It printed what the page shows, but for what differs from Core to Core.
known() { sed 's/client_id: ".*"/client_id: "..."/; s/library_id: [0-9]*/library_id: 1/; s/version .*//' "$1"; }
known "$POSEIDON/demo/client/flight.txt" > expected.txt
known flight.txt | diff expected.txt -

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
