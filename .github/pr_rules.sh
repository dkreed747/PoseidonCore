#!/usr/bin/env bash
# The PR rules of CONTRIBUTING.md, run by workflows/pr.yml. Reads BODY, LABELS (a JSON list),
# ADDED, DELETED and LISTING (the API path that lists the PR's files). pr_rules_test.sh tests it.
set -eo pipefail

broken=0
no() { echo "::error::$1"; broken=1; }
has() { jq -e --arg label "$1" 'any(. == $label)' <<<"$LABELS" >/dev/null; }

changed=$((ADDED + DELETED))
if [ "$changed" -ge 1000 ] && ! has size-approved; then
  no "$changed changed lines. A PR stays under 1000: split it, or Devon adds the label size-approved"
fi
if ! grep -Eiq '\b(close[sd]?|fix(e[sd])?|resolve[sd]?) #[0-9]+' <<<"$BODY"; then
  no "The body names no issue. A PR closes one: write Closes #N"
fi
merge=$(jq '[.[] | select(. == "needs-human-approval" or . == "fine-to-merge")] | length' <<<"$LABELS")
if [ "$merge" != 1 ]; then
  no "$merge merge labels. A PR carries one of needs-human-approval and fine-to-merge"
fi
# The contracts: the Forge ABI, the Triton wire, the mission file format, the domains' keys
# and types, and the rules themselves, here and in cmake/rules.cmake. A file moved away counts
# under its old name.
contracts='^(libs/forge/include/|libs/triton/proto/|libs/core_yaml/include/poseidon/core/yaml\.hpp$|plugins/(marine|uuv)/include/|\.github/|cmake/rules\.cmake$)'
files=$(gh api "$LISTING" --paginate --jq '.[] | .filename, (.previous_filename // empty)') ||
  { no "Could not list the PR's files"; exit 1; }
touched=$(grep -E "$contracts" <<<"$files" | paste -sd ' ' || true)
if [ -n "$touched" ] && ! has needs-human-approval; then
  no "It changes a contract ($touched). Its merge label is needs-human-approval, not fine-to-merge"
fi
exit $broken
