# Poseidon Core

A behavior-tree robot autonomy runtime. So far: the plugin contracts in Forge, the engine, the
plugin loader, YAML missions, a simulated vehicle, four behaviors, an API on Zenoh and the
`poseidon` command-line client. `docs/architecture.md` is the system as built, `docs/semantics.md`
what the engine promises a node, and `docs/decisions/` every decision with its reason.

## Demo

```sh
# If you are not user 1000, first: export DEMO_UID=$(id -u)
docker compose -f demo/compose.yaml up --build
```

Flies `demo/mission.yaml` headless in the simulator set up by `demo/platform.yaml`, and writes
`demo/out/track.csv` and `demo/out/track.png`. The first build takes 5 to 10 minutes. The mission's
`DriftFor` and `LoiterFor` are saved subtrees from `demo/trees/`, mounted as the tree library. Edit
any of them and run it again: only a change in `libs/`, `plugins/` or `apps/` builds the Core again.
That build runs the tests that do not need `demo/` or `deploy/`: `cmake --workflow --preset dev`
runs them all. `PLATFORM=fault.yaml` in front gives it a small battery: the mission turns for home by
its own tree. `MISSION=guide/home.yaml PLATFORM=slow.yaml` is a failure that no mission here plans for:
it runs out of time, and the fallback tree `demo/fallback.yaml` brings the vehicle home.

![The demo track: a waypoint, a drift area, a survey leg with the payload on and a loiter circle](docs/demo-track.png)

A surface vehicle flies `demo/surface.yaml`. Its picture has no depth chart:

```sh
MISSION=surface.yaml PLATFORM=surface-platform.yaml \
  docker compose -f demo/compose.yaml up
```

A torpedo-shaped vehicle flies `demo/tag.yaml`: it searches for a vessel that wanders about, chases it until it has
been within 10 m of it for 3 s, and comes home. Set `MISSION=tag.yaml PLATFORM=tag-platform.yaml` in the same way.

### Scout and tag

```sh
export DEMO_UID=$(id -u)
docker compose -f demo/compose.yaml run --rm --build scout-and-tag
```

Two surface scouts and an underwater chaser look for a vessel that wanders about, each with a Core of its own. A
scout that sees it stays with it and shares where it is. The chaser circles under water until then, goes after the
scouts' reports, tags the vessel and comes home. It takes about three minutes, by the clock, and ends with a
picture in `demo/out/scout-and-tag/track.png`. The missions, the platform files and the script that flies them are in
`demo/scout-and-tag/`.

![Two scouts find a target, and the chaser goes there and tags it](docs/demo-scout-and-tag.png)

`demo/scout-and-tag/holoocean/fly.sh` flies the same missions in HoloOcean: see `plugins/holoocean/README.md`.

### Live

`demo/live.sh` is `demo/mission.yaml` live: it serves the Core, then flies it from the `poseidon`
CLI as an operator and a supervisor do. The operator moves a waypoint while the vehicle drives to it.
The supervisor takes control, the operator's next edit is refused, and their stop still stops.

## Develop

Open the folder in VS Code and pick a dev container:

| Container | For | Image stage |
| --- | --- | --- |
| Poseidon Core | Working on Core and Forge | `toolchain` |
| Poseidon Plugins | Writing any plugin type against the installed Forge SDK | `workbench` |

```sh
cmake --workflow --preset dev   # configure, build, test
cmake --workflow --preset ci    # the same with clang-tidy and warnings as errors
cmake --workflow --preset asan  # the same under AddressSanitizer and UndefinedBehaviorSanitizer
cmake --workflow --preset tsan  # the same under ThreadSanitizer
```

The page of Poseidon C2 is TypeScript. This checks its types, runs its tests and builds it:

```sh
docker build -f docker/Dockerfile --target page -o build/page .
```

To work on it, with Node 22 and `protoc`, in `apps/poseidon-c2/page`: `npm ci --ignore-scripts`,
`npm run generate`, then `npm run dev`, which builds `dist/` again after each edit. In a second terminal,
from the repository's root, serve that folder beside the Cores, and reload the page to see an edit:

```sh
docker compose -f deploy/compose.yaml run --rm --service-ports \
  -v "$PWD/apps/poseidon-c2/page/dist:/opt/poseidon/share/poseidon-c2:ro" poseidon-c2
```

