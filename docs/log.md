# Build log

Decisions and pain points from the rapid prototype, newest first. Each is open for review.

## 2026-12-15 Engine: blackboard, compiler, tick cycle

```mermaid
flowchart LR
  io["Io plugins"] -->|"push, any thread"| inbox["Inbox: latest per key"]
  inbox -->|"1 latch"| board["Blackboard"]
  board <-->|"2 tick the tree"| tree["Tree"]
  board -->|"3 send"| io
  tree -->|"4 events"| sink["EventSink"]
```

**Decisions**

| Decision | Why | Design doc said |
| --- | --- | --- |
| `engine.tick(now)` is steps 1 to 4. The caller owns the clock and the wait | Tests and the simulator run as fast as they like and stay deterministic | A tick source behind an interface |
| One read rule for every key: the value while younger than `max_age_s`, then the failsafe, then unset | Stale telemetry, command grace and failsafe are the same three lines | Grace and failsafe in the I/O stage, clearing in the blackboard (C7) |
| Command keys are not cleared. A slot remembers the tick it was written in, which is what catches a second writer | No clearing step. A command key with `max_age_s: 0` behaves exactly as "cleared every tick" | Clear every tick |
| Telemetry age counts from the tick that latched it | Inputs have no clock to stamp with | Not specified |
| A bad sample (unknown key, command key, wrong type) is a fault at the next tick | `push` never throws into a plugin's thread | Not specified |
| A world key declared by two Ios is an error at startup | No rule to pick a winner yet (R17) | Open |
| Every registered Io is made and run | Installing a plugin is choosing it. No config file yet | Configuration picks |
| A node's id is its depth-first index in the compiled tree | Enough for events until subtrees exist (R8) | Stable ids per definition |
| Sequence and Fallback are one class. `memory` defaults to true | They differ by one status. Without memory a list of waypoints restarts its first leg forever (there is a test) | Two nodes |
| `start` and `stop` are plain calls on the tick thread | The API feature adds the queue when a second thread exists | Queued commands |
| Outputs get the blackboard itself, read-only, as their `Commands` | No adapter class | Not specified |
| Events are a batch per tick to one `std::function` sink | The smallest thing a recorder or the API can consume | An event sink interface in `core_model` |
| `TreeDef`, the compiler and the composites live in `core_engine`, flat, with no `core_model` | The registry already lives in Forge. A folder per file is a part with no job | Two libraries, a folder per component |

**Not built yet**

| Missing | Until then |
| --- | --- |
| Relaxed write mode | A second write to a command key in one tick always fails the node |
| Parallel completion policies (any, subset) | All children must succeed |
| Per-node tick timing and overrun warnings, fault severity | A fault is a node id and a string |
| Fallback mission when the root fails (feature 8) | The engine goes idle and commands decay to failsafes |
| Mission start and stop events that name the tree | Root status changes, with ids that restart per mission |
| Slot origin, mailbox keyed on source and instance (ADR 0002 seams) | One writer per world key |
| Batches latched atomically, a tick-synchronous input (R10) | An Io that pushes from `send` is already synchronous |

**Pain points**

- Port lookup is by name on every `ctx.get`, a linear scan of the manifest. Slots are indexed,
  ports are not. Typed port handles (X1) would fix both this and the typo-at-first-tick problem.
- Events raised by `stop()` between ticks wait for the next tick to reach the sink.
- A node's `stop` cannot tell "my parent finished" from "my parent was preempted".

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
