#!/usr/bin/env bash
# Builds and runs the benchmark: run.sh steps|ticks|limits. CXX picks the compiler.
set -euo pipefail
root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
out=${OUT:-/tmp/large-values}
cxx=${CXX:-clang++}
mkdir -p "$out/poseidon"
echo '#define POSEIDON_FORGE_EXPORT __attribute__((visibility("default")))' >"$out/poseidon/export.hpp"
protoc -I "$root/libs/triton/proto" --cpp_out="$out" poseidon/triton/v1/triton.proto
flags=(-std=c++23 -O2 -g -DNDEBUG -Wall -Wextra -fvisibility=hidden -fvisibility-inlines-hidden -fPIC
  -I"$out" -I"$root/spikes/large-values" -I"$root/libs/forge/include"
  -I"$root/libs/core_engine/include" -I"$root/libs/triton/include")
objects=()
for source in libs/forge/src/forge.cpp libs/core_engine/src/{blackboard,compiler,composites,engine}.cpp \
  libs/triton/src/values.cpp spikes/large-values/bench.cpp; do
  object=$out/$(basename "$source").o
  "$cxx" "${flags[@]}" -DPOSEIDON_VERSION='"spike"' -c "$root/$source" -o "$object" &
  [[ $source == libs/forge/* ]] || objects+=("$object")
done
"$cxx" "${flags[@]}" -w -c "$out/poseidon/triton/v1/triton.pb.cc" -o "$out/triton.o"
for job in $(jobs -p); do wait "$job"; done
"$cxx" -shared "$out/forge.cpp.o" -o "$out/libforge.so"
"$cxx" "${objects[@]}" "$out/triton.o" -L"$out" -lforge -Wl,-rpath,"$out" -lprotobuf -o "$out/bench"
"$out/bench" "$1"
