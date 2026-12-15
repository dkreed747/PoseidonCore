# Build log

Decisions and pain points from the rapid prototype, newest first. Each is open for review.

## 2026-12-15 Plugin loader and standard decorators

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| The loader takes every `.so` in the plugin directory and below it, in path order | The `extra` mount needs no special name, and a mount can have its own folders | One flat directory |
| Core refuses to start when any plugin is refused (bad ABI, duplicate node name, not a plugin) | A robot missing a behavior should fail on the bench, not mid-mission | Not specified |
| The plugin directory is `$POSEIDON_PLUGINS`, else `lib/poseidon/plugins` beside `bin/` | No config file yet, and tests point Core at the build tree | Configuration |
| `poseidon-core` loads the plugins, prints the catalog and exits | It is the real loader and registry, so it is also the start of `check-plugins` | A long-running Core |
| Retry and Repeat are one class, as are Inverter and the two Force nodes | Each pair differs by one status | Separate nodes |
| Retry and Repeat run the child again on the next tick, not in the same one | A child that fails instantly cannot spin inside a tick | Not specified |
| `times` counts runs: `Retry times: 3` is three runs in all | One meaning for both nodes | "up to a set number of times" |
| Guard fails while its condition is false | A Fallback can then pick the alternative | Not specified |
| OneShot remembers for the rest of the mission. Stopped midway, it runs again | The node lives as long as the mission | Not specified |
| `plugins/example` is the template to copy, the mounted plugin in CI and the second plugin in the loader tests | A copy of the standard plugin is now refused for its duplicate names | Templates per plugin kind |
| The standard plugin's tests link the engine and load the plugin from its build directory | Timeout and Guard only mean something with the engine stopping the child | A harness over a fake context |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Repeat forever | A large `times` |
| A node marked unavailable when its keys are missing | The compiler rejects the tree that uses it |
| Manifest versions, `check-plugins` as a named mode | `kForgeAbi` and the catalog printout |
| Tests for `plugins/example`, and the SDK test harness they would show off | The loader tests load it |

**Pain points**

- A plugin whose registration throws halfway leaves its first nodes registered. Harmless
  while Core refuses to start, wrong the day it carries on.
- Guard needs a bool key, and a Condition returns a status. Gating a child on a Condition takes
  a Sequence without memory, so Guard may be the part to delete.
- This session could not start Docker for the toolchain image, so clang-tidy 21 and clang-format 21
  ran only in CI for this change.

## 2026-12-15 Engine: blackboard, compiler, tick cycle

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| `engine.tick(now)` is steps 1 to 4. The caller owns the clock and the wait | Tests and the simulator run as fast as they like and stay deterministic | A tick source behind an interface |
| One read rule for every key: the value while younger than `max_age_s`, then the failsafe, then unset | Stale telemetry, command grace and failsafe are the same three lines | Grace and failsafe in the I/O stage, clearing in the blackboard (C7) |
| Command keys are not cleared. A slot remembers the tick it was written in, which is what catches a second writer | No clearing step. A command key with `max_age_s: 0` behaves exactly as "cleared every tick" | Clear every tick |
| Telemetry age counts from the tick that latched it | Inputs have no clock to stamp with | Not specified |
| A bad sample (unknown key, command key, wrong type) is a fault at the next tick | `push` never throws into a plugin's thread | Not specified |
| A world key declared by two Ios is an error at startup | No rule to pick a winner yet (R17) | Open |
| Every registered Io is made and run, with empty settings | Installing a plugin is choosing it. No config file yet | Configuration picks |
| A node's id is its depth-first index in the compiled tree | Enough for events until subtrees exist (R8) | Stable ids per definition |
| Sequence and Fallback are one class. `memory` defaults to true | They differ by one status. Without memory a list of waypoints restarts its first leg forever (there is a test) | Two nodes |
| `start` and `stop` are plain calls on the tick thread | The API feature adds the queue when a second thread exists | Queued commands |
| Events are a batch per tick to one `std::function` sink | The smallest thing a recorder or the API can consume | An event sink interface in `core_model` |
| `TreeDef`, the compiler and the composites live in `core_engine`, flat, with no `core_model` | The registry already lives in Forge. A folder per file is a part with no job | Two libraries, a folder per component |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Relaxed write mode, Parallel completion policies | A second command write always fails the node. All children must succeed |
| Per-node tick timing and overrun warnings, fault severity | A fault is a node id and a string |
| Fallback mission when the root fails (feature 8) | The engine goes idle and commands decay to failsafes |
| Mission start and stop events that name the tree | Root status changes. Ids restart per mission and old statuses are not reset |
| Slot origin, mailbox keyed on source and instance (ADR 0002 seams) | One writer per world key |

