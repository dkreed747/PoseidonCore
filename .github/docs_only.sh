#!/usr/bin/env bash
set -euo pipefail

files=$(cat)
if [ -z "$files" ] || grep -vE '^(.*\.md|docs/.*\.(rst|inc|png))$' <<<"$files" >&2; then
  echo false
else
  echo true
fi