The docs site, with a first plugin and a first API client to copy and the references of both, is
`docs/site/`. Build it and open `build/docs/index.html`:

```sh
docker build -f docker/Dockerfile --target docs -o build/docs .
```

If `tsan` stops with "incompatible memory layout", the host randomizes addresses too widely for
it: `sudo sysctl vm.mmap_rnd_bits=28` on the host, as CI does.

## Run

```sh
docker compose -f deploy/compose.yaml up --build                 # serves the API, port 7447
docker compose -f deploy/compose.yaml run --rm poseidon trees    # the CLI, in a second terminal
```

It also serves Poseidon C2, the operator station, on http://localhost:8600, to this machine only. The
page has every robot of `deploy/config/team.json5` that was heard: where it is on a globe that turns
flat as you zoom in, its track, its mission, the tree that flies with the status of each node as it
changes, who holds control, its faults, each value with its age, and a button that stops it. After a
failure it steps back through the ticks of the last minute, with the tree and the values as they were.
"Build a mission" puts a new mission together from the nodes that the robot has. It cannot save it yet.
The map needs no internet. Its coast is rough and not for navigation. A stop is "not confirmed" until
the robot says so. Like `poseidon stop` it is no emergency stop: that is the platform's. Two tabs can be
open at once.

| `poseidon` | Does |
| --- | --- |
| `cores` | Lists every Core that answers, and says so when they are fewer than the client file lists. `--core <name or id>` in front of a command picks one. With one Core it is not needed |
| `nodes`, `types` | List the node types with their ports, and the structs and enums a port can take with their fields and defaults |
| `trees [--all]` | Lists the newest revision of each saved tree, and how many older ones it has. `--all` lists them all, newest first, and says which is the hand-written file's and which have edits |
| `check <file>` | Says whether the Core would take a mission file, and if not, which node is wrong. It saves nothing, and needs no control |
| `save <file>` | Saves a mission file as the newest revision of its tree. It must compile. A subtree it names without a hash is pinned to the revision that is the newest now, and one written `name@hash` stays that one. In compose: `run --rm -T poseidon save /dev/stdin < demo.yaml` |
| `get <tree>` | Prints the mission file of a saved tree, to edit and save again. Its subtrees are pinned, `LoiterFor@4c48...`: take the `@` and the hash off to use the newest. Edits by `set`, `insert` and `remove` are not in it |
| `delete <name>` | Takes the name of a saved tree away, with the edits of its revisions. No list has them any more, and a tree that is pinned to one still starts. It erases nothing: until a `clean --erase`, `get` prints the file of each by the whole hash that `delete` names. Not while it flies, or while a file in `deploy/trees/` has the name, uses it or cannot be read |
| `clean [--erase]` | Lists the saved revisions that nothing needs, with their sizes and why, and with `--erase` then erases what it listed, for good. Older revisions of a mission go too. What stays is the newest of each name, what a file in `deploy/trees/` or a mission with edits uses, the mission that a restart interrupted, and all that those are pinned to. A file put in `deploy/trees/` counts from the next start of the Core. Not while anything flies, and only for who holds control or has the right to `library/clean`, also to list |
| `start <tree> [input=value]... [--watch]` | Starts a saved mission, by name, which is its newest revision, by `name@hash`, of which the first digits do, or by library ID, which holds only until the Core restarts. A tree with inputs takes their values here, written as for `set`: `poseidon tree` lists the inputs. One with a default or an `optional` type can be left out. `--watch` follows it to its end and exits 0 only if it succeeded |
| `stop` | Ends the mission, or the fallback tree. It is no emergency stop: that is the platform's. With no answer it says after 2 s that the stop is not confirmed yet, and goes on trying, also when the link is gone and comes back. It gives up after about 10 s if it never reached the robot, and after 30 s if it did |
| `keys` | Lists the vehicle's telemetry and commands, each a key with its type and what it means |
| `read [key]...` | Prints what these keys hold now, and how old that is: `read nav.position engineering.battery`. Without a key, all of them |
| `track <key>... [--every=seconds]` | Writes the flight as CSV, or the next one if nothing flies, until it ends: `track nav.position nav.depth > track.csv`. A row a second, or as often as `--every` says, with the time, the keys and the running behavior, in the columns of a headless flight. If the mission fails, the track goes on to the end of the fallback flight. `demo/plot.py` draws it over the file that `poseidon get` prints. Exits 0 if the mission succeeded |
| `failure [--ticks=number]` | Prints the last minute of the last mission that failed: each node that changed and what its ports held then. `--ticks` prints only the last so many |
| `state`, `watch [--every=seconds] [key]...` | `state` prints how the mission stands: why it failed, what came of a restart that interrupted it, the robot's role, who holds control, the values it was started with, and its outputs once it has succeeded. `watch` follows the summary and every change event. A node goes by its path and its type, `10/3 LoiterFor/LocalLoiter`: node 3 of the subtree that node 10 uses. With keys, `watch` also prints what they hold, once a second or as often as `--every` says, and the age of a value older than a second |
| `tree <mission>` | Prints a saved mission: its revision, its inputs, and every node with its path and the ports it binds. Below a node that uses a subtree are the subtree's own |
| `fallback` | Prints the fallback tree in the same way: what flies when a mission fails, unless the mission's file says `fallback: none`. It is the platform file's, so it has no revision and `set` does not change it |
| `set <mission> <node> <port=value>...` | Binds ports of a node. A value is written as in a mission file, and as `tree` prints it: `speed=2`, `'target={north: 30, east: 20}'` for a struct, `dwell=90s`. `'target=$nav.position'` binds a blackboard key (quoted, for the shell), `speed` alone or `'speed=~'` its default, and `'label=$$text'` is the string `$text`, quoted because a shell reads `$$` as its own process ID. Only the fields of a struct you name change: `'target={north: 70}'` keeps east as it is. A field is taken away with `~`: `'level={altitude: 5, depth: ~}'`. A port on a key, or not set on the node, has no other fields to keep, so there a struct is written whole. A list is always written whole, and a field left out of one of its structs takes the type's default. Prints the node as `tree` does. A value that is not of the port's type, or a port the node lacks, is refused before anything is sent. `tree` shows a file's binding to a port its node lacks as `?`, and a value that does not fit with `(does not fit float)` after it. Live if the mission is running. A value the port does not take, `speed=-3`, is refused with the reason and changes nothing. A node inside a subtree is set through the node that uses it, and the refusal has the command |
| `insert <mission> <parent> <position> <type> [port=value]...` | Adds a node, or a saved subtree by its name, among a parent's children, counted from 0. `end` puts it last. A struct's fields left out take the type's defaults, as in a mission file: `poseidon types` lists them. Prints what it added |
| `remove <mission> <node>` | Removes a node with everything below it |
| `take`, `pass <name>`, `release` | Take control, pass it on to another operator, or give it up. Only who holds control, or has a right to it in the authority file, starts, edits, saves, deletes and cleans. Everyone stops, always |
| `key` | Makes a secret, and the key that checks it, to prove your name with. Asks no Core |

