# Architecture, as built

What is in this repository today and how the parts meet. `docs/semantics.md` has the rules the
engine keeps, `docs/platform.md` the platform profile and the simulator, and `docs/decisions/` every decision
with its reason. ADRs 0003 to 0008 are accepted and being built: see Build order. ADRs 0009 to 0018
are what the prototype built, and `docs/decisions/defaults.md` the calls Devon has yet to confirm.

**The idea in one line:** clients talk to trees, the Core runs the trees, plugins tell the Core
what it can do.

```mermaid
flowchart LR
  subgraph clients["Clients"]
    cli["poseidon CLI"]
    other["Any Triton client"]
  end
  subgraph core["poseidon-core, one process"]
    api["core_api<br/>Triton over Zenoh"]
    engine["core_engine<br/>blackboard, compiler, tick"]
    yaml["core_yaml<br/>mission and platform files"]
    library["core_library<br/>revisions, save, the state folder"]
    team["core_team<br/>links, frames, ways"]
  end
  subgraph plugins["Plugins, loaded at start"]
    nodes["Nodes<br/>standard, behaviors"]
    ios["Io<br/>sim, holoocean"]
    links["Link<br/>sim"]
  end
  cli --> api
  other --> api
  library -->|"revisions"| api
  api -->|"start, stop, edit"| engine
  engine -->|"events"| api
  yaml -->|"TreeDef"| engine
  engine -->|"tick"| nodes
  ios -->|"telemetry"| engine
  engine -->|"commands"| ios
  ios <--> platform["Platform or simulator"]
  team <-->|"frames"| links
  links <--> robots["Other robots"]
```

## Parts

| Part | Path | Owns | Links |
| --- | --- | --- | --- |
| Forge | `libs/forge` | The plugin contracts: `Node`, `Action`, `Condition`, `Io`, `Link`, `Port`, `Registry`, the type system | The standard library only |
| Engine | `libs/core_engine` | The blackboard, `expand` (subtrees), `compile`, the tick, what flies (a mission, its fallback tree or nothing), the time limit, live edits, the plugin loader, and the recorder that keeps the last minute before a mission failed | Forge |
| Team | `libs/core_team` | The links the platform file names, who is heard over each and how much is lost, the graph of who hears whom with the shortest way to every robot, what every robot last said of itself and its shared keys, the list of peers, the frame that Cores exchange, and which of two copies of a value is newer | Forge |
| Library | `libs/core_library` | A revision and its hash, `save` (pins subtrees, compiles), the one owner of the state folder, with the restart record | Engine, YAML, OpenSSL |
| YAML | `libs/core_yaml` | `from_yaml`, `to_yaml`, the platform file. Strings in and out, no files | Engine, yaml-cpp |
| Triton | `libs/triton` | The API's messages, one `.proto` file, and a Forge type or value as its message and back | Protobuf, Forge |
| API | `libs/core_api` | The Zenoh session, the operations, the summary and events, who holds control, the reply cache | Library, YAML, Triton, Zenoh |
| Client | `libs/triton_zenoh` | Discovery, request headers, timeouts and retries for a client | Triton, Zenoh |
| Core | `apps/poseidon-core` | Startup, the configuration file, the folder of hand-written trees, the serve loop and its clock, the watchdog, the restart policy | API, Library, YAML |
| CLI | `apps/poseidon-cli` | `poseidon`, every operation as a command | Client, Triton, YAML |
| Poseidon C2 | `apps/poseidon-c2` | The operator station: a program that serves a web page, in TypeScript, and passes Triton's bytes between it and the robots (ADR 0022) | Client, cpp-httplib. The page: React, protobuf-es, React Flow, MapLibre |
| Plugins | `plugins/*` | `standard` (decorators, and `StaySilent`), `behaviors`, `sim`, `zenoh` (a link), `holoocean`, `example`, and the domain headers they share, `marine` and, over it, `uuv` | Forge, or a domain header over it. `zenoh` links Zenoh too |

## Startup

```mermaid
flowchart LR
  load["Load plugins<br/>a refusal stops the Core"] --> lib["Read the folder of trees<br/>a bad file is left out"]
  lib --> conf["Read the platform file<br/>Io settings and core:"]
  conf --> make["Make the engine, the Ios the<br/>file names, the fallback tree"]
  make --> save["Read the library,<br/>save the trees that are new"]
  save --> zenoh["Open Zenoh,<br/>declare the API, open the links"]
  zenoh --> rec["Apply the restart policy"]
  rec --> tick["Tick at 10 Hz"]
```

## Threads

