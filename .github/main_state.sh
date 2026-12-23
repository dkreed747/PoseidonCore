#!/usr/bin/env bash
set -euo pipefail

repo=repos/$GITHUB_REPOSITORY
run=$(gh api "$repo/actions/workflows/ci.yml/runs?branch=main&event=push&per_page=50" --jq '
  [.workflow_runs[]
    | select(.conclusion != "cancelled" and .conclusion != "skipped")
    | select(.status == "completed" or .run_attempt > 1)]
  | max_by(.run_number) | [.conclusion // "again", .html_url, .head_sha[:7]] | @tsv')
IFS=$'\t' read -r conclusion url commit <<<"$run"
case $conclusion in
  success) state=success said="Main passed at $commit" ;;
  again) state=pending said="Main runs again at $commit" ;;
  *) state=failure said="Main failed at $commit. Only a PR labelled fixes-main merges" ;;
esac
echo "$said"

tell() {
  gh api "$repo/statuses/$1" -f context="Main is green" -f state="$2" -f description="$3" \
    -f target_url="$url" --silent
}

page=1
while
  pulls=$(gh api "$repo/pulls?state=open&base=main&per_page=100&page=$page" --jq '
    .[] | [.head.sha, any(.labels[]; .name == "fixes-main")] | @tsv')
  [ -n "$pulls" ]
do
  while IFS=$'\t' read -r head fixes; do
    if [ "$fixes" = true ]; then
      tell "$head" success "This PR is labelled fixes-main"
    else
      tell "$head" "$state" "$said"
    fi
  done <<<"$pulls"
  page=$((page + 1))
done
