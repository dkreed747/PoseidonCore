# Poseidon Core

A behavior-tree robot autonomy runtime. So far: build, checks, containers, the plugin contracts
in Forge, the engine, the plugin loader and the standard decorators. Decisions and pain points are in `docs/log.md`.

## Develop

Open the folder in VS Code and pick a dev container:

| Container | For | Image stage |
| --- | --- | --- |
| Poseidon Core | Working on Core and Forge | `toolchain` |
| Poseidon Plugins | Writing any plugin type against the installed Forge SDK | `workbench` |

```sh
cmake --workflow --preset dev   # configure, build, test
cmake --workflow --preset ci    # the same with clang-tidy and warnings as errors
```

## Run

```sh
docker compose -f deploy/compose.yaml up --build
```

The image ships Core with the prebuilt plugins. To add a plugin, put its `.so` in
`deploy/plugins/`, which is mounted at `/opt/poseidon/lib/poseidon/plugins/extra`. Core loads
every `.so` in the plugin directory and below it, prints the catalog, and refuses to start if
any plugin is refused. `POSEIDON_PLUGINS` points it at another directory.

## Write a plugin

A plugin is a shared library that registers nodes and platform I/O in one `POSEIDON_PLUGIN`
block. The contracts are four headers in `libs/forge/include/poseidon/`: `value.hpp`, `node.hpp`,
`io.hpp` and `registry.hpp`. In the Poseidon Plugins container, copy `plugins/example/` and
build it on its own:

```sh
cmake -S . -B build -G Ninja && cmake --build build
```

## Layout

| Path | Holds |
| --- | --- |
| `libs/forge/` | `libposeidon_forge.so`, the only thing a plugin links |
| `apps/poseidon-core/` | The runtime executable |
| `libs/core_engine/` | The engine and the plugin loader |
| `plugins/standard/` | The standard decorators, prebuilt into the image |
| `plugins/example/` | The smallest plugin, to copy. Not in the image |
| `plugins/sim/` | The simulated vehicle, prebuilt into the image. See `docs/platform.md` |
| `plugins/behaviors/` | MoveToWaypoint, Drift and Loiter, prebuilt into the image |
| `docker/Dockerfile` | Stages `toolchain`, `build`, `runtime`, `workbench` |
| `deploy/compose.yaml` | Runs the `runtime` image with the plugin mount |
