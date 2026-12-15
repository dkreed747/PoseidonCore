# Poseidon Core

A behavior-tree robot autonomy runtime. So far: the plugin contracts in Forge, the engine, the
plugin loader, YAML missions, a simulated vehicle, three behaviors, an API on Zenoh and the
`poseidon` command-line client. Decisions and pain points
are in `docs/log.md`.

## Demo

```sh
docker compose -f demo/compose.yaml up --build   # DEMO_UID=$(id -u) first if you are not user 1000
```

Flies `demo/mission.yaml` headless in the simulator set up by `demo/platform.yaml`, and writes
`demo/out/track.csv` and `demo/out/track.png`. The mission's `DriftFor` and `LoiterFor` are saved
subtrees from `demo/trees/`, mounted as the tree library. Edit any of them and run it again.
`PLATFORM=fault.yaml` in front injects a fault: the mission fails and `demo/fallback.yaml`
brings the vehicle home.

![The demo track: a waypoint, a drift area and a loiter circle](docs/demo-track.png)

```sh
demo/live.sh
```

The same mission live: serves the Core, then lists, starts, watches and stops from the `poseidon`
CLI, as an operator does.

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
docker compose -f deploy/compose.yaml up --build                 # serves the API, port 7447
docker compose -f deploy/compose.yaml run --rm poseidon trees    # the CLI, in a second terminal
```

`deploy/config/` holds the platform file, which names the Core, and the Zenoh configuration of
both ends.

| `poseidon` | Does |
| --- | --- |
| `cores` | Lists every Core that answers. `--core <name or id>` in front of a command picks one. With one Core it is not needed |
| `nodes`, `trees` | List the node types with their ports, and the saved trees |
| `start <tree> [--watch]` | Starts a saved mission, by name or library ID. `--watch` follows it to its end and exits 0 only if it succeeded |
| `stop` | The operator's stop: ends the mission, or the fallback tree |
| `state`, `watch` | Print the mission's state once, or follow the summary and every change event |

The image ships Core with the prebuilt plugins. To add a plugin, put its `.so` in
`deploy/plugins/`, which is mounted at `/opt/poseidon/lib/poseidon/plugins/extra`. Core loads
every `.so` in the plugin directory and below it, and refuses to start if any plugin is refused.
`POSEIDON_PLUGINS` points it at another directory.

To add a saved tree, put its `.yaml` in `deploy/trees/`, mounted at `/var/lib/poseidon/trees`. A
mission uses a saved subtree as a node, by its name. `POSEIDON_TREES` points Core at another
directory, and `TREES=<directory>` in front of `docker compose` mounts another one. The file format
is in `libs/core_yaml/include/poseidon/core/yaml.hpp`.

| Command | Does |
| --- | --- |
| `poseidon-core` | Prints the catalog of nodes, saved trees and platform I/O |
| `poseidon-core <platform.yaml>` | Serves the API on Zenoh until stopped: a client lists the catalog and the saved trees, starts and stops a mission, and follows the summary and the change events. The file names the Core, `core: { id: <uuid>, name: auv1 }`. `ZENOH_CONFIG` names a Zenoh configuration file. Keys and messages are in `triton.proto` |
| `poseidon-core <mission.yaml> <track.csv> [<platform.yaml>]` | Flies the mission to its end, then the fallback tree if it failed, and records the track. Beside it goes the mission as flown, subtrees expanded (`track.csv.yaml`). Exits 0 if the mission succeeded |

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
| `plugins/behaviors/` | MoveToWaypoint, Drift, Loiter and the PlatformReady guard, prebuilt into the image |
| `libs/core_yaml/` | Mission and platform files |
| `libs/triton/` | The API's messages, one `.proto` file |
| `libs/core_api/` | The API server: Triton over Zenoh, answered on the tick thread |
| `libs/triton_zenoh/` | The client's half of the API: discovery, request headers, timeouts, retries |
| `apps/poseidon-cli/` | `poseidon`, the command-line client |
| `demo/` | The demo mission, its subtrees, its fallback tree, its ocean, the plot script and the compose file that runs them |
| `docker/Dockerfile` | Stages `toolchain`, `build`, `runtime`, `demo`, `workbench` |
| `deploy/compose.yaml` | Serves the `runtime` image with the plugin and tree library mounts, and runs the CLI against it |
