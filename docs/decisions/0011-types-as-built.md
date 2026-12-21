# ADR 0011: Types as built: what ADR 0004 left to the build

Dec 16, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

```mermaid
flowchart LR
  plain["Plain C++<br/>struct, enum, vector, optional"] -->|"Convert&lt;T&gt;"| value["Value<br/>fields by name"]
  plain -->|"type_of&lt;T&gt;()"| type["Type<br/>kind, name, fields with defaults"]
  file["A file or a client<br/>any field order, fields left out"] -->|"coerce(value, type)"| value
  type --> table["Registry::types()<br/>one description per name"]
  table -->|"catalog/types, hash"| client["Client"]
```

## Values and types

| # | Decision | Why |
| --- | --- | --- |
| 1 | In memory a struct value is its fields by name and an enum value its symbol | A value prints without its type, and a file's map reads into one before any type is known |
| 2 | `Value` has ten shapes, `Type` says which a port takes, and `coerce` is the only place the two meet. It returns the value or the reason: `field 'route[2].north' holds a string, not the float wanted` | YAML, the wire and the blackboard call it at every edge, so all three refuse in the same words |
| 3 | `Type` is a value compared field by field. A struct's holds one `FieldSpec` per field, its name, type and default together, so the three cannot get out of step. The registry keeps one per name and refuses a second description at load | Two plugins that disagree on a type are caught before either runs |
| 4 | A plain value converts to `Value` by its description. Back is `from_value<T>`. An int that does not fit throws | `{"target", Waypoint{...}}` in a test or a default reads as what it is |
| 5 | `POSEIDON_STRUCT` takes member names and binds each by name. A field left out, or one Poseidon cannot carry, stops the build with a sentence | A list bound by position would swap two doubles in silence |
| 6 | A struct or enum name is identifiers joined by dots | `list<example.Point>` must not be a struct's name |
| 7 | **D** A struct's `Type` carries a default per field: what `T{}` holds. `coerce` fills any field a value leaves out. No "required" marker | Authoring feels like plain C++ |
| 8 | A nested struct left out is the outer struct's default for it. One given in part is filled from its own type. A literal replaces a port's default whole | As `Waypoint{.at = {.north = 5}}` reads in C++. A port's default is one value, not a second set of field defaults |
| 9 | Defaults are part of what a type is: `==`, the registry's one description, the hash | Two plugins whose `radius` defaults differ would fly the same file differently |
| 10 | `type_hash` is FNV-1a, 64 bits, over `described(type)`, a text with every nested struct and enum written out | The text is what the registry prints when two plugins disagree. It catches a mismatch, it is no signature |

## Ports

| # | Decision | Why |
| --- | --- | --- |
| 11 | A port is read as `target_(ctx)` and written as `range_.set(ctx, value)` | A read stays short in maths, a write gets a verb. The port holds its place and its node, no pointer to the engine, so a fake context works |
| 12 | A port is its place among the node's ports | No search by name in a tick, and no name to mistype |
| 13 | `registry.add<T>(name, description)` makes one `T` and reads its kind and ports. A constructor that must not run at load keeps a manifest by hand, which the engine holds against the class at start | The manifest cannot disagree with the class |
| 14 | `In<std::optional<T>>` may be left unbound, binds to a key of `T`, and reads nothing while the key has no value | Absence is a type |
| 15 | Shared ports are a plain class with a `Node*` constructor, held as a member (`Pilot`) | A base class would put its ports before the node's own in the catalog |
| 16 | `TickContext::input` and `output` are private, reached only by `In` and `Out` | A node reaches only the ports it declared, each in its direction |
| 17 | A default is a `T`, a key is a `Ref`, and a check follows either. `Out` takes a `Ref` or nothing | `"fast"` for a float does not compile. A literal default on an output refused every tree that used the node |
| 18 | A check is a function, `string_view(const Value&)`: what the value must be, or nothing. The compiler asks it of literals, the engine of a key's value at every read, both through `unmet` | A node never sees a value its port refuses. A range and "depth is not negative" are each one line. A check that throws is an answer |
| 19 | No stock checks in Forge. A default that fails its own check is refused at load | No two plugins share one yet. The mistake is the author's and shows at startup |
| 20 | `registry.add<T>` says in a sentence when `T` has no kind, an override missing or no default constructor, and names a constructor that threw | The compiler's own words pointed into `registry.hpp` |

## The wire

| # | Decision | Why |
| --- | --- | --- |
| 21 | A value on the wire has no field names and no symbols: a struct is its fields in order, an enum its place. The port's type reads it | Team topics stay small |
| 22 | `libs/triton` has `to_wire` and `from_wire`, links Forge, and reads `TypeDescriptor`s back into a `TypeTable` | The Core and a client must mean the same by a value |
| 23 | The Core reads a wire value into what a file would hold, and the compiler fits it | A wire literal and a file literal are refused in the same words |
| 24 | `tree/get` sends a literal as its port holds it: every field, defaults filled | A client needs no defaults to show a value |
| 25 | `catalog/types` lists structs and enums in name order, each with its hash. Identity carries the hash of the table | A client that kept the catalog asks only for identity (#116) |

## Cost

`clang++ -O2`, a `Waypoint` of a `Point` and a float. A tick is 100 ms, so nothing is cached.

| ns | |
| --- | --- |
| Read `In<double>` | 4 |
| Read `In<Waypoint>` | 36 |
| Write `Out<Waypoint>` | 92 |
| `coerce` of a whole value, the blackboard's check on a write | 199 |
| `type_of<Waypoint>()`, once per struct port when a node is made | 296 |
| `Type ==`, at compile and at load only | 1193 |
