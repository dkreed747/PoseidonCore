#!/usr/bin/env bash
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)

failed=0
check() {
  local said
  said=$(tr ' ' '\n' <<<"$2" | sed '/^$/d' | bash "$here/docs_only.sh" 2>/dev/null)
  if [ "$said" != "$1" ]; then
    echo "FAILED: '$2' is docs only: $said, wanted: $1"
    failed=1
  fi
}

check true "README.md docs/architecture.md docs/site/guide/fly.rst docs/demo-track.png"
check true "plugins/holoocean/README.md .claude/skills/review-probes/SKILL.md"
check false ""
check false "docs/platform.md libs/forge/src/forge.cpp"
check false "libs/forge/src/forge.cpp docs/platform.md"
check false "docs/site/conf.py"
check false "demo/mission.yaml"
check false "LICENSE"
exit $failed
