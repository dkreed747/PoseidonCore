# One file, four images: toolchain (Core dev container and CI), runtime (deployment), demo
# (runtime plus a plot), workbench (plugin dev container). Every third-party version is an ARG
# here.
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
RUN apt-get update && apt-get install -y --no-install-recommends libyaml-cpp0.8 \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /opt/poseidon /opt/poseidon
ENV PATH=/opt/poseidon/bin:$PATH
USER ubuntu
ENTRYPOINT ["poseidon-core"]

# The runtime plus what draws a track. demo/compose.yaml mounts a mission at /demo and flies it.
FROM runtime AS demo
USER root
RUN apt-get update && apt-get install -y --no-install-recommends python3-matplotlib python3-yaml \
    && rm -rf /var/lib/apt/lists/*
USER ubuntu
ENV MPLCONFIGDIR=/tmp
WORKDIR /demo

# The toolchain plus the installed Forge SDK, for building plugins out of tree.
FROM toolchain AS workbench
COPY --from=build /opt/poseidon /opt/poseidon
ENV CMAKE_PREFIX_PATH=/opt/poseidon
