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
| Types are bool, int, float, string and `vec` (`list<float>`). The only conversion is int to float | Enough for positions and areas tonight | Parametric containers and named structs |
| A plugin exports two C symbols through `POSEIDON_PLUGIN`: the ABI number and the registration function | The Core can refuse a stale plugin before running its code | Same |

**Not built yet**: named structs, `optional<T>`, collection ports, slot origin, units and ranges
as port metadata (they live in the description string for now).

**Pain points**

- `cppcoreguidelines-*` treats every interface as a rule-of-five violation and every literal as
  a magic number. Relaxed both in `.clang-tidy`; magic numbers are now unchecked everywhere.
- `-Wextra` with warnings as errors rejects designated initializers that omit a field, so
  in-tree manifests spell out every field. `in`, `out`, `telemetry` and `command` keep that short.
- clang-tidy 21 flags `std::move` in a template that builds a manifest as an unused copy, so
  the helper is `make<T>` and the manifest is written out.
