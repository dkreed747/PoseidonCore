#!/usr/bin/env bash
set -euo pipefail
folder=$1
mkdir -p "$1"
out=$(cd "$1" && pwd)
port=${2:-7450}
cd "$(dirname "$0")"
run=$(mktemp -d)
finish() {
  flown=$?
  jobs -p | xargs -r kill 2>/dev/null || true
  wait
  rm -rf "$run"
  [ $flown -eq 0 ] || echo "the flight failed"
  echo "logs and tracks in $folder"
  exit $flown
}
trap finish EXIT

trackers=()
scouts=(scout1 scout2)
robots=("${scouts[@]}" chaser)
rm -f "$out"/scout*.csv "$out"/scout*.log "$out"/chaser.csv "$out"/chaser.log "$out/track.png"
cp authority.yaml ../fallback.yaml "$run"
for robot in "${robots[@]}"; do
  cp "${PLATFORMS:-.}/$robot.yaml" "$run"
done
sed -i "s|starts: .*|starts: $(date -u +%FT%TZ)|; s|medium: [^,]*|medium: $run/rf|" "$run"/*.yaml
scouting="scouting: { multicast: { enabled: false }, gossip: { autoconnect: [] } }"
endpoints=()
for robot in "${robots[@]}"; do
  mkdir "$run/$robot-state"
  endpoints+=("'tcp/127.0.0.1:$port'")
  echo "{ mode: 'router', $scouting, listen: { endpoints: ['tcp/127.0.0.1:$port'] } }" \
    >"$run/$robot.json5"
  ZENOH_CONFIG=$run/$robot.json5 poseidon-core "$run/$robot.yaml" >"$out/$robot.log" 2>&1 &
  port=$((port + 1))
done
echo "{ mode: 'peer', $scouting, listen: { endpoints: [] }, connect: { endpoints: [$(IFS=,; echo "${endpoints[*]}")] } }" \
  >"$run/client.json5"
export ZENOH_CONFIG=$run/client.json5 POSEIDON_AS=station-1

says() {
  for _ in $(seq 200); do
    if grep -q "$2" "$out/$1.log"; then return; fi
    sleep 0.1
  done
  echo "$1 did not say: $2"
  cat "$out/$1.log"
  return 1
}
for robot in "${robots[@]}"; do
  says "$robot" "^serving "
  poseidon --core "$robot" take
  poseidon --core "$robot" save ../trees/chase_contact.yaml
done
for robot in "${robots[@]}"; do
  poseidon --core "$robot" track nav.geo_position detector.contact --every=0.5 >"$out/$robot.csv" &
  trackers+=($!)
done
for scout in "${scouts[@]}"; do
  poseidon --core "$scout" save search.yaml
  poseidon --core "$scout" start search
done
poseidon --core chaser save chase.yaml
poseidon --core chaser start chase --watch
for scout in "${scouts[@]}"; do
  poseidon --core "$scout" stop
done
wait "${trackers[@]}" || true
