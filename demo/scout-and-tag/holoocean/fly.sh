#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
for adapter in deploy/{plugins/libposeidon_holoocean,surface/libposeidon_holoocean_surface}.so; do
  if [ ! -e "$adapter" ]; then
    echo "$adapter is not there: build the HoloOcean plugins, step 3 of plugins/holoocean/README.md"
    exit 1
  fi
done
compose=(docker compose -f demo/compose.yaml)
"${compose[@]}" build scout-and-tag-holoocean
exec "${PYTHON:-python}" plugins/holoocean/bridge/bridge.py demo/scout-and-tag/holoocean/world.json \
  --fly "${compose[@]}" run --rm -T scout-and-tag-holoocean
