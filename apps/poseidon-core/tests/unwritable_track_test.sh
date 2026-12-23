#!/usr/bin/env bash
set -eu
core=$1 mission=$2 platform=$3
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

refuses() {
  local track=$1 named=$2 said
  if said=$("$core" "$mission" "$track" "$platform" 2>&1); then
    echo "flew with $track: $said"
    exit 1
  fi
  echo "$said"
  grep -qx "cannot write $named" <<<"$said"
  if grep -q '^mission ' <<<"$said"; then exit 1; fi
}

refuses nowhere/track.csv nowhere/track.csv

mkdir folder.csv
echo old >folder.csv.yaml
refuses folder.csv folder.csv
test "$(cat folder.csv.yaml)" = old

mkdir new_folder.csv
refuses new_folder.csv new_folder.csv
test ! -e new_folder.csv.yaml

mkdir record.csv.yaml
echo old >record.csv
refuses record.csv record.csv.yaml
test "$(cat record.csv)" = old

mkdir new_record.csv.yaml
refuses new_record.csv new_record.csv.yaml
test ! -e new_record.csv

ln -s /dev/full full.csv
refuses full.csv full.csv
ln -s /dev/full full_record.csv.yaml
refuses full_record.csv full_record.csv.yaml

if said=$(trap '' XFSZ; ulimit -f 4; "$core" "$mission" filled.csv "$platform" 2>&1); then exit 1; fi
echo "$said"
grep -q '^mission succeeded' <<<"$said"
grep -qx 'cannot write filled.csv' <<<"$said"
