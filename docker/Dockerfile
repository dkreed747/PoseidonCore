# One file, three images: toolchain (Core dev container and CI), runtime (deployment),
# workbench (plugin dev container). Every third-party version is an ARG here.
ARG UBUNTU=26.04

# Compiler, linters and third-party libraries. No Poseidon code.
FROM ubuntu:${UBUNTU} AS toolchain
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates clang clang-format clang-tidy cmake gdb git libgtest-dev libyaml-cpp-dev \
        ninja-build \
    && rm -rf /var/lib/apt/lists/*

# A tested release build installed to /opt/poseidon. Not published.
FROM toolchain AS build
COPY . /src
WORKDIR /src
RUN cmake --preset release && cmake --build --preset release \
    && ctest --test-dir build/release --output-on-failure && cmake --install build/release

# Core, Forge and the prebuilt plugins. Extra plugins are mounted, see deploy/compose.yaml.
FROM ubuntu:${UBUNTU} AS runtime
COPY --from=build /opt/poseidon /opt/poseidon
USER ubuntu
ENTRYPOINT ["/opt/poseidon/bin/poseidon-core"]

# The toolchain plus the installed Forge SDK, for building plugins out of tree.
FROM toolchain AS workbench
COPY --from=build /opt/poseidon /opt/poseidon
ENV CMAKE_PREFIX_PATH=/opt/poseidon
