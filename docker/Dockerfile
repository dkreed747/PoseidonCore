# One file, four images: toolchain (Core dev container and CI), runtime (deployment), demo
# (runtime plus a plot), workbench (plugin dev container). A fifth stage, docs, is the site as
# files. Every third-party version is an ARG here, and every downloaded archive is checked against
# a sha256 below.
ARG UBUNTU=26.04
ARG ZENOH=1.10.2
ARG RUFF=0.17.7

# Compiler, linters and third-party libraries. No Poseidon code.
FROM ubuntu:${UBUNTU} AS toolchain
ARG ZENOH
ARG RUFF
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates clang clang-format clang-tidy cmake curl gdb git libclang-rt-dev \
        libgtest-dev libprotobuf-dev libssl-dev libyaml-cpp-dev llvm ninja-build protobuf-compiler \
        shellcheck unzip \
    && rm -rf /var/lib/apt/lists/*
# A new ZENOH or RUFF needs four new sums, one per file and machine: `curl -fsSL <url> | sha256sum`
# with the URLs below. Ruff also publishes each as `<url>.sha256`.
COPY <<EOF /tmp/downloads.sha256
d2da2ac370381d553cb6619abe23549966b80207687ebea6de9c4a491fda5f67  zenohc-x86_64.zip
0fdafdf08cee6f0da361735da159cd6cbe4dfcf351ee578cb0ea9f05ce083b47  zenohc-aarch64.zip
1dedddb9cf7cf14b1e15192a5b8fc916a0fcab9517ada3a1a861f9cbcdd3a3cf  ruff-x86_64.tar.gz
e89128ab7eee13d3d641b40098146ad7d4171f70bbb11a358838dc019a9dede3  ruff-aarch64.tar.gz
EOF
# Neither Zenoh nor ruff has an Ubuntu package: Zenoh's released C library and the header-only
# C++ API over it, and ruff's released binary.
RUN cd /tmp && arch=$(uname -m) \
    && curl -fsSL -o zenohc-$arch.zip "https://github.com/eclipse-zenoh/zenoh-c/releases/download/${ZENOH}/zenoh-c-${ZENOH}-$arch-unknown-linux-gnu-standalone.zip" \
    && curl -fsSL -o ruff-$arch.tar.gz "https://github.com/astral-sh/ruff/releases/download/${RUFF}/ruff-$arch-unknown-linux-gnu.tar.gz" \
    && for file in zenohc-$arch.zip ruff-$arch.tar.gz; do \
        grep " $file\$" downloads.sha256 | sha256sum -c - || exit 1; done \
    && tar --no-same-owner -xzf ruff-$arch.tar.gz -C /usr/local/bin --strip-components 1 \
    && unzip -q zenohc-$arch.zip -d /usr/local -x lib/libzenohc.a && ldconfig \
    && git -c advice.detachedHead=false clone -q --depth 1 -b ${ZENOH} \
        https://github.com/eclipse-zenoh/zenoh-cpp /tmp/zenoh-cpp \
    && cmake -S /tmp/zenoh-cpp -B /tmp/zenoh-cpp/build -G Ninja -DCMAKE_CXX_COMPILER=clang++ \
        -DCMAKE_C_COMPILER=clang -DZENOHCXX_ENABLE_TESTS=OFF -DZENOHCXX_ENABLE_EXAMPLES=OFF \
    && cmake --install /tmp/zenoh-cpp/build && rm -rf /tmp/*

# A tested release build installed to /opt/poseidon. Not published.
FROM toolchain AS build
COPY . /src
WORKDIR /src
RUN cmake --preset release && cmake --build --preset release \
    && ctest --test-dir build/release --output-on-failure --timeout 180 && cmake --install build/release

# Core, Forge and the prebuilt plugins. Extra plugins are mounted, see deploy/compose.yaml.
FROM ubuntu:${UBUNTU} AS runtime
COPY --from=toolchain /usr/local/lib/libzenohc.so /usr/local/lib/
RUN apt-get update && apt-get install -y --no-install-recommends libprotobuf32t64 libssl3t64 libyaml-cpp0.8 \
    && rm -rf /var/lib/apt/lists/* && ldconfig
COPY --from=build /opt/poseidon /opt/poseidon
ENV PATH=/opt/poseidon/bin:$PATH
# Where the Core keeps the saved missions and its restart record. deploy/compose.yaml mounts a volume here.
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

# The docs site. Stands alone, so a page is built in seconds and no other image carries Sphinx.
FROM ubuntu:${UBUNTU} AS site
RUN apt-get update && apt-get install -y --no-install-recommends \
        doxygen furo python3-breathe python3-sphinx-copybutton \
    && rm -rf /var/lib/apt/lists/*
COPY . /src
WORKDIR /src
RUN sphinx-build -W --keep-going docs/site build/site

# Only its files: docker build -f docker/Dockerfile --target docs -o build/docs .
FROM scratch AS docs
COPY --from=site /src/build/site /