Who you are is a name in the Core's authority file, `deploy/config/authority.yaml`: `--as lead` in
front of a command, or `POSEIDON_AS`. In compose you are `station-1`, and `POSEIDON_AS=lead` in front
of the whole command makes you another. So the first mission after a start of the Core is `take`, then
`start demo`. Give every machine a name of its own: who shares a name shares control.

The demo's file says `trust_names: true`, so a name is believed, whoever says it. For real robots, prove
it. `poseidon key` prints a secret and a key. The secret stays with you, in `POSEIDON_SECRET`. The key
goes beside your name in the authority file of each robot, which is safe to commit:
`- { name: lead, role: supervisor, key: 1f8a... }`. Take `trust_names` out and restart the Core. It
then starts only if every name that may command has a key. A stop never needs one. Poseidon C2 cannot
prove a name yet (#669): on such a Core it watches and stops.

| Who | May |
| --- | --- |
| Anyone, listed or not | Read, and stop |
| An `operator` | Take control when nobody holds it, or when the holder has been silent for `lease_seconds`. If the file has a `succession`, only the operators on it take over from a silent holder |
| A `supervisor` | The same, and take control from an operator at any time |
| Who has rights in the file | What `act` lists at any time, and what `act_alone` lists once nobody has been in control for `alone_after_seconds`. The file explains both |

A holder that comes back has control as before, unless somebody took it. Every command but `cores`
renews the lease, and `watch` and `start --watch` do for as long as they run. A Core whose platform
file names no `authority` file takes reads and stops only.

A command that changes something names the Core it did it to: `auv1: stopped`. A refusal or a missing
answer names it too, whatever the command: `poseidon: auv1: refused, busy: ...`.

For two Cores, each with a vehicle of its own:

```sh
docker compose -f deploy/compose.yaml --profile team up --build
export CLIENT=team.json5    # in a second terminal: the CLI reaches every Core of the team
docker compose -f deploy/compose.yaml run --rm poseidon --core auv2 trees
```

```mermaid
flowchart LR
  cli["poseidon<br/>team.json5: one endpoint per Core"]
  cli -->|"poseidon-core:7447"| a["Core auv1<br/>its own router"]
  cli -->|"second-core:7447"| b["Core auv2<br/>its own router"]
```

Every Core is its own Zenoh router, so each is reached when the other is down. A new Core needs its
endpoint in `deploy/config/team.json5`, or the CLI does not find it. Without `CLIENT` the CLI knows
the first Core only. Stop both with `--profile team down`: a plain `down` leaves the second one
flying. A simulated radio joins the two, and each logs whom it hears: `link rf: hears robot 2`. A mission
reads a shared key of the other by its role, `$peer.scout.<key>`, and who is in the team from
`$team.peers`. The rest is the Team milestone (ADR 0002).

| With `team.json5`, when | You see |
| --- | --- |
| A command has no `--core` | It is refused, also when only one Core answers: a stop meant for one robot never stops another |
| The robot you name is down | `no Core is 'auv2'`, after 5 s, which is how long the CLI waits for a slow link |
| Another robot is out of reach or frozen | Each command to yours takes about 2 s longer, and `cores` says that 1 of the 2 answered |

From outside the containers they are ports 7447 and 7448, open on every network interface of this
machine and without authentication: whoever reaches a port can say it is the supervisor. Use a trusted
network only ([SECURITY.md](SECURITY.md)). To keep them on this machine, write
`127.0.0.1:7447:7447` and `127.0.0.1:7448:7447` in `deploy/compose.yaml`.

The image ships Core with the prebuilt plugins. To add a plugin, put its `.so` in
`deploy/plugins/`, which is mounted at `/opt/poseidon/lib/poseidon/plugins/extra`. Core loads
every `.so` in the plugin directory and below it, and refuses to start if any plugin is refused.
`core: { plugins: <name> }` in the platform file picks another directory beside that one, and the
Core prints the one it loaded.

A surface vehicle has no depth, and its own plugin directory, `surface`. Put a plugin for it in
`deploy/surface/`, which is mounted there. Its platform file names that directory, and its missions
and its fallback tree leave `level` out (`docs/platform.md`):

```sh
PLATFORM=surface.yaml docker compose -f deploy/compose.yaml up --build
```

Every content a saved tree ever had is a revision, `demo@3fa9c2`. A tree with an `interface` is a
subtree: the node that uses it gives its inputs their values, or a start does,
`poseidon start LoiterFor 'center={north: 30}' 'level={depth: 3}' seconds=60`.
Add one with `poseidon save`, or put its `.yaml` in `deploy/trees/`, mounted at
`/var/lib/poseidon/trees`: the Core saves the files there when it starts. Revisions are kept in
`revisions/` of the platform file's `state` folder. While a file is in `deploy/trees/`, its name means
that file, so an older one put back is the newest again. A file that is refused or does not compile
holds its name too: a start says what is wrong, and older revisions start by `name@hash`. A file
whose `tree:` cannot be read has the name of the file. What you `save` over it stays the newest
until the file changes. Edits (`set`, `insert`, `remove`) last until the Core restarts. A mission
uses any saved tree as a node, by its name, or by `name@hash`, as `trees` prints it, for one
revision. A headless run and the fallback tree know names only, and only the files. `POSEIDON_TREES`
points Core at another directory. The file format is in
`libs/core_yaml/include/poseidon/core/yaml.hpp`.

`names/` beside it says what each name means. A `library/` there is from an older Core and is not
read. Save again what you want from it, then take it away. In compose, `docker compose -f
deploy/compose.yaml cp poseidon-core:/var/lib/poseidon/state/library old` copies it out. The Core
erases no revision by itself: `poseidon clean` does when you ask. When less than 64 MiB or 1,000
files are left on the disk of the `state` folder, a save is refused and says so: that room is for
the record of what flies. Take a file out of `deploy/trees/`, and after the next start its name
means nothing. Its newest revision is kept, and listed by `name@hash`, until `poseidon delete
<name>`.

| Command | Does |
| --- | --- |
| `poseidon-core` | Prints the catalog of nodes, saved trees and platform I/O |
| `poseidon-core <platform.yaml>` | Serves the API on Zenoh until stopped: a client lists the catalog and the saved trees, starts and stops a mission, and follows the summary and the change events. The file names the Core and who may command it, `core: { id: <uuid>, name: auv1, authority: authority.yaml }`. `ZENOH_CONFIG` names a Zenoh configuration file. Keys and messages are in `triton.proto` |
| `poseidon-core <mission.yaml> <track.csv> [<platform.yaml>] [<input>=<value>]...` | Flies the mission to its end, with the values given for its inputs, then the fallback tree if it failed, and records the track: the time, the keys the platform file lists with `core: { track: [nav.position, nav.depth] }`, and the running behavior. With no `track` there is no position in it. A node of the track is named as everywhere: `mission` or `fallback`, its path and its type. Beside it goes a record of the trees as flown, with the nodes of each subtree below the node that uses it (`track.csv.yaml`). It is no mission file: to fly again, fly the mission's own. Exits 0 if the mission succeeded |

## Write a plugin

A plugin is a shared library that registers node classes, platform I/O and links in one
`POSEIDON_PLUGIN` block. It links only Forge. The docs site's guide goes from an empty folder to a
tested plugin in a running Core, `docs/site/first-plugin.rst`. In short:

| To | Write |
| --- | --- |
| Pick the kind of node | Derive from `Action` (`on_tick`, and `on_start` and `on_stop` when it has something to set up or put back), `Condition` (`evaluate`) or `Decorator` (`tick`, with `ctx.tick_child()`). The composites are the Core's own: `Sequence`, `Fallback` and `Parallel` |
| Declare a port | An `In<T>` or `Out<T>` member, given `this`, a name and a description. The catalog is read off the members, in the order they are declared |
| Make an input optional | `In<std::optional<T>>`. A tree may leave it unbound, and it reads `std::nullopt` |
| Know how fresh an input is | `const auto fix = fix_.sample(ctx)`: `fix.value` points to the value or is null, `fix.age` is in seconds, and when `fix.tick` differs from the last one this run saw, the value is new. "How fresh a value is" on the docs site has each case |
| Read every sample, not only the latest | The Io declares the key as a list and pushes once per tick. "Every sample" on the docs site has the code |
| Give a default | A fourth argument: a `T` (`In<double> speed_{this, "speed", "m/s", 1.0}`), or a key (`poseidon::Ref{"nav.speed"}`). An `Out` takes only a key |
| Refuse a bad value | A check as the last argument: `In<double> radius_{this, "radius", "metres", above_zero}`. The Core asks it before the node reads, and never of an empty optional |
| Carry your own type | A plain struct or enum, then `POSEIDON_STRUCT` or `POSEIDON_ENUM`. A field a mission leaves out takes its C++ default (`double high = 0;`), also when the port has a default of its own: a literal replaces the port's default whole. A number whose default is `quiet_NaN()` must be written. `POSEIDON_DECIMALS` says how exact another robot gets a number. The rules are at the top of `value.hpp` |
| Remember what is done | A `State<T>` member: `State<int> line_{this};`, then `++*line_`. The Core clears it for each run, and keeps it when a mission is edited or picks up after a failure. Anything else goes in a plain member that `on_start` sets |
| Share ports between nodes | A plain class with a `Node*` constructor that holds the ports, kept as a member. See `Pilot` in `plugins/behaviors` |
| Test a node | `NodeTest<AtLeast> node;`, from `poseidon/node_test.hpp`, sets its inputs, ticks it and reads its outputs without a Core: `plugins/example/tests/node_test.cpp`. "Testing a node" on the docs site has more |

A check is a function over the port's `Value` that returns words to follow "must be", or nothing
when the value is fine:

```cpp
std::string_view above_zero(const poseidon::Value& value) {
  return std::get<double>(value) > 0 ? "" : "above zero";
}
```

The contracts are five headers in `libs/forge/include/poseidon/`: `value.hpp`, `node.hpp`,
`io.hpp`, `link.hpp` and `registry.hpp`. `node_test.hpp` beside them is for tests. Forge knows no vehicle: the keys and types a vehicle's Ios and behaviors share are a domain header, such as `plugins/marine/include/marine/platform.hpp` with `marine::LocalPosition2D` (link `Poseidon::marine`, see `docs/platform.md`). In the Poseidon Plugins container, copy `plugins/example/` and build
it on its own:

```sh
cmake -S . -B build -G Ninja && cmake --build build
```

In a mission file a struct is a map, and a field left out takes its C++ default:
`ports: { value: $depth, band: { high: 20 } }`. `libs/core_yaml/include/poseidon/core/yaml.hpp`
has how every type is written.

## Layout

| Path | Holds |
| --- | --- |
| `libs/forge/` | `libposeidon_forge.so`, the only thing a plugin of the repository links, but for the link `zenoh` |
| `apps/poseidon-core/` | The runtime executable |
| `libs/core_engine/` | The engine and the plugin loader |
| `libs/core_library/` | What outlives the Core. The mission library: revisions, pins, `save` and the files that keep them. The one owner of the state folder, with the restart record |
| `libs/core_team/` | The links to other robots, and the frame that crosses them |
| `plugins/standard/` | The standard decorators and `StaySilent`, prebuilt into the image |
| `plugins/example/` | The plugins of the docs site's guide, to copy: the smallest one, a winch with its own Io, and a link. Not in the image |
| `plugins/sim/` | The simulated vehicle, underwater or on the surface, prebuilt into the image. See `docs/platform.md` |
| `plugins/zenoh/` | The link `zenoh`: robots on a network hear each other. Prebuilt into the image. See `docs/platform.md` |
| `plugins/holoocean/` | A vehicle in HoloOcean: the platform adapter and the bridge beside the simulator. Not in the image |
| `plugins/marine/` | The marine domain: the header of keys and types that the plugins of every vehicle at sea share. Not loaded by the Core |
| `plugins/uuv/` | The UUV domain: the marine one and depth. Not loaded by the Core |
| `plugins/behaviors/` | MoveToWaypoint, Drift and Loiter, each for a latitude and longitude (`Global...`) and for metres (`Local...`), RunPayload, TagContact, and the checks PlatformReady, BatteryAboveReserve, ContactReported and those of an area, `GlobalInsideArea` and `GlobalOutsideArea` with their `Local` twins, built for an underwater and for a surface vehicle, and InsideDepthBand for an underwater one, prebuilt into the image |
| `libs/core_yaml/` | Mission and platform files |
| `libs/triton/` | The API's messages, one `.proto` file |
| `libs/core_api/` | The API server: Triton over Zenoh, answered on a thread of its own |
| `libs/triton_zenoh/` | The client's half of the API: discovery, request headers, timeouts, retries |
| `apps/poseidon-cli/` | `poseidon`, the command-line client |
| `apps/poseidon-c2/` | `poseidon-c2`, the operator station (ADR 0022): passes Triton between a web page and the robots. The page is in `page/` |
| `demo/` | The demo mission, one for a surface vehicle, their subtrees, its fallback tree, its ocean, the missions of the docs site's guide, its first API client in Python and in C++ (`client/`), a team of three (`scout-and-tag/`), the plot script and the compose file that runs them |
| `docs/site/` | The docs site: Sphinx pages, the Forge reference read from the headers and the API reference read from `triton.proto` |
| `docker/Dockerfile` | Stages `compiler`, `toolchain`, `licenses`, `page`, `build`, `test`, `runtime`, `demo`, `workbench`, `docs` |
| `deploy/compose.yaml` | Serves the `runtime` image with the plugin and tree library mounts, with Poseidon C2, and runs the CLI against it |
