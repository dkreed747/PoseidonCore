#!/usr/bin/env bash
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
bin=$(mktemp -d)
trap 'rm -rf "$bin"' EXIT
cat >"$bin/gh" <<'GH'
#!/usr/bin/env bash
case $2 in
  */runs\?*) jq -r "${@: -1}" <<<"$RUNS" ;;
  */pulls\?*page=1) jq -r "${@: -1}" <<<"$PULLS" ;;
  */pulls\?*) ;;
  */statuses/*) echo "${2##*/} ${6#state=}" >>"$TOLD" ;;
esac
GH
chmod +x "$bin/gh"

run() {
  jq -n --argjson number "$1" --arg status "$2" --arg conclusion "$3" --argjson attempt "${4:-1}" '
    {run_number: $number, status: $status, run_attempt: $attempt, html_url: "url",
     conclusion: (if $conclusion == "" then null else $conclusion end), head_sha: "0123456789"}'
}
pull() { jq -n --arg head "$1" --arg label "$2" '{head: {sha: $head}, labels: [{name: $label}]}'; }

failed=0
check() {
  local what=$1 want=$2 told
  shift 2
  : >"$bin/told"
  PATH="$bin:$PATH" TOLD=$bin/told GITHUB_REPOSITORY=o/r \
    RUNS=$(printf '%s\n' "$@" | jq -s '{workflow_runs: .}') \
    PULLS=$( (pull one fine-to-merge; pull two fixes-main) | jq -s .) \
    bash "$here/main_state.sh" >/dev/null
  told=$(paste -sd ' ' "$bin/told")
  if [ "$told" != "one $want two success" ]; then
    echo "FAILED: $what: $told, wanted: one $want two success"
    failed=1
  fi
}

passed=$(run 1 completed success)
broke=$(run 2 completed failure)
check "a green main" success "$passed"
check "a red main" failure "$broke" "$passed"
check "a main that ran out of time" failure "$(run 2 completed timed_out)" "$passed"
check "a red main with a newer run under way" failure "$(run 3 in_progress '')" "$broke" "$passed"
check "a red main with a newer run replaced" failure "$(run 3 completed cancelled)" "$broke"
check "a red main that was fixed" success "$(run 3 completed success)" "$broke"
check "an older run that ends late" success "$(run 3 completed success)" "$(run 2 completed failure 2)"
check "a red run that runs again" pending "$(run 2 in_progress '' 2)" "$passed"
exit $failed