| Thread | Does | Meets the tick thread at |
| --- | --- | --- |
| Tick (main) | Applies the API's orders, ticks the tree, sends commands, publishes | |
| API | Reads requests, checks authority, compiles, answers | `Exchange`, one mutex: orders one way, outcomes and a snapshot back |
| Saved state | Does all that is done on the disk of the `state` folder: first which mission flies, then how often the Core has started, which nothing waits for, then saves, deletes and reads | One mutex. The API thread waits for it, 1 s at most for what a request reads and saves, and as long again after a start, a stop or a live edit for the record |
| Watchdog | Ends the process when the tick or the API thread stops beating | An atomic counter each |
| An Io's own | Pushes telemetry | Its own `Ingest`, one mutex |
| A link's own | Asks for the next frame, hands in what it hears | `Team`, one mutex: what this robot shares one way, what others said the other |
| Zenoh's | Receive requests, refuse what is too large or too much | `Exchange`: a stop goes straight to the tick |

CI runs every test under AddressSanitizer with UndefinedBehaviorSanitizer and under
ThreadSanitizer.

## Where the build differs from the design

The design documents were written before the code and deleted on Dec 21, 2026: the ADRs and this
page are what stands. R1 to R17 in an ADR is a finding of their review. These are the differences
that matter to someone who read them.

| Design | Built | Why |
| --- | --- | --- |
| An executor with its own thread and tick source | `Engine::tick(now)`, called by a loop in `main.cpp` | Time is passed in, so a headless flight is repeatable and as fast as the machine |
| A `core_model` library and a tree store | `TreeDef` in the engine, `SavedFiles` for the names and the revisions | It knows no trees, so a database would take the place of one class |
| Subtree expansion inside the compiler | `expand` runs before `compile` | The compiler sees one tree, in which a use is a node with one child |
| A configuration component, settings over the API | The platform file's `core:` map, read at start | No client has needed to change a setting live |
| The Core waits for the platform to report its identity | `id` and `name` in the platform file | No platform reports one yet |
| `Parallel` succeeds on all, any or a subset | On all, or on as many as `successes` says. `failures` ends it on so many failures | Decided, the counts too: ADR 0009, S2 and S5 |
| A live edit keeps a node whose chain of parents is unchanged | It keeps every node whose path and type are still there | The Core holds each node's progress |
| Write-conflict mode is a setting | A running node keeps its command key and a second writer is refused. The next step takes over, and so does a branch that preempts (ADR 0009, rows 10b to 10e and S1) | One rule to learn |
| A `PlatformReady` guard was not in the design | It is in the behaviors plugin | It is a tool for the mission's author, not a guard of the Core (ADR 0006) |
| Typed ports from a closed type system | The value form, type descriptions with defaults and a hash, typed port members, every type in a file, on the wire and in the CLI. A position is a `marine.LocalPosition2D` | Decided: ADR 0004, build order 3 |
| Saving trees, revisions that identify content | The files in the folder are saved under their hash. A client saves over the API. Edits have a count, not a hash, and last until the Core restarts | Decided: ADR 0005 |
| Restart: resume or idle | The mission goes on where it was, or the Core waits | Decided: ADR 0007 |

## Build order

Decided Dec 15, 2026. One PR each unless it passes 1000 lines. Each changes a contract, so each
needs the maintainer's approval.

```mermaid
flowchart LR
  t["1 Values and types"] --> p["2 Typed port members"] --> w["3 Types in YAML and Triton"]
  w --> l["4 Library: hash, save, node paths"] --> a["5 Mission arguments and result"]
  a --> th["6 API thread"] --> au["7 Authority"]
  au --> sm["9 State machine, recovery, resume"]
```

| # | PR | ADR | Why here |
| --- | --- | --- | --- |
| 1 to 3 | Types. **Built**, but for `set`, `map` (#40) and `expected` (#39, with 5) | 0004 | Every later contract carries typed values |
| 4, 5 | Mission identity. **Built**: hash, store, save over the API, node paths, arguments, outputs and the error | 0005 | Resume and peer tasking name a mission by hash |
| 6 | API thread. **Built** | 0008 | Save compiles and writes to disk, which the tick must not pay for |
| 7 | Authority. **Built** | 0003 | Who may command comes before what a restart may fly |
| 8 | Constraints. **Dropped**: the platform keeps the vehicle safe | 0006 | |
| 9 | State machine. **Built** | 0007 | Needs the saved mission as flown |

## Not built

Multi-agent but for the links, their frame, the ways to every robot and the list of peers (ADR 0002, with links and the mesh in 0019, the API over them in 0020, and roles and shared places in 0021), the types `set`, `map` (#40) and `expected` (#39), and build order 4, 5 and 9, each as far as its row says.
Poseidon C2, the operator station, but for a page with a map, each robot's live tree, its values, a look back at its last failure, a stop, and a builder of missions, new, saved or in flight (ADR 0022).
The HoloOcean adapter was built ahead of its place, after build order 3: `plugins/holoocean`.
