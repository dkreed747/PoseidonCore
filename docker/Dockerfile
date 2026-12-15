# One file, four images: toolchain (Core dev container and CI), runtime (deployment), demo
# (runtime plus a plot), workbench (plugin dev container). Every third-party version is an ARG
# here.
ARG UBUNTU=26.04
ARG ZENOH=1.10.2

# Compiler, linters and third-party libraries. No Poseidon code.
FROM ubuntu:${UBUNTU} AS toolchain
ARG ZENOH
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates clang clang-format clang-tidy cmake curl gdb git libclang-rt-dev \
        libgtest-dev libprotobuf-dev libyaml-cpp-dev llvm ninja-build protobuf-compiler unzip \
    && rm -rf /var/lib/apt/lists/*
# Zenoh has no Ubuntu package: its released C library, and the header-only C++ API over it.
RUN curl -fsSL -o /tmp/zenohc.zip "https://github.com/eclipse-zenoh/zenoh-c/releases/download/${ZENOH}/zenoh-c-${ZENOH}-$(uname -m)-unknown-linux-gnu-standalone.zip" \
    && unzip -q /tmp/zenohc.zip -d /usr/local -x lib/libzenohc.a && ldconfig \
    && git -c advice.detachedHead=false clone -q --depth 1 -b ${ZENOH} \
        https://github.com/eclipse-zenoh/zenoh-cpp /tmp/zenoh-cpp \
    && cmake -S /tmp/zenoh-cpp -B /tmp/zenoh-cpp/build -G Ninja -DCMAKE_CXX_COMPILER=clang++ \
        -DCMAKE_C_COMPILER=clang -DZENOHCXX_ENABLE_TESTS=OFF -DZENOHCXX_ENABLE_EXAMPLES=OFF \
    && cmake --install /tmp/zenoh-cpp/build && rm -rf /tmp/zenohc.zip /tmp/zenoh-cpp

# A tested release build installed to /opt/poseidon. Not published.
FROM toolchain AS build
COPY . /src
WORKDIR /src
RUN cmake --preset release && cmake --build --preset release \
    && ctest --test-dir build/release --output-on-failure && cmake --install build/release

# Core, Forge and the prebuilt plugins. Extra plugins are mounted, see deploy/compose.yaml.
FROM ubuntu:${UBUNTU} AS runtime
COPY --from=toolchain /usr/local/lib/libzenohc.so /usr/local/lib/
RUN apt-get update && apt-get install -y --no-install-recommends libprotobuf32t64 libyaml-cpp0.8 \
    && rm -rf /var/lib/apt/lists/* && ldconfig
COPY --from=build /opt/poseidon /opt/poseidon
ENV PATH=/opt/poseidon/bin:$PATH
# Where the Core keeps its restart record. deploy/compose.yaml mounts a volume here.
RUN install -d -o ubuntu /var/lib/poseidon/state
USER ubuntu
# Where the CLI keeps its station's ID. deploy/compose.yaml mounts a volume here.
RUN mkdir -p /home/ubuntu/.config/poseidon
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
