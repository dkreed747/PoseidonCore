# One file, four images: toolchain (Core dev container and CI), runtime (deployment), demo
# (runtime plus a plot), workbench (plugin dev container). Two more stages are built by name:
# test, every test on the release build, and docs, the site as files. Every third-party version is
# an ARG here, and every downloaded archive is checked against a sha256 below.
ARG UBUNTU=26.04
ARG ZENOH=1.10.2
ARG RUFF=0.17.7

# Compiler, clang's linters and third-party libraries. No Poseidon code.
FROM ubuntu:${UBUNTU} AS compiler
ARG ZENOH
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates clang clang-format clang-tidy cmake curl gdb git libclang-rt-dev \
        libcpp-httplib-dev libgtest-dev libprotobuf-dev libssl-dev libyaml-cpp-dev llvm ninja-build \
        pkgconf protobuf-compiler shellcheck unzip \
    && rm -rf /var/lib/apt/lists/*
# A new ZENOH needs two new sums, one per machine: `curl -fsSL <url> | sha256sum` with the URL below.
COPY <<EOF /tmp/downloads.sha256
d2da2ac370381d553cb6619abe23549966b80207687ebea6de9c4a491fda5f67  zenohc-x86_64.zip
0fdafdf08cee6f0da361735da159cd6cbe4dfcf351ee578cb0ea9f05ce083b47  zenohc-aarch64.zip
EOF
# Zenoh has no Ubuntu package: its released C library and the header-only C++ API over it.
RUN cd /tmp && arch=$(uname -m) \
    && curl -fsSL -o zenohc-$arch.zip "https://github.com/eclipse-zenoh/zenoh-c/releases/download/${ZENOH}/zenoh-c-${ZENOH}-$arch-unknown-linux-gnu-standalone.zip" \
    && grep " zenohc-$arch.zip\$" downloads.sha256 | sha256sum -c - \
    && unzip -q zenohc-$arch.zip -d /usr/local -x lib/libzenohc.a && ldconfig \
    && git -c advice.detachedHead=false clone -q --depth 1 -b ${ZENOH} \
        https://github.com/eclipse-zenoh/zenoh-cpp /tmp/zenoh-cpp \
    && cmake -S /tmp/zenoh-cpp -B /tmp/zenoh-cpp/build -G Ninja -DCMAKE_CXX_COMPILER=clang++ \
        -DCMAKE_C_COMPILER=clang -DZENOHCXX_ENABLE_TESTS=OFF -DZENOHCXX_ENABLE_EXAMPLES=OFF \
    && cmake --install /tmp/zenoh-cpp/build && rm -rf /tmp/*

# Plus ruff, which has no Ubuntu package either. Apart from the compiler, because the workbench is
# published and ruff's release comes without the licenses of what is compiled into it.
FROM compiler AS toolchain
ARG RUFF
# A new RUFF needs two new sums. Ruff publishes each as `<url>.sha256`.
COPY <<EOF /tmp/downloads.sha256
1dedddb9cf7cf14b1e15192a5b8fc916a0fcab9517ada3a1a861f9cbcdd3a3cf  ruff-x86_64.tar.gz
e89128ab7eee13d3d641b40098146ad7d4171f70bbb11a358838dc019a9dede3  ruff-aarch64.tar.gz
EOF
RUN cd /tmp && arch=$(uname -m) \
    && curl -fsSL -o ruff-$arch.tar.gz "https://github.com/astral-sh/ruff/releases/download/${RUFF}/ruff-$arch-unknown-linux-gnu.tar.gz" \
    && grep " ruff-$arch.tar.gz\$" downloads.sha256 | sha256sum -c - \
    && tar --no-same-owner -xzf ruff-$arch.tar.gz -C /usr/local/bin --strip-components 1 \
    && rm -rf /tmp/*

# The licenses of libzenohc.so, whose release zip has none: Zenoh's own, those of the Rust crates
# compiled into it, and the Rust standard library's. crates.txt lists the crates it links, with
# each one's license and where its source is: --features has what Zenoh's release.yml adds to the
# defaults. lz4_flex is MIT only and has its text in its repository alone. The last lines fail the
# build if another crate comes without its text and does not offer Apache-2.0, which is in LICENSE.
# Ubuntu's packages bring theirs in /usr/share/doc.
FROM ubuntu:${UBUNTU} AS licenses
ARG ZENOH
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates cargo curl git \
    && rm -rf /var/lib/apt/lists/*
RUN target=$(uname -m)-unknown-linux-gnu && mkdir -p /licenses/crates \
    && git -c advice.detachedHead=false clone -q --depth 1 -b ${ZENOH} \
        https://github.com/eclipse-zenoh/zenoh-c /tmp/zenoh-c && cd /tmp/zenoh-c \
    && cp LICENSE NOTICE.md /licenses \
    && cp /usr/share/doc/libstd-rust-*-dev/copyright /licenses/rust-std \
    && cargo fetch -q --locked --target $target \
    && cargo tree --locked --target $target -e normal --prefix none --no-dedupe \
        --features shared-memory,unstable -f '{p} | {l} | {r}' >/tmp/crates.txt \
    && sort -u /tmp/crates.txt >/licenses/crates.txt \
    && cd ~/.cargo/registry/src/*/ && find . -type f \( -iname 'licen[sc]e*' -o -iname 'copying*' \
        -o -iname 'copyright*' -o -iname 'notice*' -o -iname 'unlicense*' \) \
        -exec cp --parents -t /licenses/crates {} + \
    && lz4=$(echo lz4_flex-*) && commit=$(grep -oE '[0-9a-f]{40}' $lz4/.cargo_vcs_info.json) \
    && mkdir /licenses/crates/$lz4 && curl -fsSL -o /licenses/crates/$lz4/LICENSE \
        "https://raw.githubusercontent.com/PSeitz/lz4_flex/$commit/LICENSE" \
    && grep -v 'Apache-2.0' /licenses/crates.txt | while read -r name version _; do \
        find "/licenses/crates/$name-${version#v}" -type f -size +0 | grep -q . \
            || { echo "No license text: $name $version"; exit 1; }; done

