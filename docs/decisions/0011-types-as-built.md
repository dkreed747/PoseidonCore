# ADR 0011: Types as built: what ADR 0004 left to the build

Dec 16, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his. Rows 26 to 32 are of Dec 21, 2026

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
| 7a | **D** Dec 23: a field whose default is not a number is required. `coerce` refuses a value that leaves it out: `field 'longitude' is required`. Tried first: a check in each port, which says the same but which every author has to think of (#356) | What a person writes works, is refused, or is named once at the start (#380). It needs no marker, and `.nan` written out, or a struct made in C++, still passes, so a port that cannot take one keeps its check. A port's own default is no such value: a plugin that gives one is refused by the port's name (#401) |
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

## How exact a number is

| # | Decision | Why |
| --- | --- | --- |
| 33 | A field that holds floats may say how many decimals another robot gets: `POSEIDON_DECIMALS(Contact, speed, 2)`, 0 to 15 (#538). It is part of what the type is: in `==`, the hash and `catalog/types` | A number takes 8 bytes on a link, and a contact did not fit in a sound modem's frame. Two robots must agree on the bytes. What else was considered is in ADR 0019, "What shorter numbers took" |
| 34 | On its own robot, in a file and to a client the number keeps every decimal | Only the links between robots are short of bytes, and a vehicle steers by its own position |

## Large values

```mermaid
flowchart LR
  io["Io or Out"] -->|"moved in, fitted in place"| stored["Stored<br/>one value, never changed"]
  stored --> events["Events share it"]
  stored -->|"a plugin's first read converts"| plain["const T"]
  plain -->|"lent until the tick ends"| nodes["Every node of that plugin"]
```

| # | Decision | Why |
| --- | --- | --- |
| 26 | **D** A port read lends a `const T&`, good until the tick ends. A node that wants the value longer copies it | A value is converted once per write and plugin, however many nodes read it. The compiler does not catch a node that keeps the reference. AddressSanitizer does for a key, as a debug build moves every value between ticks, but not for a literal |
| 27 | A write makes one `Stored`, which the slot, its events and every reader share. One that is overwritten is kept until the next tick starts | Nothing changes under a reader, so nobody needs a copy. A literal is a `Stored` too, so it is lent by the same rule |
| 28 | The conversions sit in the `Stored`, each under an address inside the plugin that made it | No C++ layout crosses a `.so`: two plugins may lay out one type differently |
| 29 | `coerce` takes its value by value and fits it in place | One function says what fits. A second, quicker check beside it could come to disagree |
| 30 | Bulk stays in the plugin: past about 100,000 numbers, an image, a grid or raw sonar, publish what was found in it | A number in a list takes 40 bytes, and each is checked at every write |

A tick that writes 1,000 contacts (9 numbers each, in 3 structs), `clang++ -O2`. The fastest of four
runs, before and after in turn, on a shared cloud machine, so read the ratios:

| Readers | Before, ms | After, ms |
| --- | --- | --- |
| 0 | 0.76 | 0.16 |
| 10 | 1.6 | 0.26 |
| 100 | 9.7 | 0.41 |

## How fresh a value is

| # | Decision | Why |
| --- | --- | --- |
| 31 | **D** `port.sample(ctx)` gives `value`, a `const T*`, with its `age` and `tick`. "New since I last read it" is `tick != last_` in the node | The slot had both already. The Core keeps nothing per reader |
| 32 | **D** The blackboard keeps no history. An Io whose readers need every sample pushes a list once per tick | One value per key, the latest, is the whole rule. `send` runs once after every tick, so a batch is neither lost nor repeated |

## Cost of a small value

Measured before rows 26 to 30, with a conversion at every read. `clang++ -O2`, a `Waypoint` of a
`Point` and a float.

| ns | |
| --- | --- |
| Read `In<double>` | 4 |
| Read `In<Waypoint>` | 36 |
| Write `Out<Waypoint>` | 92 |
| `coerce` of a whole value, the blackboard's check on a write | 199 |
| `type_of<Waypoint>()`, once per struct port when a node is made | 296 |
| `Type ==`, at compile and at load only | 1193 |

## Small calls, confirmed by Devon on Dec 22, 2026

Of the rows above, this is **D** too:

- Row 10: a type's hash is FNV-1a in 64 bits, good against accidents only.
- Row 13: `registry.add<T>` makes one `T` at load, and a constructor with side effects keeps a manifest by hand.
- Row 18: a check is a function over `Value`, compared by pointer and asked before any node exists.

These are new, each one **D**:

### Types

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | How a float default is spelled in what the hash covers | As `std::format` writes the shortest text that reads back. Every Core is this C++. A client in another language that computes the hash must spell floats the same way | Pin a spelling of our own before a second implementation exists |
| S2 | An int too large for its C++ integer | Refused at compile, with the range. `Type` carries the range, but it is no part of what a type is: not in `==`, the hash or the wire. So `In<int>` still binds to any int key, and a value too large there is a fault at the read. A type a file names has no range, as `int` has none: a struct's int fields there take all 64 bits | The range is part of the type: a key's width must match its port's, and the wire carries it |
| S3 | A default that is another each time: `Time made = now()` | Described once per plugin. Two plugins that share the struct disagree, and the second is refused | Refuse such a struct, which Forge cannot detect |
| S4 | A default that cannot be carried: an enum value its line leaves out | The plugin is refused at load, naming the field | Carry nothing as the default |
| S5 | An optional field with a C++ default: `std::optional<double> error = 0.5` | Left out it is 0.5, written `~` it is nothing | Left out is always nothing |

### How fresh a value is

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S6 | Unbound or never written | A fourth field on a sample, `bound`: both have no value, no age and no tick | A key's name on the sample, or a question of its own to the port |
| S7 | The age of what nobody wrote | Infinity, so `age < 2` is false | An optional, whose `nullopt < 2` is true in C++ |
| S8 | A command key that a node reads after it was released | Nothing. By age it still has the age and tick of its last write, like telemetry. After a stop it counts as never written | What the platform does instead, which only its Io knows |
| S9 | A literal | Age 0, tick 1: always fresh, and new once | Never written, so a node that waits for a new value never takes it |
| S10 | `sample` on a port that needs a value | A null `value`, no fault | Throws, as a plain read does |
