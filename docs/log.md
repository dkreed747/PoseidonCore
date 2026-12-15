# Build log

Decisions and pain points from the rapid prototype, newest first. Each is open for review.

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
