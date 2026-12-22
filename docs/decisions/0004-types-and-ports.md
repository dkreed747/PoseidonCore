# ADR 0004: One Core-readable value form, typed port members

Dec 15, 2026 · @Devon Reed · status: accepted Dec 16 with PR 24. Calls marked **D** were made by Devon on decision cards, the rest were defaults he let stand

Replaces the five value types and the manifest's port table. Forge ABI 3.

```mermaid
flowchart LR
  struct["Plugin: struct Waypoint<br/>+ one field list"] -->|"registers a type description"| table["Type table<br/>name, version, fields"]
  port["In&lt;Waypoint&gt; target"] -->|"derived"| manifest["Manifest, catalog"]
  bb["Blackboard: Value"] -->|"converted at the port"| port
  table --> yaml["YAML"] & wire["Triton"] & team["Team topics, later"]
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | What the blackboard holds | **D** One closed, self-describing `Value`. The Core reads, prints, checks and sends any plugin's type with no plugin code |
| 2 | What an author writes | **D** A plain C++ struct or enum and one field list. Forge converts at the port |
| 3 | Declaring a port | **D** A typed member: `In<T>`, `Out<T>`. The manifest is derived from the members. Lookups are bound once at compile |
| 4 | Type kinds | ADR 0002's set: `bool int float string id time duration`, `optional<T> list<T> set<T> map<K,V> expected<T,E>`, named structs and enums |
| 5 | `vec` | Goes. A position is a struct, a polygon is `list<Point>` |
| 6 | Type identity | `namespace.Name` plus a hash of its description. Two plugins, or two Cores, that disagree are refused by name at load or at subscribe (X4) |
| 7 | Checks | `Port::check` stays, as an argument of the member |
| 8 | Unbound input | `In<optional<T>>` reads empty. `In<T>` unbound is a compile error of the tree |
| 9 | Room left | `InAll<T>` (collection port with source and age) and a filter on the binding, for ADR 0002. Not built |

```cpp
struct Waypoint { Point at; double radius; };
POSEIDON_STRUCT(Waypoint, "nav.Waypoint", at, radius)

class MoveToWaypoint : public Action {
  In<Waypoint> target{this, "target", "where to go"};
  In<double> speed{this, "speed", "m/s through the water", 1.0, above_zero};
  Out<double> range{this, "range", "metres left"};
  Status on_tick(Context&) override { range = distance(*target); ... }
};
```

## Costs

- Every plugin is rewritten once. Four exist.
- A struct is converted when it is read. Measured in #89, and since #156 once per write and plugin,
  not at every read: ADR 0011, rows 26 to 30.

## Contract changes

Forge ABI 3. YAML: struct literals as maps, type names in interfaces. Triton: a type table in the catalog, values on the wire.

## Revisit when

- A type needs a field added without breaking saved missions: design versioned evolution then.
