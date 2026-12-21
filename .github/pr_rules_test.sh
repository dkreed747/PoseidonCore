#!/usr/bin/env bash
# Runs pr_rules.sh over made-up PRs, with a stand-in for gh that answers as the API does for the
# files in GH_FILES. old>new is a file moved from old to new.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
bin=$(mktemp -d)
trap 'rm -rf "$bin"' EXIT
cat >"$bin/gh" <<'GH'
#!/usr/bin/env bash
[ "$GH_FILES" = fail ] && exit 1
tr ' ' '\n' <<<"$GH_FILES" |
  jq -R 'split(">") | {filename: .[-1]} + if length > 1 then {previous_filename: .[0]} else {} end' |
  jq -s . | jq -r "${@: -1}"
GH
chmod +x "$bin/gh"

failed=0
# check <passes|fails> <what> <added> <body> <labels as JSON> <files>
check() {
  local out status=passes
  out=$(PATH="$bin:$PATH" ADDED=$3 DELETED=0 BODY=$4 LABELS=$5 GH_FILES=$6 LISTING=unused \
    bash "$here/pr_rules.sh" 2>&1) || status=fails
  if [ "$status" != "$1" ]; then
    echo "FAILED: $2 $status, wanted: $1"
    echo "$out"
    failed=1
  fi
}

fine='["fine-to-merge"]'
human='["needs-human-approval"]'
check passes "a small PR" 10 "Closes #5" "$fine" README.md
check passes "999 lines" 999 "Closes #5" "$fine" README.md
check fails "1000 lines" 1000 "Closes #5" "$fine" README.md
check passes "1000 lines, size-approved" 1000 "Closes #5" '["fine-to-merge","size-approved"]' README.md
check fails "a label that only contains size-approved" 1000 "Closes #5" '["fine-to-merge","not-size-approved"]' README.md
check passes "fixes, in any case" 10 "This FIXES #12." "$fine" README.md
check fails "no issue" 10 "Part of #5" "$fine" README.md
check fails "an empty body" 10 "" "$fine" README.md
check fails "no merge label" 10 "Closes #5" '[]' README.md
check fails "labels that did not arrive" 10 "Closes #5" "" README.md
check fails "both merge labels" 10 "Closes #5" '["fine-to-merge","needs-human-approval"]' README.md
check fails "a Forge header as fine-to-merge" 10 "Closes #5" "$fine" libs/forge/include/poseidon/forge/value.hpp
check passes "a Forge header for Devon" 10 "Closes #5" "$human" libs/forge/include/poseidon/forge/value.hpp
check fails "the wire" 10 "Closes #5" "$fine" libs/triton/proto/triton.proto
check fails "the mission format" 10 "Closes #5" "$fine" libs/core_yaml/include/poseidon/core/yaml.hpp
check fails "the marine domain" 10 "Closes #5" "$fine" plugins/marine/include/marine/platform.hpp
check fails "the uuv domain" 10 "Closes #5" "$fine" plugins/uuv/include/uuv/platform.hpp
check fails "a workflow" 10 "Closes #5" "$fine" .github/workflows/ci.yml
check fails "the repository rules" 10 "Closes #5" "$fine" cmake/rules.cmake
check fails "a contract among other files" 10 "Closes #5" "$fine" "README.md libs/triton/proto/triton.proto"
check fails "a contract file moved away" 10 "Closes #5" "$fine" "libs/triton/proto/triton.proto>docs/old.proto"
check passes "a Forge source file" 10 "Closes #5" "$fine" libs/forge/src/forge.cpp
check fails "files that cannot be listed" 10 "Closes #5" "$fine" fail
exit $failed