# The page of Poseidon C2, built, type-checked and tested. licenses.md in it has the licenses of what
# is bundled. By itself: docker build -f docker/Dockerfile --target page -o build/page .
FROM ubuntu:${UBUNTU} AS page-build
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        ca-certificates libprotobuf-dev nodejs npm protobuf-compiler \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src/apps/poseidon-c2/page
COPY apps/poseidon-c2/page/package.json apps/poseidon-c2/page/package-lock.json ./
RUN npm ci --no-audit --no-fund
COPY libs/triton/proto /src/libs/triton/proto
COPY apps/poseidon-c2/page ./
RUN npm run generate && npm run check && npm run build
FROM scratch AS page
COPY --from=page-build /src/apps/poseidon-c2/page/dist /

# The programs without the page, so an edited page does not build them again.
FROM ubuntu:${UBUNTU} AS apps
COPY apps /apps
RUN rm -r /apps/poseidon-c2/page

# A tested release build installed to /opt/poseidon. Not published. It takes only what the Core is
# made of, so an edited mission, platform file or docs page builds nothing again. The tests that
# read demo/ and deploy/ stay out with them, or a reader's own mission would fail the build. The
# `test` stage runs them.
FROM compiler AS build
WORKDIR /src
COPY CMakeLists.txt CMakePresets.json LICENSE VERSION ./
COPY libs libs
COPY plugins plugins
COPY --from=apps /apps apps
RUN cmake --preset release && cmake --build --preset release \
    && ctest --test-dir build/release -j "$(nproc)" --output-on-failure --timeout 180 \
    && cmake --install build/release

# Every test, on the build that ships. No image comes from it, so only CI and a release run it:
# docker build -f docker/Dockerfile --target test .
FROM build AS test
COPY . .
# Without demo/ the configure leaves out the very tests this stage is for.
RUN test -d demo && cmake --preset release && cmake --build --preset release \
    && ctest --test-dir build/release -j "$(nproc)" --output-on-failure --timeout 180

# Core, Forge and the prebuilt plugins. Extra plugins are mounted, see deploy/compose.yaml.
FROM ubuntu:${UBUNTU} AS runtime
COPY --from=compiler /usr/local/lib/libzenohc.so /usr/local/lib/
COPY --from=licenses /licenses /usr/local/share/doc/zenohc
RUN apt-get update && apt-get install -y --no-install-recommends \
        libcpp-httplib0.26 libprotobuf32t64 libssl3t64 libyaml-cpp0.8 \
    && rm -rf /var/lib/apt/lists/* && ldconfig
COPY --from=build /opt/poseidon /opt/poseidon
COPY --from=page / /opt/poseidon/share/poseidon-c2
ENV PATH=/opt/poseidon/bin:$PATH
# Where the Core keeps the saved missions and its restart record, and where simulated links meet.
# deploy/compose.yaml mounts a volume at each.
RUN install -d -o ubuntu /var/lib/poseidon/state /var/lib/poseidon/links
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

# The compiler plus the installed Forge SDK, for building plugins out of tree.
FROM compiler AS workbench
COPY --from=licenses /licenses /usr/local/share/doc/zenohc
COPY --from=build /opt/poseidon /opt/poseidon
ENV CMAKE_PREFIX_PATH=/opt/poseidon

# The docs site. Stands alone, so a page is built in seconds and no other image carries Sphinx.
FROM ubuntu:${UBUNTU} AS site
RUN apt-get update && apt-get install -y --no-install-recommends \
        doxygen furo libprotobuf-dev protobuf-compiler python3-breathe python3-protobuf \
        python3-sphinx-copybutton \
    && rm -rf /var/lib/apt/lists/*
COPY . /src
WORKDIR /src
RUN sphinx-build -W --keep-going docs/site build/site

# Only its files: docker build -f docker/Dockerfile --target docs -o build/docs .
FROM scratch AS docs
COPY --from=site /src/build/site /