**Pain points**

- Port lookup is by name on every `ctx.get`, a linear scan. Typed port handles (X1) would fix
  this and the typo-at-first-tick problem.
- Events raised by `stop()` between ticks wait for the next tick to reach the sink.
- `on_stop` must not write a command key: it runs in the tick that already wrote it, or between
  ticks, and the write is refused as a second writer. Stopping is the failsafe's job.

## 2026-12-15 Plugin contracts and types (Forge)

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| One `Node` contract (`tick`, `stop`). `Action` and `Condition` are thin adapters over it; a decorator or composite is a `Node` that calls `ctx.tick_child` | The engine ticks one thing, and composites need no private API | Three separate contracts |
| The engine, not the parent, stops a Running child that was not ticked again | Decorators and composites cannot forget to stop a child | Not specified |
| Node settings such as Sequence `memory` are ordinary input ports | One mechanism for literals, keys and the catalog | Settings beside ports |
| A node reaches world-scope keys through a port whose default is a `$key` reference | The default is both the requirement declaration and the access path, and a tree can rebind it, for example to a peer's position | A `requires` list |
| One `Io` contract for input, output or both | The simulator and a HoloOcean bridge are both; an input-only plugin ignores `send` | Separate Input and Output kinds |
| Types are bool, int, float, string and `vec` (`list<float>`). The only conversion is int to float | Enough for positions and areas tonight | Eight scalars, parametric containers, named structs |
| Ports are named by string and the manifest is written by hand beside the class | No reflection or macro layer to own yet. The cost: a port name typo in `ctx.get` is found at the first tick, not at compile time | Typed port members that generate the manifest (review finding X1) |
| A key has one `max_age_s`: older telemetry reads as unset, an older command becomes its failsafe | One number is both the staleness limit and the grace period (review finding R4). The engine enforces it in feature 2 | A grace period on commands only |
| A plugin exports two C symbols through `POSEIDON_PLUGIN`: the ABI number and the registration function | The Core can refuse a stale plugin before running its code | Same |

**Not built yet**

| Missing | Until then |
| --- | --- |
| `id`, `time`, `duration` and `enum` scalars, and `optional<T>` (ADR 0002 item 5 puts `optional`, `id` and `time` in v1) | Durations are float seconds, enums are strings, an absent input is a null from `ctx.input` |
| Named structs, `list<T>` beyond float, `set`, `map`, `expected` | `vec` |
| A version on each manifest, and versioned type names | `kForgeAbi` guards the whole plugin. An old tree against a changed node fails at compile on its ports |
| A timestamp a node can read for an input, so it can judge age itself | The engine drops values older than `max_age_s` |
| Units, range and writable as port and key metadata | The description string |
| Collection ports, source filters and slot origin (ADR 0002 seams) | Nothing: a port holds one value |

**Pain points**

- `cppcoreguidelines-*` treats every interface as a rule-of-five violation and every literal as
  a magic number. Relaxed both in `.clang-tidy`; magic numbers are now unchecked everywhere.
- `-Wextra` with warnings as errors rejects designated initializers that omit a field, so
  in-tree manifests spell out every field. `in`, `out`, `telemetry` and `command` keep that short.
- clang-tidy 21 flags `std::move` in a template that builds a manifest as an unused copy, so
  the helper is `make<T>` and the manifest is written out.
