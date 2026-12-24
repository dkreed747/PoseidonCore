#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
compose=(docker compose -f demo/compose.yaml)
"${compose[@]}" build scout-and-tag-holoocean
exec "${PYTHON:-python}" plugins/holoocean/bridge/bridge.py demo/scout-and-tag/holoocean/world.json \
  --fly "${compose[@]}" run --rm -T scout-and-tag-holoocean
